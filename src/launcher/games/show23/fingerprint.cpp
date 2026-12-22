#include "std_include.hpp"
#include "fingerprint.hpp"
#include "games/game.hpp"
#include "mods/game_mods.hpp"
#include "mods/pack_order.hpp"
#include "show23/card_import.hpp"
#include "show23/child_process.hpp"
#include "show23/game_record.hpp"
#include "show23/input_paths.hpp"
#include "show23/profile_settings.hpp"
#include "updater/part_store.hpp"

#include <utils/cryptography.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>

#include <rapidjson/writer.h>

#include <array>
#include <map>
#include <mutex>

namespace show23::fingerprint
{
    namespace
    {
        using namespace input_paths;

        constexpr std::uint64_t manifest_limit = 256 * 1024;
        constexpr std::uint64_t card_list_limit = 256ull * 1024 * 1024;
        constexpr auto card_list = "items-mlb_card.json";
        constexpr auto capability_switch = "--show23-capabilities";

        std::string utf8(const fs::path& path)
        {
            return utils::string::path_to_utf8(path);
        }

        // Install-relative, Windows separators: what a player finds in the folder.
        std::string shown(const fs::path& install, const fs::path& path)
        {
            auto relative = path.lexically_relative(install);
            if (relative.empty() || *relative.begin() == "..") relative = path.filename();
            return utf8(relative.make_preferred());
        }

        std::optional<std::string> small_file(const fs::path& path, const std::uint64_t limit)
        {
            const auto file = inspect(path, false, true);
            if (!file.present || file.directory || file.error != path_error::none || !file.length || file.length > limit)
                return std::nullopt;
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!read_at(file.pins.back().get(), 0, bytes)) return std::nullopt;
            return bytes;
        }

        std::string hex(const std::string& bytes)
        {
            utils::cryptography::sha256::stream hash;
            hash.update(bytes.data(), bytes.size());
            return hash.finish_hex();
        }

        void add(result& out, std::string key, std::string value, std::string source)
        {
            out.parts.push_back({std::move(key), std::move(value), std::move(source)});
        }

        result failed(result out, const char* problem)
        {
            out.problem = problem;
            out.text.clear();
            out.digest.clear();
            return out;
        }

        unsigned parse_capability(std::string_view output)
        {
            while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) output.remove_suffix(1);
            constexpr std::string_view prefix = "versus ";
            if (!output.starts_with(prefix)) return 0;
            output.remove_prefix(prefix.size());
            if (output.empty() || output.size() > 4 || output.find_first_not_of("0123456789") != output.npos) return 0;
            unsigned value{};
            for (const auto digit : output) value = value * 10 + static_cast<unsigned>(digit - '0');
            return value;
        }

        unsigned run_capability(const fs::path& engine)
        {
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            HANDLE read{}, write{};
            if (!CreatePipe(&read, &write, &inherit, 0)) return 0;
            handle reader(read), writer(write);
            if (!SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0)) return 0;
            const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            const std::array arguments{utils::string::convert(std::string(capability_switch))};
            // The engine makes a user folder in its working directory before it reads its arguments. Run it
            // in the launcher's own data folder, so asking never writes into an install's runtime.
            std::error_code error;
            const auto folder = utils::properties::get_appdata_path() / "data" / "engine-probe";
            fs::create_directories(folder, error);
            if (error) return 0;
            child_process child;
            if (!input || !child.start(engine, folder, arguments, input.get(), writer.get(), true)) return 0;
            writer = {};

            std::string output;
            const auto drain = [&]
            {
                std::array<char, 256> bytes{};
                for (;;)
                {
                    DWORD pending{}, count{};
                    if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &pending, nullptr) || !pending ||
                        !ReadFile(reader.get(), bytes.data(), (std::min)(pending, DWORD(bytes.size())), &count, nullptr) || !count)
                        return;
                    if (output.size() < 4096) output.append(bytes.data(), count);
                }
            };
            const auto deadline = GetTickCount64() + 10'000;
            while (child.running() && GetTickCount64() < deadline)
            {
                drain();
                Sleep(15);
            }
            const auto code = child.exit_code();
            child.stop();
            drain();
            return code && *code == 0 ? parse_capability(output) : 0;
        }

        // The engine executable as its manifest lists it, or nothing.
        std::optional<std::string> verified_engine(const parts::installed_runtime& runtime, const fs::path& engine)
        {
            const auto& manifest = runtime.manifests[parts::index(parts::id::emulator)];
            if (!manifest) return std::nullopt;
            const auto listed = std::ranges::find_if(manifest->files, [](const parts::file& file)
            {
                return file.path == games::show23.engine_executable;
            });
            if (listed == manifest->files.end()) return std::nullopt;
            const auto file = inspect(engine, false, true);
            if (file.length != listed->size) return std::nullopt;
            const auto digest = sha256(file);
            if (!digest || *digest != listed->sha256) return std::nullopt;
            return digest;
        }
    }

    std::string canonical_text(const std::span<const part> parts)
    {
        std::string text;
        for (const auto& item : parts)
        {
            text += item.key;
            text += ' ';
            text += item.value;
            text += '\n';
        }
        return text;
    }

    std::string pack_digest(const fs::path& folder, std::uint64_t* files)
    {
        const auto root = inspect(folder);
        if (root.error != path_error::none || !root.directory) return {};
        const fs::path absolute = extended(root.path);
        std::vector<std::pair<std::string, std::string>> lines;
        std::error_code error;
        fs::recursive_directory_iterator entry(absolute, error), end;
        for (; !error && entry != end; entry.increment(error))
        {
            const auto attributes = GetFileAttributesW(entry->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const auto relative = entry->path().lexically_relative(absolute);
            const auto file = inspect(root.path / relative, false, true);
            const auto digest = sha256(file);
            if (!digest) return {};
            auto name = utf8(relative);
            std::ranges::replace(name, '\\', '/');
            lines.emplace_back(name, name + '\t' + std::to_string(file.length) + '\t' + *digest + '\n');
        }
        if (error) return {};
        std::ranges::sort(lines);
        std::string text;
        for (const auto& [name, line] : lines) text += line;
        if (files) *files = lines.size();
        return hex(text);
    }

    unsigned query_capability(const fs::path& engine, const std::string& sha256)
    {
        static std::mutex mutex;
        static std::map<std::string, unsigned> known;
        {
            std::lock_guard lock(mutex);
            if (const auto found = known.find(sha256); found != known.end()) return found->second;
        }
        const auto value = run_capability(engine);
        std::lock_guard lock(mutex);
        known.insert_or_assign(sha256, value);
        return value;
    }

    result compute(const fs::path& install, const capability_probe& probe, const game_mods::overlay* play_overlay)
    {
        result out;
        const auto& game = games::show23;
        const auto presence = inspect_game(install);
        if (presence.state != record_state::ready || !presence.record) return failed(std::move(out), "setup");

        add(out, "fingerprint", std::to_string(format), "launcher");
        add(out, "title", game.title_id, "descriptor");
        add(out, "version", game.playable_version, "descriptor");
        const auto record = shown(install, game_directory(install) / game.record_file);
        const auto& base = presence.record->base;
        add(out, "executable", base.executable_sha256 + ' ' + std::to_string(base.executable_size),
            record + ", base " + game.source_executable);

        const auto runtime = parts::read_runtime(install);
        if (!runtime.error.empty() || runtime.root.empty()) return failed(std::move(out), "runtime");
        const auto release = runtime.root.filename();
        constexpr std::array<std::pair<parts::id, const char*>, 3> manifests{{
            {parts::id::emulator, "engine"}, {parts::id::server, "server"}, {parts::id::profile, "profile"}}};
        for (const auto& [id, key] : manifests)
        {
            const auto& manifest = runtime.manifests[parts::index(id)];
            const auto path = install / "manifests" / release / (std::string(parts::name(id)) + ".json");
            const auto bytes = small_file(path, manifest_limit);
            if (!manifest || !bytes) return failed(std::move(out), "runtime");
            add(out, key, manifest->version + ' ' + hex(*bytes), shown(install, path));
        }

        const auto mods = game_mods::mods_folder(install);
        std::vector<std::string> selected;
        if (parts::supports_mod_overlay(runtime))
        {
            if (play_overlay) selected = play_overlay->packs;
            else
            {
                std::string error;
                const auto overlay = game_mods::build_overlay(install, base.path, error, nullptr, "show23", nullptr, {}, false);
                if (!overlay) return failed(std::move(out), "packs");
                selected = overlay->packs;
            }
        }
        else
        {
            // Keep the fingerprint used by earlier launchers for older engines.
            const auto folder = inspect(mods, true);
            if (folder.error != path_error::none || (folder.present && !folder.directory)) return failed(std::move(out), "packs");
            if (folder.present)
                for (auto& entry : pack_order::current(mods))
                    if (entry.enabled) selected.push_back(std::move(entry.name));
        }
        add(out, "packs", std::to_string(selected.size()), shown(install, mods / "load-order.txt"));
        for (std::size_t index = 0; index != selected.size(); ++index)
        {
            const auto pack = mods / utils::string::utf8_to_path(selected[index]);
            std::uint64_t files{};
            const auto digest = pack_digest(pack, &files);
            if (digest.empty()) return failed(std::move(out), "packs");
            add(out, "pack-" + std::to_string(index + 1), digest,
                shown(install, pack) + ", " + std::to_string(files) + (files == 1 ? " file" : " files"));
        }

        if (const auto cards = read_card_status(install))
        {
            const auto path = cards->folder / card_list;
            const auto file = inspect(path, false, true);
            const auto digest = file.length <= card_list_limit ? sha256(file) : std::nullopt;
            if (!digest) return failed(std::move(out), "cards");
            add(out, "cards", *digest + ' ' + std::to_string(cards->cards),
                shown(install, path) + ", imported " + cards->date);
        }
        else add(out, "cards", "none", shown(install, install / game.import_cache));

        add(out, "unlock-all-cards", read_unlock_all_cards(install) ? "true" : "false",
            R"(data\profiles\default\server\unlock-all-cards.json)");

        const auto engine = parts::component_folder(runtime, parts::id::emulator) / game.engine_executable;
        const auto engine_hash = verified_engine(runtime, engine);
        if (!engine_hash) return failed(std::move(out), "runtime");
        out.versus = probe ? probe(engine, *engine_hash) : 0;
        add(out, "versus", std::to_string(out.versus),
            shown(install, engine) + ' ' + capability_switch);

        out.text = canonical_text(out.parts);
        out.digest = hex(out.text);
        return out;
    }

    unsigned engine_capability(const fs::path& install, const capability_probe& probe)
    {
        const auto runtime = parts::read_runtime(install);
        if (!runtime.error.empty() || runtime.root.empty()) return 0;
        const auto engine = parts::component_folder(runtime, parts::id::emulator) / games::show23.engine_executable;
        const auto engine_hash = verified_engine(runtime, engine);
        return engine_hash && probe ? probe(engine, *engine_hash) : 0;
    }

    result compute_leased(const fs::path& install, const capability_probe& probe)
    {
        // A lease opens manifests\runtime.lock; only an install that is set up gets one.
        if (inspect_game(install).state != record_state::ready) return failed({}, "setup");
        const parts::runtime_lease lease(install, false);
        if (!lease) return failed({}, "runtimeInUse");
        return compute(install, probe);
    }

    void write_json(const result& value, rapidjson::Value& out, rapidjson::Document::AllocatorType& allocator)
    {
        const auto text = [&](const std::string& string)
        {
            return rapidjson::Value(string.data(), static_cast<rapidjson::SizeType>(string.size()), allocator);
        };
        out.SetObject();
        out.AddMember("ready", value.problem.empty(), allocator);
        out.AddMember("problem", text(value.problem), allocator);
        out.AddMember("digest", text(value.digest), allocator);
        out.AddMember("text", text(value.text), allocator);
        out.AddMember("versus", value.versus, allocator);
        rapidjson::Value rows(rapidjson::kArrayType);
        for (const auto& item : value.parts)
        {
            rapidjson::Value row(rapidjson::kObjectType);
            row.AddMember("key", text(item.key), allocator);
            row.AddMember("value", text(item.value), allocator);
            row.AddMember("source", text(item.source), allocator);
            rows.PushBack(row, allocator);
        }
        out.AddMember("parts", rows, allocator);
    }

    std::string to_json(const result& value)
    {
        rapidjson::Document document;
        write_json(value, document, document.GetAllocator());
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        document.Accept(writer);
        return std::string(buffer.GetString(), buffer.GetSize()) + '\n';
    }
}
