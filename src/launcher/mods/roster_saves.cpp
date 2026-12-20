#include "std_include.hpp"
#include "roster_saves.hpp"

#include "games/game.hpp"
#include "tools/archive.hpp"
#include "updater/part_store.hpp"

#include <ShlObj.h>
#include <array>
#include <atlbase.h>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>
#include <wrl/implements.h>

namespace roster_saves
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        constexpr std::string_view meta_suffix = ".sce_sys";
        constexpr auto bytes_per_save = 64ull * 1024 * 1024;
        constexpr auto bytes_per_zip = 1ull << 30;
        constexpr auto path_characters = 1024u;
        constexpr auto path_depth = 3u;
        struct file_rule { std::string_view name; bool metadata; std::uint64_t cap; bool exact; };
        constexpr std::array inventory_rules{
            file_rule{"SAVE_000.dat", false, 8ull << 20, false},
            file_rule{"param.bin", true, 1328, true},
            file_rule{"icon0.png", true, 1ull << 20, false}};
        constexpr auto compressed_file_cap = inventory_rules[0].cap + (64ull << 10);
        constexpr auto files_per_save = 256u;
        constexpr auto bytes_per_import = 512ull * 1024 * 1024;
        constexpr auto entries_per_import = 4096u;
        constexpr std::string_view staging_prefix = ".roster-";

        // Preserve the first refusal in this pass, before another probe or cleanup can
        // replace its Windows error. Never pass a path, slot identifier or journal text.
        struct check_context
        {
            listing::diagnostic* detail{};
            std::string_view area{};

            void failed(std::string_view file, std::string_view operation, DWORD error = 0) const
            {
                if (detail && detail->file.empty()) *detail = {area, file, operation, error};
            }

            bool read(const paths::location& file, std::span<char> bytes, std::string_view label) const
            {
                DWORD error{};
                if (paths::read_at(file.pins.back().get(), 0, bytes, &error)) return true;
                failed(label, "read", error);
                return false;
            }
        };

        std::string upper_ascii(std::string_view text)
        {
            std::string result(text);
            for (auto& ch : result)
                if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
            return result;
        }

        struct slot_folder
        {
            std::string name;
            bool metadata{};
        };

        std::optional<slot_folder> parse_slot(std::string_view text)
        {
            if (text.size() != 20 && text.size() != 28) return std::nullopt;
            auto upper = upper_ascii(text);
            const auto metadata = upper.ends_with(".SCE_SYS");
            if (metadata) upper.resize(20);
            if (upper.size() != 20 || !upper.starts_with("ROST") ||
                upper.find_first_not_of("0123456789ABCDEF", 4) != upper.npos) return std::nullopt;
            return slot_folder{std::move(upper), metadata};
        }

        struct path_less
        {
            bool operator()(const fs::path& left, const fs::path& right) const
            {
                return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
            }
        };

        struct entry
        {
            fs::path relative;
            std::uint64_t size;
            bool directory;
            mz_uint zip_index{};
            std::uint64_t compressed_size{};
        };

        bool bounded_path(const fs::path& path)
        {
            return path.native().size() <= path_characters &&
                std::distance(path.begin(), path.end()) <= path_depth;
        }

        // Validate each entry before descending or opening it. The reader pins ancestors again
        // when copying a file so a source folder can never redirect a read through a junction.
        std::string collect_folder(const fs::path& folder, const fs::path& base, std::vector<entry>& entries)
        {
            if (folder.native().size() > path_characters || !bounded_path(base)) return "limits";
            const auto root = paths::inspect(folder);
            if (root.error != paths::path_error::none || !root.directory) return "unsafe";
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root.path), ec), end; !ec && it != end; it.increment(ec))
            {
                if (entries.size() >= entries_per_import) return "limits";
                const auto name = it->path().filename();
                const auto relative = base / name;
                if (!bounded_path(relative) || (root.path / name).native().size() > path_characters) return "limits";
                const auto child = paths::relative_child(root.path, name);
                if (!child) return "unsafe";
                const auto item = paths::inspect(*child);
                if (item.error != paths::path_error::none || (!item.directory && item.links != 1)) return "unsafe";
                entries.push_back({relative, item.directory ? 0 : item.length, item.directory});
                if (item.directory)
                    if (auto error = collect_folder(item.path, relative, entries); !error.empty()) return error;
            }
            return ec ? "read" : "";
        }

        // Saves come from other players: legacy names are decoded, encrypted entries refused.
        constexpr archive::entry_options player_names{.player_names = true};

        std::string collect_zip(archive::zip_reader& zip, std::vector<entry>& entries)
        {
            const auto count = zip.count();
            if (count > entries_per_import) return "limits";
            // Directory entries are optional in a ZIP. Reject duplicate files, duplicate explicit
            // directories, case variants and files that another entry uses as a directory.
            enum class node { implied_directory, directory, file };
            std::map<fs::path, node, path_less> nodes;
            std::uint64_t compressed{};
            for (mz_uint index = 0; index < count; ++index)
            {
                archive::entry_issue issue;
                const auto item = zip.entry(index, false, &issue, player_names);
                if (!item)
                    return issue.problem == archive::entry_problem::encrypted || issue.problem == archive::entry_problem::zipcrypto
                        ? "encrypted" : "unsafe";
                if (!bounded_path(item->relative) || item->compressed_size > compressed_file_cap ||
                    item->compressed_size > bytes_per_import - compressed) return "limits";
                compressed += item->compressed_size;
                const auto kind = item->directory ? node::directory : node::file;
                const auto [at, inserted] = nodes.try_emplace(item->relative, kind);
                if (!inserted)
                {
                    if (at->first != item->relative || at->second != node::implied_directory || kind == node::file)
                        return "unsafe";
                    at->second = kind;
                }
                for (auto parent = item->relative.parent_path(); !parent.empty(); parent = parent.parent_path())
                {
                    const auto [dir, added] = nodes.try_emplace(parent, node::implied_directory);
                    if (!added)
                    {
                        if (dir->first != parent || dir->second == node::file) return "unsafe";
                        break;
                    }
                    if (nodes.size() > entries_per_import) return "limits";
                }
                if (nodes.size() > entries_per_import) return "limits";
                entries.push_back({item->relative, item->size, item->directory, index, item->compressed_size});
            }
            return {};
        }

        // Removal accepts old or invalid save inventories. Only Shell path limits and
        // filesystem safety apply; an iterative walk bounds both entries and live handles.
        // The Shell's Recycle Bin takes only paths shorter than MAX_PATH: a longer one is "pathTooLong".
        std::string check_recycle_tree(const fs::path& folder, const fs::path& staged, unsigned& count)
        {
            std::vector<fs::path> pending{fs::path{}};
            while (!pending.empty())
            {
                const auto relative = std::move(pending.back());
                pending.pop_back();
                if ((folder / relative).native().size() >= MAX_PATH ||
                    (staged / relative).native().size() >= MAX_PATH) return "pathTooLong";
                const auto directory = paths::inspect(folder / relative);
                if (directory.error != paths::path_error::none || !directory.directory) return "unsafe";
                std::error_code ec;
                for (fs::directory_iterator it(paths::extended(directory.path), ec), end; !ec && it != end; it.increment(ec))
                {
                    if (++count > 10000) return "recycle";
                    const auto child = relative / it->path().filename();
                    if ((folder / child).native().size() >= MAX_PATH ||
                        (staged / child).native().size() >= MAX_PATH) return "pathTooLong";
                    const auto item = paths::inspect(folder / child);
                    if (item.error != paths::path_error::none || (!item.directory && item.links != 1)) return "unsafe";
                    if (item.directory) pending.push_back(child);
                }
                if (ec) return "read";
            }
            return {};
        }

        struct save_entry
        {
            const entry& input;
            fs::path output;
        };

        struct save
        {
            std::vector<save_entry> entries;
            std::uint64_t size{};
            unsigned files{}, payload_files{};
            bool payload{}, metadata{}, param{}, normalized{};
            std::set<std::string_view> members;
        };

        using inventory = std::map<std::string, save>;

        std::string plan(const std::vector<entry>& entries, inventory& saves, std::uint64_t& total)
        {
            if (entries.empty()) return "empty";
            auto wrapper = *entries.front().relative.begin();
            if (parse_slot(utils::string::path_to_utf8(wrapper)) || !std::ranges::all_of(entries, [&](const entry& item)
                { return *item.relative.begin() == wrapper; })) wrapper.clear();

            std::map<fs::path, fs::path, path_less> roots;
            for (const auto& item : entries)
            {
                if (item.relative == wrapper && item.directory) continue;
                const auto relative = wrapper.empty() ? item.relative : item.relative.lexically_relative(wrapper);
                const auto top = *relative.begin();
                const auto raw_name = utils::string::path_to_utf8(top);
                const auto slot = parse_slot(raw_name);
                if (!slot || (relative == top && !item.directory)) return "layout";
                const auto canonical = slot->name + (slot->metadata ? std::string(meta_suffix) : "");
                const auto [seen, added] = roots.try_emplace(canonical, top);
                if (!added && seen->second != top) return "unsafe";

                auto& save = saves[slot->name];
                if (slot->metadata) save.metadata = true;
                else save.payload = true;
                save.normalized |= canonical != raw_name;
                fs::path member;
                if (relative != top)
                {
                    member = relative.lexically_relative(top);
                    const auto path = utils::string::path_to_utf8(relative.generic_wstring());
                    if (item.directory || member.has_parent_path()) return "unexpected:" + path;
                    const auto filename = upper_ascii(utils::string::path_to_utf8(member));
                    const auto rule = std::ranges::find_if(inventory_rules, [&](const file_rule& rule)
                        { return rule.metadata == slot->metadata && upper_ascii(rule.name) == filename; });
                    if (rule == inventory_rules.end() || !save.members.insert(rule->name).second) return "unexpected:" + path;
                    if (item.compressed_size > rule->cap + (64ull << 10)) return "limits";
                    if (item.size > rule->cap || (rule->exact && item.size != rule->cap)) return "size:" + path;
                    save.param |= rule->name == "param.bin";
                    save.normalized |= utils::string::path_to_utf8(member) != rule->name;
                    member = rule->name;
                }
                if (!item.directory)
                {
                    if (++save.files > files_per_save || item.size > bytes_per_save - save.size ||
                        item.size > bytes_per_import - total) return "limits";
                    if (!slot->metadata && item.size) ++save.payload_files;
                    save.size += item.size;
                    total += item.size;
                }
                const auto output = relative == top ? fs::path(canonical) :
                    fs::path(canonical) / member;
                save.entries.push_back({item, output});
            }
            if (saves.empty()) return "empty";
            for (const auto& [name, save] : saves)
            {
                if (!save.payload) return "orphan";
                if (!save.payload_files) return "empty";
                if (save.metadata && !save.param) return "missing-param:" + name + std::string(meta_suffix) + "/param.bin";
            }
            return {};
        }

        struct on_disk
        {
            fs::path payload, metadata;
            bool ambiguous{};
        };

        using disk_slots = std::map<std::string, on_disk>;

        std::optional<disk_slots> find_slots(const paths::location& root, check_context check = {})
        {
            if (root.error != paths::path_error::none || (root.present && !root.directory))
            {
                check.failed("roster-folder", "inspect", root.windows_error);
                return std::nullopt;
            }
            disk_slots slots;
            if (!root.present) return slots;
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root.path), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto name = it->path().filename();
                if (const auto slot = parse_slot(utils::string::path_to_utf8(name)))
                {
                    auto& found = slots[slot->name];
                    auto& part = slot->metadata ? found.metadata : found.payload;
                    found.ambiguous |= !part.empty();
                    part = root.path / name;
                }
            }
            if (ec)
            {
                check.failed("roster-folder", "enumerate", ec.value());
                return std::nullopt;
            }
            return slots;
        }

        std::optional<on_disk> select(const paths::location& root, std::string_view name, bool allow_incomplete = false)
        {
            const auto slot = parse_slot(name);
            if (!slot || slot->metadata) return std::nullopt;
            const auto slots = find_slots(root);
            if (!slots) return std::nullopt;
            const auto found = slots->find(slot->name);
            if (found == slots->end() || found->second.ambiguous) return std::nullopt;
            const auto& slot_on_disk = found->second;
            const auto& primary = slot_on_disk.payload.empty() && allow_incomplete ? slot_on_disk.metadata : slot_on_disk.payload;
            if (primary.empty() || !paths::inspect(primary).directory) return std::nullopt;
            return found->second;
        }

        paths::handle lock_rosters(const fs::path& root, check_context check = {})
        {
            const auto parent = paths::ensure_directory(root.parent_path());
            if (!parent.directory || parent.error != paths::path_error::none)
            {
                check.failed("lock-parent", "ensure-directory", parent.windows_error);
                return {};
            }
            const auto path = parent.path / (L"." + root.filename().native() + L"-roster.lock");
            const auto full = paths::extended(path);
            const auto label = check.area == "library" ? ".library-roster.lock" : ".<title>-roster.lock";
            paths::handle lock(CreateFileW(full.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!lock || !GetFileInformationByHandle(lock.get(), &info))
            {
                const auto error = GetLastError();
                check.failed(label, lock ? "inspect" : "open", error);
                return {};
            }
            if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                info.nNumberOfLinks != 1)
            {
                check.failed(label, "validate");
                return {};
            }
            return lock;
        }

        bool clear_staging(const fs::path& root, check_context check = {})
        {
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (!name.starts_with(staging_prefix) || name.size() != staging_prefix.size() + 16 ||
                    name.find_first_not_of("0123456789abcdef", staging_prefix.size()) != name.npos) continue;
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES)
                {
                    check.failed("staging-folder", "attributes", GetLastError());
                    return false;
                }
                if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    fs::remove_all(it->path(), ec);
                    if (ec)
                    {
                        check.failed("staging-folder", "cleanup", ec.value());
                        return false;
                    }
                }
            }
            if (ec) check.failed("roster-folder", "enumerate-staging", ec.value());
            return !ec;
        }

        bool available_space(const fs::path& path, std::uint64_t bytes)
        {
            const auto free = paths::free_space(path);
            return free && bytes <= *free && bytes / 10 <= *free - bytes;
        }

        struct zip_sink
        {
            const archive::output_file& output;
            std::uint64_t remaining;
            const std::function<bool()>& cancelled;
        };

        size_t extract_bytes(void* state, mz_uint64, const void* data, size_t size)
        {
            auto& sink = *static_cast<zip_sink*>(state);
            if ((sink.cancelled && sink.cancelled()) || size > sink.remaining || !sink.output.write(data, size)) return 0;
            sink.remaining -= size;
            return size;
        }

        bool copy_entry(const fs::path& stage, const fs::path& source, const save_entry& item, archive::zip_reader* zip, const std::function<bool()>& cancelled)
        {
            if (item.input.directory)
                return paths::ensure_directory(stage / item.output).directory;
            const auto output = archive::create_output(stage, item.output);
            if (!output.file) return false;
            if (zip)
            {
                zip_sink sink{output, item.input.size, cancelled};
                return zip->extract(item.input.zip_index, extract_bytes, &sink, cancelled, nullptr, player_names) && sink.remaining == 0 &&
                    FlushFileBuffers(output.file.get());
            }
            const auto file = paths::inspect(source / item.input.relative, false, true);
            if (file.error != paths::path_error::none || file.directory || file.links != 1 || file.length != item.input.size)
                return false;
            std::array<char, 64 * 1024> buffer;
            for (std::uint64_t offset = 0; offset < file.length;)
            {
                if (cancelled && cancelled()) return false;
                const auto count = static_cast<std::size_t>((std::min)(file.length - offset, std::uint64_t(buffer.size())));
                if (!paths::read_at(file.pins.back().get(), offset, std::span(buffer).first(count)) ||
                    !output.write(buffer.data(), count)) return false;
                offset += count;
            }
            return FlushFileBuffers(output.file.get()) != FALSE;
        }

        bool move_new(const fs::path& from, const fs::path& to, check_context check = {})
        {
            const auto source = paths::extended(from), target = paths::extended(to);
            if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
            check.failed("roster-slot", "move", GetLastError());
            return false;
        }

        bool finish_part(const fs::path& from, const fs::path& into, check_context check = {})
        {
            bool source{}, target{};
            {
                const auto a = paths::inspect(from, true), b = paths::inspect(into, true);
                if (a.error != paths::path_error::none || b.error != paths::path_error::none ||
                    (a.present && !a.directory) || (b.present && !b.directory))
                {
                    const bool origin = a.error != paths::path_error::none || (a.present && !a.directory);
                    check.failed(origin ? "source-slot" : "target-slot", "inspect", origin ? a.windows_error : b.windows_error);
                    return false;
                }
                source = a.present; target = b.present;
            }
            if (source == target) return false; // Never merge, overwrite or guess after an external edit.
            return target || move_new(from, into, check);
        }

        std::string recover_removals(const fs::path& root, bool playing = false, check_context check = {})
        {
            constexpr std::string_view prefix = ".roster-remove-";
            const auto directory = paths::inspect(root, true);
            if (directory.error != paths::path_error::none)
            {
                check.failed("roster-folder", "inspect", directory.windows_error);
                return "recovery";
            }
            if (!directory.present) return {};
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(directory.path), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (!name.starts_with(prefix) || name.size() != prefix.size() + 16 ||
                    name.find_first_not_of("0123456789abcdef", prefix.size()) != name.npos) continue;
                if (playing) return "playing";
                const auto stage = directory.path / it->path().filename();
                const auto slots = find_slots(paths::inspect(stage), check);
                if (!slots || slots->size() > 1) return "recovery";
                for (const auto& [slot, pair] : *slots)
                {
                    if (pair.ambiguous) return "recovery";
                    // Restore metadata first, so the game sees the payload only after its pair.
                    for (const auto& part : {pair.metadata, pair.payload})
                    {
                        if (part.empty()) continue;
                        const auto target = directory.path / part.filename();
                        if (!finish_part(part, target, check)) return "recovery";
                    }
                }
                // Only remove an empty container; never permanently delete a save on refusal.
                const auto path = paths::extended(stage);
                if (!RemoveDirectoryW(path.c_str()))
                {
                    check.failed("removal-folder", "remove", GetLastError());
                    return "recovery";
                }
            }
            if (ec) check.failed("roster-folder", "enumerate-removals", ec.value());
            return ec ? "recovery" : "";
        }

        std::string delete_marker(const fs::path& root, const char* label, check_context check)
        {
            const auto path = paths::extended(root / label);
            if (DeleteFileW(path.c_str())) return {};
            check.failed(label, "delete", GetLastError());
            return "recovery";
        }

        // A bounded publish record lets a single-active library finish an interrupted import.
        // It stores only a staging nonce and two validated slots, never paths supplied by a file.
        std::string recover_publish(const fs::path& root, check_context check = {})
        {
            std::string record;
            {
                const auto file = paths::inspect(root / ".roster-publish", true, true);
                if (!file.present && file.error == paths::path_error::none) return {};
                if (file.error != paths::path_error::none || file.directory || file.links != 1 || file.length != 60)
                {
                    check.failed(".roster-publish", file.error == paths::path_error::none ? "validate" : "inspect",
                        file.windows_error);
                    return "recovery";
                }
                record.resize(60);
                if (!check.read(file, record, ".roster-publish")) return "recovery";
            }
            if (record[16] != ' ' || record[37] != ' ' || record[58] != ' ' ||
                (record[59] < '0' || record[59] > '3') || record.substr(0, 16).find_first_not_of("0123456789abcdef") != std::string::npos)
                return "recovery";
            const auto input = parse_slot(record.substr(17, 20)), output = parse_slot(record.substr(38, 20));
            if (!input || !output || input->metadata || output->metadata ||
                input->name != record.substr(17, 20) || output->name != record.substr(38, 20)) return "recovery";
            const auto stage = root / (std::string(staging_prefix) + record.substr(0, 16));
            const auto metadata = (record[59] - '0') & 1;
            if (metadata && !finish_part(stage / (input->name + ".sce_sys"), root / (output->name + ".sce_sys"), check)) return "recovery";
            if (!finish_part(stage / input->name, root / output->name, check)) return "recovery";
            if ((record[59] - '0') & 2)
            {
                const auto expected = "A0 " + output->name;
                bool exists{};
                {
                    const auto choice = paths::inspect(root / ".roster-choice", true, true);
                    if (choice.error != paths::path_error::none || choice.directory || choice.links > 1)
                    {
                        check.failed(".roster-choice", "inspect", choice.windows_error);
                        return "recovery";
                    }
                    exists = choice.present;
                    if (exists)
                    {
                        std::array<char, 23> bytes{};
                        if (choice.length != bytes.size() || !check.read(choice, bytes, ".roster-choice") ||
                            std::string_view(bytes.data(), bytes.size()) != expected)
                        {
                            check.failed(".roster-choice", "validate");
                            return "recovery";
                        }
                    }
                }
                if (!exists && !paths::atomically_write(paths::inspect(root), ".roster-choice", expected,
                    paths::write_policy::create_only)) return "recovery";
            }
            return delete_marker(root, ".roster-publish", check);
        }

        std::string publish(const fs::path& stage, const fs::path& root, const std::string& name,
                            const std::string& destination, bool metadata, bool durable, bool activate)
        {
            if (durable)
            {
                const auto parent = paths::inspect(root);
                const auto nonce = utils::string::path_to_utf8(stage.filename()).substr(staging_prefix.size());
                if (!paths::atomically_write(parent, ".roster-publish", nonce + " " + name + " " + destination +
                    " " + char('0' + (metadata ? 1 : 0) + (activate ? 2 : 0)), paths::write_policy::create_only)) return "recovery";
                return recover_publish(root);
            }
            const auto from_meta = stage / (name + std::string(meta_suffix));
            const auto to_meta = root / (destination + std::string(meta_suffix));
            // The engine ignores .sce_sys in its list and skips dot-prefixed staging folders.
            if (metadata && !move_new(from_meta, to_meta)) return "publish";
            if (move_new(stage / name, root / destination)) return {};
            if (metadata && !move_new(to_meta, from_meta)) return "rollback";
            return "publish";
        }

        class recycle_progress final : public Microsoft::WRL::RuntimeClass<
            Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink>
        {
        public:
            unsigned recycled{};
            IFACEMETHODIMP StartOperations() override { return S_OK; }
            IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
            IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override
            {
                return (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) ? S_OK : E_ABORT;
            }
            IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT status, IShellItem* recycled_item) override
            {
                if (SUCCEEDED(status) && recycled_item) ++recycled;
                return S_OK;
            }
            IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
            IFACEMETHODIMP ResetTimer() override { return S_OK; }
            IFACEMETHODIMP PauseTimer() override { return S_OK; }
            IFACEMETHODIMP ResumeTimer() override { return S_OK; }
        };

        // Moves one item to the Recycle Bin through the Shell. The progress sink aborts any
        // permanent delete, so a refusal always leaves the item in place.
        bool shell_recycle(const fs::path& item)
        {
            const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            if (FAILED(initialized)) return false;
            const auto uninitialize = utils::finally([] { CoUninitialize(); });
            CComPtr<IFileOperation> operation;
            if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation))) ||
                FAILED(operation->SetOperationFlags(FOF_NO_UI | FOF_ALLOWUNDO | FOF_NO_CONNECTED_ELEMENTS |
                    FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE))) return false;
            const auto progress = Microsoft::WRL::Make<recycle_progress>();
            if (!progress) return false;
            CComPtr<IShellItem> shell_item;
            if (FAILED(SHCreateItemFromParsingName(item.c_str(), nullptr, IID_PPV_ARGS(&shell_item))) ||
                FAILED(operation->DeleteItem(shell_item, progress.Get()))) return false;
            BOOL aborted = FALSE;
            const auto performed = operation->PerformOperations();
            if (SUCCEEDED(performed) && SUCCEEDED(operation->GetAnyOperationsAborted(&aborted)) &&
                !aborted && progress->recycled == 1) return true;
            // A single folder is recycled as a unit. If it is still present, it was refused.
            return progress->recycled == 1 && !paths::inspect(item, true).present;
        }

        // Retires a committed orphan backup with the same checks and Shell path as Remove, on
        // its own thread so the Shell always gets a single-threaded apartment.
        bool recycle_backup(const fs::path& backup)
        {
            unsigned count{};
            if (!check_recycle_tree(backup, backup, count).empty()) return false;
            bool recycled{};
            try { std::thread([&] { recycled = shell_recycle(backup); }).join(); }
            catch (...) { return false; }
            return recycled;
        }

        // Empty means absent; an unsafe path never matches a recorded directory identity.
        std::string directory_identity(const fs::path& path)
        {
            const auto folder = paths::inspect(path, true);
            if (folder.error != paths::path_error::none) return "unsafe";
            if (!folder.present) return {};
            BY_HANDLE_FILE_INFORMATION info{};
            if (!folder.directory || !GetFileInformationByHandle(folder.pins.back().get(), &info)) return "unsafe";
            if (test_hooks::identity) return test_hooks::identity(folder.path);
            return std::format("{:08x}{:08x}{:08x}", info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow);
        }

        bool valid_identity(std::string_view value)
        {
            return value.size() == 24 && value.find_first_not_of("0123456789abcdef") == value.npos;
        }

        // Only NTFS keeps a directory's file index unique and unchanged across a rename. FAT32
        // and exFAT give a moved folder a new one, and ReFS (including Dev Drive) does not
        // guarantee either, so there (and on any other file system) the recorded identities
        // are ignored and the journal's unique nonce names decide.
        bool stable_identities(const fs::path& root)
        {
            std::wstring name;
            if (test_hooks::file_system) name = test_hooks::file_system(root);
            else
            {
                const auto folder = paths::inspect(root, true);
                std::array<wchar_t, MAX_PATH + 1> buffer{};
                if (folder.error != paths::path_error::none || !folder.directory ||
                    !GetVolumeInformationByHandleW(folder.pins.back().get(), nullptr, 0, nullptr, nullptr, nullptr,
                        buffer.data(), static_cast<DWORD>(buffer.size()))) return false;
                name = buffer.data();
            }
            return CompareStringOrdinal(name.c_str(), -1, L"NTFS", -1, TRUE) == CSTR_EQUAL;
        }

        // Written and flushed BEFORE quarantine. The names are bounded components, and the
        // identities distinguish our old/new directories from a conflicting external edit.
        bool record_orphan(const fs::path& root, const fs::path& stage, const fs::path& original,
                           const fs::path& backup, const std::string& input, const std::string& output, bool metadata)
        {
            const auto old = directory_identity(original), payload = directory_identity(stage / input);
            const auto meta = metadata ? directory_identity(stage / (input + ".sce_sys")) : "-";
            if (!valid_identity(old) || !valid_identity(payload) || (metadata && !valid_identity(meta))) return false;
            const auto nonce = utils::string::path_to_utf8(stage.filename()).substr(staging_prefix.size());
            return paths::atomically_write(paths::inspect(root), ".roster-orphan",
                "P " + nonce + " " + input + " " + output + " " + utils::string::path_to_utf8(original.filename()) +
                " " + utils::string::path_to_utf8(backup.filename()) + " " + old + " " + payload + " " + meta,
                paths::write_policy::create_only);
        }

        struct orphan_record
        {
            std::string text, state, nonce, input, output, original, backup, old_id, payload_id, meta_id;
            bool has_meta() const { return meta_id != "-"; }
        };

        // Empty when valid, "absent" without a journal, "recovery" when it cannot be trusted.
        std::string read_orphan(const fs::path& root, orphan_record& r, check_context check = {})
        {
            {
                const auto marker = paths::inspect(root / ".roster-orphan", true, true);
                if (marker.error != paths::path_error::none)
                {
                    check.failed(".roster-orphan", "inspect", marker.windows_error);
                    return "recovery";
                }
                if (!marker.present) return "absent";
                if (marker.directory || marker.links != 1 || marker.length > 512) return "recovery";
                r.text.resize(static_cast<size_t>(marker.length));
                if (!check.read(marker, r.text, ".roster-orphan")) return "recovery";
            }
            std::string extra;
            std::istringstream fields(r.text);
            if (!(fields >> r.state >> r.nonce >> r.input >> r.output >> r.original >> r.backup >> r.old_id >>
                  r.payload_id >> r.meta_id) || (fields >> extra) || (r.state != "P" && r.state != "C") ||
                !r.text.starts_with(r.state + " ") || r.nonce.size() != 16 ||
                r.nonce.find_first_not_of("0123456789abcdef") != r.nonce.npos) return "recovery";
            const auto in = parse_slot(r.input), out = parse_slot(r.output), old = parse_slot(r.original);
            if (!in || in->metadata || in->name != r.input || !out || out->metadata || out->name != r.output ||
                !old || !old->metadata || old->name != r.output ||
                r.backup != ".roster-orphan-" + r.nonce + "-" + r.output || !valid_identity(r.old_id) ||
                !valid_identity(r.payload_id) || (r.meta_id != "-" && !valid_identity(r.meta_id))) return "recovery";
            return {};
        }

        // Where the journaled folders are now. old_in_place: the old metadata still holds its
        // slot; backup: it sits under the journal's backup name; meta_published: the new
        // metadata holds the slot; payload_staged / committed: the new payload is in staging
        // or published.
        struct orphan_state
        {
            bool old_in_place{}, old_at_original{}, backup{}, meta_published{}, payload_staged{}, committed{};
        };

        std::optional<orphan_state> locate_by_identity(const fs::path& root, const orphan_record& r)
        {
            const auto stage = root / (std::string(staging_prefix) + r.nonce);
            const auto source_payload = directory_identity(stage / r.input), target_payload = directory_identity(root / r.output);
            const auto source_meta = directory_identity(stage / (r.input + ".sce_sys"));
            const auto target_meta = directory_identity(root / (r.output + ".sce_sys"));
            const auto old_place = directory_identity(root / r.original), saved = directory_identity(root / r.backup);
            const bool committed = target_payload == r.payload_id;
            const bool has_meta = r.has_meta();
            const auto& old_id = r.old_id;
            const auto& meta_id = r.meta_id;
            // Check ALL destinations before the first mutation, including both spellings on
            // case-sensitive directories. Recovery never merges or overwrites an unknown tree.
            if ((!saved.empty() && saved != old_id) ||
                (!old_place.empty() && old_place != old_id && (!has_meta || old_place != meta_id)) ||
                (!target_meta.empty() && target_meta != old_id && (!has_meta || target_meta != meta_id)) ||
                (!source_meta.empty() && (!has_meta || source_meta != meta_id)) ||
                (!target_payload.empty() && !committed) ||
                (!source_payload.empty() && source_payload != r.payload_id) ||
                (committed && !source_payload.empty()) || (r.state == "C" && !committed) ||
                (!saved.empty() && (old_place == old_id || target_meta == old_id))) return std::nullopt;
            if (has_meta && ((source_meta == meta_id) == (target_meta == meta_id))) return std::nullopt;
            if (committed && (old_place == old_id || target_meta == old_id ||
                (has_meta && target_meta != meta_id))) return std::nullopt;
            return orphan_state{old_place == old_id || target_meta == old_id, old_place == old_id, !saved.empty(),
                has_meta && target_meta == meta_id, source_payload == r.payload_id, committed};
        }

        // Without stable identities, a folder's presence under the journal's unique names decides.
        // FAT32 and exFAT are case-insensitive, so both slot spellings must name one folder.
        std::optional<orphan_state> locate_by_name(const fs::path& root, const orphan_record& r)
        {
            const auto stage = root / (std::string(staging_prefix) + r.nonce);
            const auto canonical = root / (r.output + ".sce_sys");
            std::array places{stage / r.input, root / r.output, stage / (r.input + ".sce_sys"), canonical,
                root / r.original, root / r.backup};
            std::array<bool, 6> present{};
            for (size_t i = 0; i < places.size(); ++i)
            {
                const auto id = directory_identity(places[i]);
                if (id == "unsafe") return std::nullopt;
                present[i] = !id.empty();
            }
            const auto [staged, published, meta_staged, at_slot, at_original, backup] = present;
            if (at_slot && at_original && r.original != r.output + ".sce_sys" &&
                paths::inspect(canonical).path.native() != paths::inspect(root / r.original).path.native()) return std::nullopt;
            const bool slot = at_slot || at_original;
            const bool has_meta = r.has_meta();
            if (published)
            {
                // Committed: the old metadata is quarantined and the new pair is in place.
                if (staged || meta_staged || slot != has_meta || (r.state == "P" && !backup)) return std::nullopt;
                return orphan_state{false, false, backup, has_meta, false, true};
            }
            if (r.state != "P" || !staged) return std::nullopt;
            if (backup)
            {
                if (has_meta ? meta_staged == slot : slot || meta_staged) return std::nullopt;
                return orphan_state{false, false, true, has_meta && slot, true, false};
            }
            // Before quarantine: the old metadata is still at its original spelling.
            if (!at_original || meta_staged != has_meta) return std::nullopt;
            return orphan_state{true, true, false, false, true, false};
        }

        std::optional<orphan_state> locate(const fs::path& root, const orphan_record& r)
        {
            return stable_identities(root) ? locate_by_identity(root, r) : locate_by_name(root, r);
        }

        enum class restore_step { none, move_backup, discard };

        // The way out applies only when the new payload is gone from both staging and the
        // slot, no publish record is pending, and the old metadata can go back without
        // replacing anything: its backup matches and the slot is free, or it is already back.
        restore_step restore_plan(const fs::path& root, const orphan_record& r)
        {
            const auto publishing = paths::inspect(root / ".roster-publish", true);
            if (publishing.error != paths::path_error::none || publishing.present) return restore_step::none;
            const auto stage = root / (std::string(staging_prefix) + r.nonce);
            const auto stable = stable_identities(root);
            const auto staged = directory_identity(stage / r.input), published = directory_identity(root / r.output);
            const auto saved = directory_identity(root / r.backup), old_place = directory_identity(root / r.original);
            const auto slot = directory_identity(root / (r.output + ".sce_sys"));
            for (const auto* id : {&staged, &published, &saved, &old_place, &slot})
                if (*id == "unsafe") return restore_step::none;
            if (!staged.empty() || !published.empty()) return restore_step::none;
            if (!saved.empty())
                return (!stable || saved == r.old_id) && old_place.empty() && slot.empty()
                    ? restore_step::move_backup : restore_step::none;
            return !old_place.empty() && (!stable || old_place == r.old_id) ? restore_step::discard : restore_step::none;
        }

        std::string recover_journal(const fs::path& root, check_context check)
        {
            orphan_record r;
            if (const auto read = read_orphan(root, r, check); read == "absent")
            {
                auto error = recover_publish(root, check);
                if (!error.empty()) check.failed(".roster-publish", "recover");
                return error;
            }
            else if (!read.empty()) return read;
            const auto state = locate(root, r);
            if (!state) return "recovery";
            const bool has_meta = r.has_meta();
            const auto stage = root / (std::string(staging_prefix) + r.nonce);
            const auto from_meta = stage / (r.input + ".sce_sys"), to_meta = root / (r.output + ".sce_sys");

            // A durable publish may have been interrupted between its two moves. Validate
            // its record against this one before allowing the forward recovery to mutate.
            bool publishing{};
            {
                const auto marker = paths::inspect(root / ".roster-publish", true, true);
                if (marker.error != paths::path_error::none)
                {
                    check.failed(".roster-publish", "inspect", marker.windows_error);
                    return "recovery";
                }
                publishing = marker.present;
                if (publishing)
                {
                    std::array<char, 60> record{};
                    const auto prefix = r.nonce + " " + r.input + " " + r.output + " ";
                    if (marker.directory || marker.links != 1 || marker.length != record.size() ||
                        !check.read(marker, record, ".roster-publish") ||
                        std::string_view(record.data(), 59) != prefix || record[59] < '0' || record[59] > '3' ||
                        ((record[59] - '0') & 1) != int(has_meta) || state->old_in_place ||
                        (!state->committed && (!state->backup || !state->payload_staged))) return "recovery";
                    if ((record[59] - '0') & 2)
                    {
                        const auto choice = paths::inspect(root / ".roster-choice", true, true);
                        std::array<char, 23> bytes{};
                        if (choice.error != paths::path_error::none || (choice.present &&
                            (choice.directory || choice.links != 1 || choice.length != bytes.size() ||
                             !check.read(choice, bytes, ".roster-choice") ||
                             std::string_view(bytes.data(), bytes.size()) != "A0 " + r.output)))
                        {
                            check.failed(".roster-choice", "validate", choice.windows_error);
                            return "recovery";
                        }
                    }
                }
            }
            if (publishing)
            {
                if (auto error = recover_publish(root, check); !error.empty()) return error;
                return recover_journal(root, check);
            }
            if (state->committed)
            {
                if (r.state != "C")
                {
                    auto text = r.text;
                    text[0] = 'C';
                    if (!paths::atomically_write(paths::inspect(root), ".roster-orphan", text)) return "recovery";
                }
                // The import is complete. The old metadata goes to the Recycle Bin; if Windows
                // refuses, it stays under its unique backup name and the listing reports it.
                // Never a permanent delete.
                if (state->backup) recycle_backup(root / r.backup);
            }
            else
            {
                if (!state->payload_staged || (!state->backup && !state->old_at_original)) return "recovery";
                if (state->meta_published && !move_new(to_meta, from_meta, check)) return "recovery";
                if (state->backup && !move_new(root / r.backup, root / r.original, check)) return "recovery";
            }
            return delete_marker(root, ".roster-orphan", check);
        }

        fs::path journal_folder(const fs::path& root)
        {
            const auto folder = paths::inspect(root, true);
            return folder.error == paths::path_error::none ? folder.path : root;
        }

        // A refused orphan recovery names its journal and backup, and a pending publish record
        // when there is one (it also rules out the way out). "journal-restore" offers the way
        // out; an unreadable journal leaves the backup name empty.
        std::string describe_journal(const fs::path& root)
        {
            const auto folder = journal_folder(root);
            const auto journal = folder / ".roster-orphan";
            if (!paths::inspect(journal, true).present) return "recovery";
            const auto publish = paths::inspect(folder / ".roster-publish", true);
            const auto pending = publish.present || publish.error != paths::path_error::none
                ? "|" + utils::string::path_to_utf8(folder / ".roster-publish") : std::string{};
            const auto text = utils::string::path_to_utf8(journal) + "|";
            orphan_record r;
            if (!read_orphan(folder, r).empty()) return "journal:" + text + pending;
            return (restore_plan(folder, r) == restore_step::none ? "journal:" : "journal-restore:") + text +
                utils::string::path_to_utf8(folder / r.backup) + pending;
        }

        // Pending journal and publish records are left alone while the game runs.
        std::string recover_transactions(const fs::path& root, bool playing = false, check_context check = {})
        {
            if (playing)
                for (const auto* name : {".roster-orphan", ".roster-publish"})
                    if (paths::inspect(root / name, true).present) return "playing";
            const auto error = recover_journal(root, check);
            if (!error.empty()) check.failed(".roster-orphan", "recover");
            return error == "recovery" ? describe_journal(root) : error;
        }

        // An orphan backup without a journal was kept after the Recycle Bin refused it.
        std::string kept_backup(const paths::location& root)
        {
            if (root.error != paths::path_error::none || !root.directory ||
                paths::inspect(root.path / ".roster-orphan", true).present) return {};
            constexpr std::string_view prefix = ".roster-orphan-";
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root.path), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (name.size() != prefix.size() + 17 + 20 || !name.starts_with(prefix) || name[prefix.size() + 16] != '-' ||
                    name.substr(prefix.size(), 16).find_first_not_of("0123456789abcdef") != name.npos) continue;
                const auto slot = parse_slot(name.substr(prefix.size() + 17));
                if (slot && !slot->metadata && slot->name == name.substr(prefix.size() + 17))
                    return "backup-kept:" + utils::string::path_to_utf8(root.path / it->path().filename());
            }
            return {};
        }

        std::int64_t folder_time(const paths::location& folder)
        {
            FILETIME modified{};
            if (!GetFileTime(folder.pins.back().get(), nullptr, nullptr, &modified)) return 0;
            const auto ticks = (static_cast<std::uint64_t>(modified.dwHighDateTime) << 32) | modified.dwLowDateTime;
            constexpr std::int64_t unix_epoch = 11644473600;
            return (std::max)(0ll, static_cast<std::int64_t>(ticks / 10'000'000) - unix_epoch);
        }

        size_t write_zip(void* state, mz_uint64 offset, const void* data, size_t count)
        {
            const auto& output = *static_cast<const archive::output_file*>(state);
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>(offset);
            return SetFilePointerEx(output.file.get(), position, nullptr, FILE_BEGIN) && output.write(data, count)
                ? count : 0;
        }

        struct zip_input
        {
            const paths::location& file;
            std::uint64_t end{};
            bool failed{};
        };

        size_t read_zip_input(void* state, mz_uint64 offset, void* data, size_t count)
        {
            auto& input = *static_cast<zip_input*>(state);
            if (input.failed || offset >= input.file.length) return 0;
            count = static_cast<size_t>((std::min)(std::uint64_t(count), input.file.length - offset));
            if (!paths::read_at(input.file.pins.back().get(), offset, {static_cast<char*>(data), count}))
            {
                input.failed = true;
                return 0;
            }
            input.end = (std::max)(input.end, offset + count);
            return count;
        }

        bool write_archive(const fs::path& parent, const fs::path& filename, const fs::path& root, const save& save,
                           bool& created)
        {
            auto output = archive::create_output(parent, filename);
            if (!output.file) return false;
            created = true;
            mz_zip_archive zip{};
            zip.m_pWrite = write_zip;
            zip.m_pIO_opaque = &output;
            if (!mz_zip_writer_init(&zip, 0)) return false;
            const auto end = utils::finally([&] { mz_zip_writer_end(&zip); });
            for (const auto& item : save.entries)
            {
                auto path = utils::string::convert(item.output.generic_wstring());
                if (item.input.directory)
                {
                    path += '/';
                    if (!mz_zip_writer_add_mem(&zip, path.c_str(), nullptr, 0, 0)) return false;
                    continue;
                }
                const auto file = paths::inspect(root / item.input.relative, false, true);
                if (file.error != paths::path_error::none || file.directory || file.links != 1 || file.length != item.input.size)
                    return false;
                zip_input input{file};
                if (!mz_zip_writer_add_read_buf_callback(&zip, path.c_str(), read_zip_input, &input,
                    file.length, nullptr, nullptr, 0, MZ_DEFAULT_LEVEL, nullptr, 0, nullptr, 0) ||
                    input.failed || input.end != file.length) return false;
            }
            return mz_zip_writer_finalize_archive(&zip) && FlushFileBuffers(output.file.get());
        }
    }

    std::filesystem::path folder(const std::filesystem::path& install, const games::game_descriptor& game)
    {
        return game.roster_saves ? install / "data/profiles/default/engine/user" / game.roster_saves->user_relative_path : fs::path{};
    }

    metadata parse_param(const std::string_view bytes)
    {
        // The engine's disk record has three fixed-width strings followed by two 32-bit
        // fields, Unix seconds as int64, and 32 reserved bytes.
        if (bytes.size() != 1328) return {};
        metadata result;
        const auto title = bytes.substr(0, 128);
        if (const auto end = title.find('\0'); end != title.npos && end != 0)
        {
            const auto text = title.substr(0, end);
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) &&
                std::ranges::none_of(text, [](unsigned char ch) { return ch < 32 || ch == 127; })) result.title = text;
        }
        std::int64_t mtime{};
        std::memcpy(&mtime, bytes.data() + 1288, sizeof(mtime));
        if (mtime > 0 && mtime <= 253402300799) result.mtime = mtime;
        return result;
    }

    listing list(const fs::path& root, bool recover_removal)
    {
        listing result;
        const check_context check{&result.failure, "active"};
        paths::handle lock;
        if (recover_removal && paths::inspect(root, true).present)
        {
            lock = lock_rosters(root, check);
            if (!lock) { result.error = "busy"; return result; }
            result.error = recover_transactions(root, false, check);
            if (!result.error.empty()) return result;
            result.error = recover_removals(root, false, check);
            if (!result.error.empty()) return result;
        }
        const auto directory = paths::inspect(root, true);
        const auto slots = find_slots(directory, check);
        if (!slots)
        {
            result.error = "target";
            return result;
        }
        result.notice = kept_backup(directory);
        for (const auto& [name, slot] : *slots)
        {
            if (slot.ambiguous) continue;
            const auto incomplete = slot.payload.empty();
            const auto primary = paths::inspect(incomplete ? slot.metadata : slot.payload);
            if (!primary.directory || primary.error != paths::path_error::none) continue;
            const auto display = incomplete ? name : utils::string::path_to_utf8(slot.payload.filename());
            row save{display, display, folder_time(primary), 0, incomplete};
            std::vector<entry> members;
            const auto collect = [&](const fs::path& part)
            {
                members.push_back({part.filename(), 0, true});
                return collect_folder(part, part.filename(), members);
            };
            auto error = collect(primary.path);
            if (error.empty() && !incomplete && !slot.metadata.empty()) error = collect(slot.metadata);
            inventory validated;
            if (error.empty()) error = plan(members, validated, save.size);
            save.invalid = !error.empty();
            if (!save.invalid && !incomplete && !slot.metadata.empty())
            {
                for (const auto& item : validated.at(name).entries)
                {
                    if (item.input.directory || item.input.size != 1328 || item.output.filename() != "param.bin") continue;
                    // Use the enumerated spelling, then read only through its checked handle.
                    const auto param = paths::inspect(directory.path / item.input.relative, false, true);
                    std::array<char, 1328> bytes{};
                    if (param.error == paths::path_error::none && !param.directory && param.links == 1 &&
                        param.length == bytes.size() && paths::read_at(param.pins.back().get(), 0, bytes))
                    {
                        const auto details = parse_param({bytes.data(), bytes.size()});
                        if (!details.title.empty()) save.title = details.title;
                        if (details.mtime) save.mtime = details.mtime;
                    }
                }
            }
            result.saves.push_back(std::move(save));
        }
        return result;
    }

    fs::path payload_folder(const fs::path& root, std::string_view name)
    {
        const auto selected = select(paths::inspect(root), name);
        return selected ? selected->payload : fs::path{};
    }

    import_result install(const fs::path& root, const fs::path& source, bool is_zip, std::span<const std::string> approved_clashes,
                          std::span<const std::string> reserved_slots, bool durable, bool activate_first, bool playing, const std::function<bool()>& cancelled)
    {
        import_result result;
        const auto input = paths::inspect(source, false, is_zip);
        if (input.error != paths::path_error::none || input.directory == is_zip || (is_zip && input.links != 1))
        {
            result.error = "source";
            return result;
        }
        if (is_zip && input.length > bytes_per_zip) { result.error = "limits"; return result; }
        if (cancelled && cancelled()) { result.error = "cancelled"; return result; }
        archive::zip_reader zip;
        std::vector<entry> entries;
        if (is_zip)
        {
            constexpr archive::zip_limits limits{.entries = entries_per_import};
            switch (zip.open(input.path, limits))
            {
            case archive::zip_open::success: result.error = collect_zip(zip, entries); break;
            case archive::zip_open::too_many_entries:
            case archive::zip_open::metadata_limit: result.error = "limits"; break;
            case archive::zip_open::invalid: result.error = "read"; break;
            }
        }
        else result.error = collect_folder(input.path, {}, entries);
        if (!result.error.empty()) return result;
        inventory saves;
        std::uint64_t total{};
        result.error = plan(entries, saves, total);
        if (!result.error.empty()) return result;

        const auto destination = paths::inspect(root, true);
        if (destination.error != paths::path_error::none || (destination.present && !destination.directory))
        {
            result.error = "target";
            return result;
        }
        const auto lock = lock_rosters(destination.path);
        if (!lock)
        {
            result.error = "busy";
            return result;
        }
        const auto target = paths::ensure_directory(destination.path);
        if (target.error == paths::path_error::none && target.directory)
        {
            result.error = recover_transactions(target.path, playing);
            if (!result.error.empty()) return result;
        }
        if (target.error != paths::path_error::none || !target.directory || !clear_staging(target.path))
        {
            result.error = "target";
            return result;
        }
        result.error = recover_removals(target.path, playing);
        if (!result.error.empty()) return result;
        auto slots = find_slots(target);
        if (!slots)
        {
            result.error = "target";
            return result;
        }
        for (const auto& name : reserved_slots)
            (*slots)[upper_ascii(name)].ambiguous = true;
        for (const auto& [name, save] : saves)
            if (const auto at = slots->find(name); at != slots->end() && (at->second.ambiguous || !at->second.payload.empty()))
                result.clashes.push_back(name);
        if (std::ranges::any_of(result.clashes, [&](const auto& name)
            { return std::ranges::find(approved_clashes, name) == approved_clashes.end(); })) return result;
        result.clashes.clear();

        if (!available_space(destination.existing, total))
        {
            result.error = "space";
            return result;
        }
        const auto request = versions::request_id();
        const auto stage = target.path / (std::string(staging_prefix) + request);
        if (target.error != paths::path_error::none || !target.directory || request.empty() ||
            !CreateDirectoryW(paths::extended(stage).c_str(), nullptr))
        {
            result.error = "target";
            return result;
        }
        const auto cleanup = utils::finally([&]
        {
            std::error_code ignored;
            if (!paths::inspect(target.path / ".roster-publish", true).present &&
                !paths::inspect(target.path / ".roster-orphan", true).present)
                fs::remove_all(paths::extended(stage), ignored);
        });
        const auto staged = paths::inspect(stage);
        if (!staged.directory || staged.error != paths::path_error::none)
        {
            result.error = "target";
            return result;
        }

        for (const auto& [name, save] : saves)
        {
            const auto rename = [&]
            {
                const auto at = slots->find(name);
                return at != slots->end() && (at->second.ambiguous || !at->second.payload.empty());
            }();
            auto output = name;
            if (rename)
            {
                output.clear();
                for (unsigned tries = 0; tries < 32 && output.empty(); ++tries)
                {
                    const auto random = versions::request_id();
                    if (random.empty()) break;
                    auto candidate = "ROST" + upper_ascii(random);
                    if (!saves.contains(candidate) && !slots->contains(candidate)) output = std::move(candidate);
                }
            }
            if (output.empty())
            {
                result.skipped.push_back({name, "slot"});
                continue;
            }
            if (!available_space(target.path, save.size))
            {
                result.skipped.push_back({name, "space"});
                continue;
            }
            if (!std::ranges::all_of(save.entries, [&](const save_entry& item)
                { return copy_entry(staged.path, input.path, item, is_zip ? &zip : nullptr, cancelled); }))
            {
                if (cancelled && cancelled()) { result.error = "cancelled"; return result; }
                result.skipped.push_back({name, is_zip ? "zip" : "copy"});
                continue;
            }
            if (cancelled && cancelled()) { result.error = "cancelled"; return result; }
            const auto current = find_slots(target);
            if (!current)
            {
                result.skipped.push_back({name, "changed"});
                continue;
            }
            // The journal survives both an interrupted publish and interrupted recovery.
            const auto orphan_backup = target.path / (".roster-orphan-" + request + "-" + output);
            bool orphan_recorded{};
            const auto existing = current->find(output);
            if (existing != current->end())
            {
                const auto& slot = existing->second;
                if (rename || slot.ambiguous || !slot.payload.empty())
                {
                    result.skipped.push_back({name, "changed"});
                    continue;
                }
                const auto safe = [&]
                {
                    const auto orphan = paths::inspect(slot.metadata);
                    return orphan.directory && orphan.error == paths::path_error::none;
                }();
                if (!safe || !record_orphan(target.path, staged.path, slot.metadata, orphan_backup, name, output, save.metadata))
                {
                    result.skipped.push_back({name, "recovery"});
                    break;
                }
                orphan_recorded = true;
                if (!move_new(slot.metadata, orphan_backup))
                {
                    result.skipped.push_back({name, "publish"});
                    if (auto error = recover_transactions(target.path); !error.empty()) result.error = error;
                    break;
                }
            }
            if (auto error = publish(staged.path, target.path, name, output, save.metadata, durable, activate_first && result.installed == 0); !error.empty())
            {
                result.skipped.push_back({name, std::move(error)});
                if (orphan_recorded && !paths::inspect(target.path / ".roster-publish", true).present)
                    result.error = recover_transactions(target.path);
                if (durable || orphan_recorded) break;
                continue;
            }
            if (orphan_recorded)
            {
                result.error = recover_transactions(target.path);
                if (!result.error.empty()) break;
            }
            slots->try_emplace(output);
            ++result.installed;
            result.installed_names.push_back(output);
            result.renamed += rename;
            result.normalized += save.normalized;
        }
        return result;
    }

    std::string export_zip(const fs::path& root, std::string_view name, const fs::path& destination)
    {
        const auto directory = paths::inspect(root);
        const auto selected = select(directory, name);
        if (!selected) return "missing";
        std::vector<entry> entries;
        const auto collect = [&](const fs::path& part)
        {
            entries.push_back({part.filename(), 0, true});
            return collect_folder(part, part.filename(), entries);
        };
        if (auto error = collect(selected->payload); !error.empty()) return error;
        if (!selected->metadata.empty())
            if (auto error = collect(selected->metadata); !error.empty()) return error;
        inventory saves;
        std::uint64_t total{};
        if (auto error = plan(entries, saves, total); !error.empty()) return error;

        const auto target = paths::inspect(destination, true);
        if (target.error != paths::path_error::none ||
            CompareStringOrdinal(destination.extension().c_str(), -1, L".zip", -1, TRUE) != CSTR_EQUAL) return "export";
        if (target.present) return "exists";
        if (target.existing != target.path.parent_path()) return "export";
        if (!available_space(target.existing, total + 1024 * 1024)) return "space";
        const auto request = versions::request_id();
        if (request.empty()) return "export";
        const auto temporary = fs::path(".roster-" + request + ".tmp");
        const auto file = target.existing / temporary;
        bool created = false;
        const auto cleanup = utils::finally([&] { if (created) DeleteFileW(paths::extended(file).c_str()); });
        if (!write_archive(target.existing, temporary, directory.path, saves.begin()->second, created) ||
            !move_new(file, target.path)) return "export";
        return {};
    }

    std::string remove(const fs::path& root, std::string_view name, bool playing)
    {
        if (playing) return "playing";
        const auto directory = paths::inspect(root);
        if (directory.error != paths::path_error::none || !directory.directory) return "missing";
        const auto lock = lock_rosters(directory.path);
        if (!lock) return "busy";
        if (auto error = recover_transactions(directory.path); !error.empty()) return error;
        if (auto error = recover_removals(directory.path); !error.empty()) return error;
        const auto selected = select(directory, name, true);
        if (!selected) return "missing";
        const std::array folders{selected->payload, selected->metadata};
        const auto nonce = versions::request_id();
        if (nonce.empty()) return "recycle";
        const auto stage = directory.path / (".roster-remove-" + nonce);
        unsigned count{};
        for (const auto& folder : folders)
        {
            if (folder.empty()) continue;
            if (auto error = check_recycle_tree(folder, stage / folder.filename(), count); !error.empty()) return error;
        }

        if (!CreateDirectoryW(paths::extended(stage).c_str(), nullptr)) return "recycle";
        const auto restore = [&]
        {
            const auto error = recover_removals(directory.path);
            return error.empty() ? std::string("recycle") : error;
        };
        for (const auto& folder : folders)
        {
            if (!folder.empty() && !move_new(folder, stage / folder.filename())) return restore();
        }
        // The container goes to the Recycle Bin as a unit; on refusal, restore the pair.
        return shell_recycle(stage) ? std::string{} : restore();
    }
}

// Forward-only transactions contain slot identifiers, never filesystem paths.
namespace roster_saves
{
    namespace
    {
        struct move_record { char direction{}; bool metadata{}; std::string name; };

        std::optional<move_record> read_move(const fs::path& root, const char* label, bool& exists, check_context check)
        {
            const auto file = paths::inspect(root / label, true, true);
            exists = file.present || file.error != paths::path_error::none;
            if (!exists) return std::nullopt;
            if (file.error != paths::path_error::none || file.directory || file.links != 1 || file.length != 23)
            {
                check.failed(label, file.error == paths::path_error::none ? "validate" : "inspect", file.windows_error);
                return std::nullopt;
            }
            std::array<char, 23> bytes{};
            if (!check.read(file, bytes, label) || bytes[2] != ' ' ||
                (bytes[0] != 'A' && bytes[0] != 'P') || (bytes[1] != '0' && bytes[1] != '1'))
            {
                check.failed(label, "validate");
                return std::nullopt;
            }
            const std::string name(bytes.data() + 3, 20);
            const auto slot = parse_slot(name);
            if (!slot || slot->metadata || slot->name != name)
            {
                check.failed(label, "validate");
                return std::nullopt;
            }
            return move_record{bytes[0], bytes[1] == '1', name};
        }

        bool write_move(const library& store, const char* filename, const move_record& record)
        {
            const auto parent = paths::ensure_directory(store.inactive);
            return paths::atomically_write(parent, filename,
                std::string(1, record.direction) + (record.metadata ? "1 " : "0 ") + record.name,
                paths::write_policy::create_only);
        }

        std::string finish_transfer(const library& store, check_context check = {})
        {
            bool exists{};
            const auto record = read_move(store.inactive, ".roster-transfer", exists, check);
            if (!exists) return {};
            if (!record) return "recovery";
            const auto& source = record->direction == 'A' ? store.inactive : store.active;
            const auto& target = record->direction == 'A' ? store.active : store.inactive;
            const auto payload = [&] { return finish_part(source / record->name, target / record->name, check); };
            const auto metadata = [&] { return !record->metadata || finish_part(
                source / (record->name + ".sce_sys"), target / (record->name + ".sce_sys"), check); };
            // Hide the payload first when parking; expose it last when publishing.
            if (!(record->direction == 'A' ? metadata() && payload() : payload() && metadata())) return "recovery";
            return delete_marker(store.inactive, ".roster-transfer", check);
        }

        std::string transfer(const library& store, const std::string& name, char direction, check_context check = {})
        {
            const auto& source = direction == 'A' ? store.inactive : store.active;
            const auto& target = direction == 'A' ? store.active : store.inactive;
            const auto selected = select(paths::inspect(source), name, true);
            if (!selected || selected->payload.empty()) return "missing";
            const auto destination = find_slots(paths::inspect(target));
            if (!destination || destination->contains(name)) return "changed";
            if (!write_move(store, ".roster-transfer", {direction, !selected->metadata.empty(), name}))
            {
                check.failed(".roster-transfer", "write");
                return "recovery";
            }
            return finish_transfer(store, check);
        }

        std::string recover_library(const library& store, bool playing, listing::diagnostic* detail = nullptr)
        {
            const check_context current{detail, "active"}, parked{detail, "inactive"};
            const auto active_lock = lock_rosters(store.active, current);
            const auto inactive_lock = lock_rosters(store.inactive, parked);
            if (!active_lock || !inactive_lock) return "busy";
            if (auto error = recover_transactions(store.active, playing, current); !error.empty()) return error;
            if (auto error = recover_transactions(store.inactive, false, parked); !error.empty()) return error;
            if (auto error = recover_removals(store.active, playing, current); !error.empty()) return error;
            if (auto error = recover_removals(store.inactive, false, parked); !error.empty()) return error;
            if (!clear_staging(store.inactive, parked)) return "recovery";
            bool transfer_exists{}, choice_exists{};
            const auto pending = read_move(store.inactive, ".roster-transfer", transfer_exists, parked);
            const auto choice = read_move(store.inactive, ".roster-choice", choice_exists, parked);
            if ((!pending && transfer_exists) || (!choice && choice_exists)) return "recovery";
            if (!transfer_exists && !choice_exists) return {};
            if (playing) return "playing";
            if (auto error = finish_transfer(store, parked); !error.empty())
            {
                parked.failed(".roster-transfer", "recover");
                return error;
            }
            if (!choice) return {};
            if (choice->direction != 'A')
            {
                parked.failed(".roster-choice", "validate");
                return "recovery";
            }
            const auto active = find_slots(paths::inspect(store.active), current);
            const auto inactive = find_slots(paths::inspect(store.inactive), parked);
            if (!active || !inactive || (!active->contains(choice->name) && !inactive->contains(choice->name)))
            {
                parked.failed(".roster-choice", "resolve-slot");
                return "recovery";
            }
            for (const auto& [name, slot] : *active)
            {
                if (name == choice->name || slot.payload.empty()) continue;
                if (auto error = transfer(store, name, 'P', parked); !error.empty()) return error;
            }
            if (inactive->contains(choice->name))
                if (auto error = transfer(store, choice->name, 'A', parked); !error.empty()) return error;
            return delete_marker(store.inactive, ".roster-choice", parked);
        }

        paths::handle lock_library(const library& store, listing::diagnostic* detail = nullptr)
        {
            const auto ensured = [&](const paths::location& folder, std::string_view area)
            {
                if (!folder.directory) check_context{detail, area}.failed("roster-folder", "ensure-directory", folder.windows_error);
                return folder.directory;
            };
            if (!ensured(paths::ensure_directory(store.active), "active") ||
                !ensured(paths::ensure_directory(store.inactive), "inactive")) return {};
            return lock_rosters(store.inactive / "library", {detail, "library"});
        }

        std::string choose_active(const library& store, std::string_view name)
        {
            const auto slot = parse_slot(name);
            if (!slot || slot->metadata) return "missing";
            const auto selected = select(paths::inspect(store.inactive), name);
            const auto existing = select(paths::inspect(store.active), name);
            if (!selected && !existing) return "missing";
            if (selected && existing) return "changed";
            if (!write_move(store, ".roster-choice", {'A', false, slot->name})) return "recovery";
            return recover_library(store, false);
        }
    }

    library folders(const fs::path& install, const games::game_descriptor& game)
    {
        return {folder(install, game), game.roster_saves && game.roster_saves->single_active
            ? install / "data/profiles/default/engine/roster-saves-inactive" / game.title_id : fs::path{}};
    }

    listing list(const library& store, bool playing)
    {
        if (store.inactive.empty()) return list(store.active, !playing);
        listing::diagnostic failure{};
        const auto lock = lock_library(store, &failure);
        if (!lock) return {.error = "busy", .failure = failure};
        const auto recovery = recover_library(store, playing, &failure);
        auto result = list(store.active, !playing);
        const auto inactive = list(store.inactive);
        if (!recovery.empty())
        {
            result.error = recovery;
            result.failure = failure;
        }
        else if (!inactive.error.empty())
        {
            result.error = inactive.error;
            result.failure = inactive.failure;
            result.failure.area = "inactive";
        }
        if (result.notice.empty()) result.notice = inactive.notice;
        result.multiple_active = std::ranges::count_if(result.saves, [](const row& save) { return !save.incomplete; }) > 1;
        for (auto save : inactive.saves) { save.active = false; result.saves.push_back(std::move(save)); }
        return result;
    }

    std::string listing::log_detail() const
    {
        if (error.empty()) return {};
        // Journal errors contain absolute paths used by the recovery UI. Never log their text.
        const auto reason = error.starts_with("journal:") ? "journal" :
            error.starts_with("journal-restore:") ? "journal-restore" :
            error == "busy" || error == "target" || error == "playing" || error == "missing" ||
            error == "changed" ? error.c_str() : "recovery";
        return std::format("reason={} area={} file={} operation={} win32={}", reason,
            failure.area.empty() ? "library" : failure.area, failure.file.empty() ? "roster-folder" : failure.file,
            failure.operation.empty() ? "recover" : failure.operation,
            failure.windows_error ? std::to_string(failure.windows_error) : "n/a");
    }

    install_listing list_for_install(const fs::path& install, const library& store, const bool playing)
    {
        // The Play worker may still be acquiring its shared runtime lease.
        if (playing) return {list(store, true), true};
        const parts::runtime_lease idle(install, true);
        const bool running = !idle;
        return {list(store, running), running};
    }

    std::string make_active(const library& store, std::string_view name, bool playing)
    {
        if (playing) return "playing";
        if (store.inactive.empty()) return "unsupported";
        const auto lock = lock_library(store);
        if (!lock) return "busy";
        if (auto error = recover_library(store, false); !error.empty()) return error;
        return choose_active(store, name);
    }

    std::string park(const library& store, std::string_view name, bool playing)
    {
        if (playing) return "playing";
        if (store.inactive.empty()) return "unsupported";
        const auto lock = lock_library(store);
        if (!lock) return "busy";
        if (auto error = recover_library(store, false); !error.empty()) return error;
        const auto slot = parse_slot(name);
        return slot && !slot->metadata ? transfer(store, slot->name, 'P') : "missing";
    }

    import_result install(const library& store, const fs::path& source, bool is_zip,
        std::span<const std::string> approved, install_mode mode, bool playing, const std::function<bool()>& cancelled)
    {
        if (store.inactive.empty()) return install(store.active, source, is_zip, approved, {}, false, false, playing, cancelled);
        import_result result;
        const auto lock = lock_library(store);
        if (!lock) { result.error = "busy"; return result; }
        result.error = recover_library(store, playing);
        if (!result.error.empty()) return result;
        const auto active = list(store.active, !playing);
        if (!active.error.empty()) { result.error = active.error; return result; }
        const auto has_active = std::ranges::any_of(active.saves, [](const row& save) { return !save.incomplete; });
        if (mode == install_mode::automatic && (has_active || playing)) { result.needs_choice = true; return result; }
        const bool activate = mode != install_mode::inactive;
        if (activate && playing) { result.error = "playing"; return result; }
        std::vector<std::string> reserved;
        for (const auto& save : active.saves) reserved.push_back(save.name);
        result = install(store.inactive, source, is_zip, approved, reserved, true, activate, playing, cancelled);
        if (activate && !result.installed_names.empty()) result.error = recover_library(store, false);
        return result;
    }

    std::string export_zip(const library& store, std::string_view name, bool inactive, const fs::path& destination)
    {
        if (store.inactive.empty()) return export_zip(store.active, name, destination);
        const auto lock = lock_library(store);
        if (!lock) return "busy";
        return export_zip(inactive ? store.inactive : store.active, name, destination);
    }

    std::string remove(const library& store, std::string_view name, bool inactive, bool playing)
    {
        if (playing) return "playing";
        if (store.inactive.empty()) return remove(store.active, name, false);
        const auto lock = lock_library(store);
        if (!lock) return "busy";
        if (auto error = recover_library(store, false); !error.empty()) return error;
        return remove(inactive ? store.inactive : store.active, name, false);
    }

    std::string restore_backup(const library& store, std::string_view journal, bool playing)
    {
        if (playing) return "playing";
        paths::handle library_lock;
        if (!store.inactive.empty() && !(library_lock = lock_library(store))) return "busy";
        for (const auto& root : {store.active, store.inactive})
        {
            if (root.empty()) continue;
            const auto folder = journal_folder(root);
            const auto path = utils::string::path_to_utf8(folder / ".roster-orphan");
            if (path != journal) continue;
            const auto lock = lock_rosters(folder);
            if (!lock) return "busy";
            // Re-check under the lock: act only on the confirmed journal and its own backup.
            orphan_record r;
            if (!read_orphan(folder, r).empty()) return "recovery";
            const auto step = restore_plan(folder, r);
            if (step == restore_step::none) return "recovery";
            if (step == restore_step::move_backup && !move_new(folder / r.backup, folder / r.original)) return "recovery";
            return DeleteFileW(paths::extended(folder / ".roster-orphan").c_str()) ? "" : "recovery";
        }
        return "changed";
    }
}
