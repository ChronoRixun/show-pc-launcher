#include "std_include.hpp"
#include "roster_saves.hpp"

#include "games/game.hpp"
#include "tools/archive.hpp"

#include <ShlObj.h>
#include <array>
#include <atlbase.h>
#include <cstring>
#include <map>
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
        constexpr auto files_per_save = 256u;
        constexpr auto bytes_per_import = 512ull * 1024 * 1024;
        constexpr auto entries_per_import = 4096u;
        constexpr std::string_view staging_prefix = ".roster-";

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
        };

        // Validate each entry before descending or opening it. The reader pins ancestors again
        // when copying a file so a source folder can never redirect a read through a junction.
        std::string collect_folder(const fs::path& folder, const fs::path& base, std::vector<entry>& entries)
        {
            const auto root = paths::inspect(folder);
            if (root.error != paths::path_error::none || !root.directory) return "unsafe";
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root.path), ec), end; !ec && it != end; it.increment(ec))
            {
                if (entries.size() >= entries_per_import) return "limits";
                const auto name = it->path().filename();
                const auto relative = base / name;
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

        std::string collect_zip(archive::zip_reader& zip, std::vector<entry>& entries)
        {
            const auto count = zip.count();
            if (count > entries_per_import) return "limits";
            // Directory entries are optional in a ZIP. Reject duplicate files, duplicate explicit
            // directories, case variants and files that another entry uses as a directory.
            enum class node { implied_directory, directory, file };
            std::map<fs::path, node, path_less> nodes;
            for (mz_uint index = 0; index < count; ++index)
            {
                const auto item = zip.entry(index);
                if (!item) return "unsafe";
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
                entries.push_back({item->relative, item->size, item->directory, index});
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
            bool payload{}, metadata{}, normalized{};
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
                if (!item.directory)
                {
                    if (++save.files > files_per_save || item.size > bytes_per_save - save.size ||
                        item.size > bytes_per_import - total) return "limits";
                    if (!slot->metadata && item.size) ++save.payload_files;
                    save.size += item.size;
                    total += item.size;
                }
                const auto output = relative == top ? fs::path(canonical) :
                    fs::path(canonical) / relative.lexically_relative(top);
                save.entries.push_back({item, output});
            }
            if (saves.empty()) return "empty";
            for (const auto& [name, save] : saves)
            {
                if (!save.payload) return "orphan";
                if (!save.payload_files) return "empty";
            }
            return {};
        }

        struct on_disk
        {
            fs::path payload, metadata;
            bool ambiguous{};
        };

        using disk_slots = std::map<std::string, on_disk>;

        std::optional<disk_slots> find_slots(const paths::location& root)
        {
            if (root.error != paths::path_error::none || (root.present && !root.directory)) return std::nullopt;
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
            if (ec) return std::nullopt;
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

        paths::handle lock_rosters(const fs::path& root)
        {
            const auto parent = paths::ensure_directory(root.parent_path());
            if (!parent.directory || parent.error != paths::path_error::none) return {};
            const auto path = parent.path / (L"." + root.filename().native() + L"-roster.lock");
            paths::handle lock(CreateFileW(paths::extended(path).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            BY_HANDLE_FILE_INFORMATION info{};
            if (!lock || !GetFileInformationByHandle(lock.get(), &info) ||
                (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                info.nNumberOfLinks != 1) return {};
            return lock;
        }

        bool clear_staging(const fs::path& root)
        {
            std::error_code ec;
            for (fs::directory_iterator it(paths::extended(root), ec), end; !ec && it != end; it.increment(ec))
            {
                const auto name = utils::string::path_to_utf8(it->path().filename());
                if (!name.starts_with(staging_prefix) || name.size() != staging_prefix.size() + 16 ||
                    name.find_first_not_of("0123456789abcdef", staging_prefix.size()) != name.npos) continue;
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES) return false;
                if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    fs::remove_all(it->path(), ec);
                    if (ec) return false;
                }
            }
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
        };

        size_t extract_bytes(void* state, mz_uint64, const void* data, size_t size)
        {
            auto& sink = *static_cast<zip_sink*>(state);
            if (size > sink.remaining || !sink.output.write(data, size)) return 0;
            sink.remaining -= size;
            return size;
        }

        bool copy_entry(const fs::path& stage, const fs::path& source, const save_entry& item, archive::zip_reader* zip)
        {
            if (item.input.directory)
                return paths::ensure_directory(stage / item.output).directory;
            const auto output = archive::create_output(stage, item.output);
            if (!output.file) return false;
            if (zip)
            {
                zip_sink sink{output, item.input.size};
                return zip->extract(item.input.zip_index, extract_bytes, &sink) && sink.remaining == 0 &&
                    FlushFileBuffers(output.file.get());
            }
            const auto file = paths::inspect(source / item.input.relative, false, true);
            if (file.error != paths::path_error::none || file.directory || file.links != 1 || file.length != item.input.size)
                return false;
            std::array<char, 64 * 1024> buffer;
            for (std::uint64_t offset = 0; offset < file.length;)
            {
                const auto count = static_cast<std::size_t>((std::min)(file.length - offset, std::uint64_t(buffer.size())));
                if (!paths::read_at(file.pins.back().get(), offset, std::span(buffer).first(count)) ||
                    !output.write(buffer.data(), count)) return false;
                offset += count;
            }
            return FlushFileBuffers(output.file.get()) != FALSE;
        }

        bool move_new(const fs::path& from, const fs::path& to)
        {
            return MoveFileExW(paths::extended(from).c_str(), paths::extended(to).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        }

        std::string publish(const fs::path& stage, const fs::path& root, const std::string& name,
                            const std::string& destination, bool metadata)
        {
            const auto from_meta = stage / (name + std::string(meta_suffix));
            const auto to_meta = root / (destination + std::string(meta_suffix));
            // The engine ignores .sce_sys in its list and skips dot-prefixed staging folders.
            if (metadata && !move_new(from_meta, to_meta)) return "publish";
            if (move_new(stage / name, root / destination)) return {};
            if (metadata && !move_new(to_meta, from_meta)) return "rollback";
            return "publish";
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

    listing list(const fs::path& root)
    {
        listing result;
        const auto directory = paths::inspect(root, true);
        const auto slots = find_slots(directory);
        if (!slots)
        {
            result.error = "target";
            return result;
        }
        for (const auto& [name, slot] : *slots)
        {
            if (slot.ambiguous) continue;
            const auto incomplete = slot.payload.empty();
            const auto primary = paths::inspect(incomplete ? slot.metadata : slot.payload);
            if (!primary.directory || primary.error != paths::path_error::none) continue;
            const auto display = incomplete ? name : utils::string::path_to_utf8(slot.payload.filename());
            row save{display, display, folder_time(primary), paths::folder_size(primary.path, true).value_or(0), incomplete};
            if (!incomplete && !slot.metadata.empty())
            {
                const auto metadata_dir = paths::inspect(slot.metadata);
                if (metadata_dir.directory && metadata_dir.error == paths::path_error::none)
                {
                    save.size += paths::folder_size(metadata_dir.path, true).value_or(0);
                    const auto param = paths::inspect(metadata_dir.path / "param.bin", false, true);
                    std::array<char, 1328> bytes{};
                    if (param.error == paths::path_error::none && param.links == 1 &&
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

    import_result install(const fs::path& root, const fs::path& source, bool is_zip, std::span<const std::string> approved_clashes)
    {
        import_result result;
        const auto input = paths::inspect(source, false, is_zip);
        if (input.error != paths::path_error::none || input.directory == is_zip || (is_zip && input.links != 1))
        {
            result.error = "source";
            return result;
        }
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
        if (target.error != paths::path_error::none || !target.directory || !clear_staging(target.path))
        {
            result.error = "target";
            return result;
        }
        auto slots = find_slots(target);
        if (!slots)
        {
            result.error = "target";
            return result;
        }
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
                { return copy_entry(staged.path, input.path, item, is_zip ? &zip : nullptr); }))
            {
                result.skipped.push_back({name, "copy"});
                continue;
            }
            const auto current = find_slots(target);
            if (!current)
            {
                result.skipped.push_back({name, "changed"});
                continue;
            }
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
                // Quarantine stale metadata inside this staging directory so it cannot be
                // paired with a new payload, even if this install is interrupted too.
                if (!safe || !move_new(slot.metadata, staged.path / (".orphan-" + output)))
                {
                    result.skipped.push_back({name, "publish"});
                    continue;
                }
            }
            if (auto error = publish(staged.path, target.path, name, output, save.metadata); !error.empty())
            {
                result.skipped.push_back({name, std::move(error)});
                continue;
            }
            slots->try_emplace(output);
            ++result.installed;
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
        const auto selected = select(directory, name, true);
        if (!selected) return "missing";
        const std::array folders{selected->payload, selected->metadata};
        for (const auto& folder : folders)
        {
            if (folder.empty()) continue;
            std::vector<entry> entries;
            if (auto error = collect_folder(folder, {}, entries); !error.empty()) return error;
        }

        const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(initialized)) return "recycle";
        const auto uninitialize = utils::finally([] { CoUninitialize(); });
        CComPtr<IFileOperation> operation;
        if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&operation))) ||
            FAILED(operation->SetOperationFlags(FOF_NO_UI | FOF_ALLOWUNDO | FOF_NO_CONNECTED_ELEMENTS |
                FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD | FOFX_EARLYFAILURE))) return "recycle";
        const auto progress = Microsoft::WRL::Make<recycle_progress>();
        if (!progress) return "recycle";
        unsigned count = 0;
        for (const auto& folder : folders)
        {
            if (folder.empty()) continue;
            CComPtr<IShellItem> item;
            if (FAILED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
                FAILED(operation->DeleteItem(item, progress.Get()))) return "recycle";
            ++count;
        }
        BOOL aborted = FALSE;
        const auto performed = operation->PerformOperations();
        if (SUCCEEDED(performed) && SUCCEEDED(operation->GetAnyOperationsAborted(&aborted)) &&
            !aborted && progress->recycled == count) return {};
        return progress->recycled ? "partialRecycle" : "recycle";
    }
}
