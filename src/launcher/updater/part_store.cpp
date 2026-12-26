#include "std_include.hpp"
#include <brand.hpp>
#include "part_store.hpp"
#include "release_channel.hpp"
#include "show23/setup.hpp"
#include "show23/input_paths.hpp"

#include <format>
#include <utils/wine_mount.hpp>

namespace parts
{
    namespace fs = std::filesystem;
    namespace
    {

        // Files and folders in the install layout must remain on the selected local drive.
        std::string read_small(const fs::path& path, const std::uintmax_t limit)
        {
            const auto file = show23::input_paths::inspect(path, false, true);
            if (!file.present || file.directory || !file.length || file.length > limit ||
                file.error != show23::input_paths::path_error::none) return {};
            std::string text(static_cast<std::size_t>(file.length), '\0');
            if (!show23::input_paths::read_at(file.pins.back().get(), 0, text)) return {};
            return text;
        }

        bool matches(const fs::path& file, const parts::file& expected, const std::function<bool()>& cancel)
        {
            const auto input = show23::input_paths::inspect(file, false, true);
            return input.present && !input.directory && input.error == show23::input_paths::path_error::none &&
                input.length == expected.size && show23::input_paths::sha256(input, cancel) == expected.sha256;
        }

        std::optional<std::string> server_state_version(const fs::path& install)
        {
            using namespace show23::input_paths;
            const auto path = install / "manifests" / brand::server_state_version_file;
            const auto entry = inspect(path, true);
            if (entry.error != path_error::none || entry.directory || entry.links > 1) return std::nullopt;
            if (!entry.present) return std::string{};
            auto version = read_small(path, 128);
            while (!version.empty() && (version.back() == '\r' || version.back() == '\n')) version.pop_back();
            if (!is_version(version)) return std::nullopt;
            return version;
        }
    }

    std::string server_state_error(const fs::path& install, std::string_view server_version)
    {
        const auto saved = server_state_version(install);
        if (!saved || !is_version(server_version)) return "The local server state version could not be verified.";
        if (!saved->empty() && release_channel::compare(server_version, *saved) < 0)
            return "This install is reserved for a newer local server. Select a compatible runtime.";
        return {};
    }

    bool remember_server_state_version(const fs::path& install, std::string_view server_version)
    {
        using namespace show23::input_paths;
        const auto saved = server_state_version(install);
        if (!saved || !is_version(server_version)) return false;
        if (!saved->empty() && release_channel::compare(server_version, *saved) < 0) return false;
        if (*saved == server_version) return true;
        return atomically_write(inspect(install / "manifests"), brand::server_state_version_file, std::string(server_version) + '\n');
    }

    bool ordinary_path(const fs::path& path, const bool allow_missing)
    {
        if (!show23::is_local_path(path)) return false;
        auto current = path.root_path();
        for (const auto& segment : path.relative_path())
        {
            current /= segment;
            const auto attributes = GetFileAttributesW(current.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                const auto error = GetLastError();
                return allow_missing && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND);
            }
            if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) && !utils::nt::is_wine_mount(current.c_str())) return false;
        }
        return true;
    }

    installed_runtime read_runtime(const fs::path& install)
    {
        installed_runtime result;
        const auto manifests = install / "manifests";
        const auto selection = manifests / brand::runtime_selection_file;
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(selection, ec)) && (!ec || ec == std::errc::no_such_file_or_directory))
            return result;
        auto release = read_small(selection, 128);
        while (!release.empty() && (release.back() == '\r' || release.back() == '\n')) release.pop_back();
        if (!is_version(release))
        {
            result.error = "The active runtime record is invalid.";
            return result;
        }

        return read_runtime(install, release);
    }

    bool runtime_selection_missing(const fs::path& install)
    {
        const auto marker = show23::input_paths::inspect(install / "manifests" / brand::runtime_selection_file, true);
        return marker.error == show23::input_paths::path_error::none && !marker.present;
    }

    installed_runtime read_runtime(const fs::path& install, const std::string& release)
    {
        installed_runtime result;
        if (!is_version(release)) return result;
        result.root = install / "runtime" / release;
        const auto manifests = install / "manifests";
        std::string parse_error;
        for (const auto part : all)
        {
            if (part == id::launcher) continue;
            const auto json = read_small(manifests / release / (std::string(name(part)) + ".json"), 256 * 1024);
            auto item = parse(json, parse_error);
            if (!item || item->part != part)
                result.error = "The active runtime has a missing or invalid part manifest.";
            else
                result.manifests[index(part)] = std::move(item);
        }
        return result;
    }

    bool supports_mod_overlay(const installed_runtime& runtime)
    {
        const auto& emulator = runtime.manifests[index(id::emulator)];
        return runtime.error.empty() && emulator && emulator->mod_overlay;
    }

    bool supports_ratings_import(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->ratings_import;
    }

    bool supports_pvp_online(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->pvp_online;
    }

    bool supports_pvp_dd_modes(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->pvp_dd_modes;
    }

    bool supports_mod_folder_files(const installed_runtime& runtime)
    {
        const auto& emulator = runtime.manifests[index(id::emulator)];
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && emulator && emulator->mod_folder_files && emulator->mod_overlay &&
            server && server->mod_folder_files;
    }

    bool supports_start_over(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->start_over;
    }

    bool supports_face_import(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->face_import;
    }

    bool supports_art_overlay_108(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->art_overlay_108;
    }

    bool offline_only(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->offline_only;
    }

    bool supports_card_import(const installed_runtime& runtime)
    {
        const auto& server = runtime.manifests[index(id::server)];
        return runtime.error.empty() && server && server->card_import;
    }

    const games::game_descriptor* server_shape(const installed_runtime& runtime, const games::game_descriptor& game)
    {
        if (!game.service_shape) return &game;
        const auto cards = supports_card_import(runtime);
        if (cards == offline_only(runtime)) return nullptr;
        return cards ? game.service_shape : &game;
    }

    std::optional<server_layout> runtime_layout(const installed_runtime& runtime, const server_layout& required)
    {
        if (!required.game) return required;
        const auto* shape = server_shape(runtime, *required.game);
        if (!shape) return std::nullopt;
        return server_layout(shape->server_files, shape->server_script);
    }

    fs::path component_folder(const installed_runtime& runtime, const id part)
    {
        if (part == id::profile) return runtime.root / "tools" / "profile";
        return runtime.root / name(part);
    }

    bool has_bundled_part(const installed_runtime& bundle, const id part)
    {
        if (part == id::launcher || bundle.root.empty() || !bundle.error.empty()) return false;
        const auto& manifest = bundle.manifests[index(part)];
        if (!manifest || manifest->files.empty()) return false;
        const auto folder = component_folder(bundle, part);
        return std::ranges::all_of(manifest->files, [&](const auto& file)
        {
            const auto input = show23::input_paths::inspect(folder / file.path);
            return input.present && !input.directory && input.error == show23::input_paths::path_error::none;
        });
    }

    bool card_server_supported(const installed_runtime& runtime, const server_files required)
    {
        const auto& server = runtime.manifests[index(id::server)];
        if (!runtime.error.empty() || !server) return false;
        if (required.minimum_card_server.empty()) return true;
        if (release_channel::compare(server->version, required.minimum_card_server) < 0 ||
            !std::ranges::any_of(server->files, [](const auto& file) { return file.path == "card_import.py"; }))
            return false;
        const auto script = show23::input_paths::inspect(component_folder(runtime, id::server) / "card_import.py", false, true);
        return script.error == show23::input_paths::path_error::none && script.present && !script.directory;
    }

    bool card_server_supported(const installed_runtime& runtime, const games::game_descriptor& game)
    {
        const auto* shape = server_shape(runtime, game);
        return shape && (!game.service_shape || shape == game.service_shape) &&
            card_server_supported(runtime, shape->server_files);
    }

    bool verify_card_import_runtime(const installed_runtime& runtime, const std::string_view launcher_version,
                                    std::string& message, const games::game_descriptor& game, const std::function<bool()>& cancel)
    {
        if (!verify_runtime(runtime, launcher_version, message, cancel)) return false;
        const auto* shape = server_shape(runtime, game);
        if (!shape || !card_server_supported(runtime, game))
        {
            message = "The installed server does not support the card importer.";
            return false;
        }
        const auto& server = *runtime.manifests[index(id::server)];
        message = server_state_error(runtime.root.parent_path().parent_path(), server.version);
        if (!message.empty()) return false;
        const auto& files = server.files;
        for (const auto* required : {shape->server_python, shape->server_script, "card_import.py"})
        {
            if (std::ranges::any_of(files, [&](const auto& file) { return file.path == required; })) continue;
            message = "The server manifest does not cover the card importer.";
            return false;
        }
        return true;
    }

    bool verify_runtime(const installed_runtime& runtime, const std::string_view launcher_version, std::string& message,
                        const std::function<bool()>& cancel)
    {
        if (!runtime.error.empty()) { message = runtime.error; return false; }
        if (runtime.root.empty()) { message = "No active runtime to verify."; return false; }
        message = compatibility_error(runtime.manifests, launcher_version);
        if (!message.empty()) return false;

        std::size_t checked = 0;
        std::size_t failed = 0;
        std::string first;
        for (const auto part : all)
        {
            if (part == id::launcher) continue;
            const auto& item = runtime.manifests[index(part)];
            if (!item) { message = "A runtime manifest is missing."; return false; }
            const auto folder = component_folder(runtime, part);
            for (const auto& file : item->files)
            {
                if (cancel && cancel()) return false;
                ++checked;
                if (matches(folder / file.path, file, cancel)) continue;
                if (first.empty()) first = std::format("{} / {}", display_name(part), file.path);
                ++failed;
            }
        }
        message = failed ? std::format("{} of {} runtime files failed verification (first: {}).", failed, checked, first) :
            std::format("Verified {} runtime files.", checked);
        return !failed;
    }

    std::string play_layout_error(const installed_runtime& runtime, std::string_view script)
    {
        if (!runtime.error.empty()) return runtime.error;
        if (runtime.root.empty()) return "No active runtime to verify.";
        const auto listed = [&](id part, std::string_view path)
        {
            const auto& manifest = runtime.manifests[index(part)];
            return manifest && std::ranges::any_of(manifest->files, [&](const auto& file)
            {
                return file.path == path && file.size != 0;
            });
        };
        const auto& profile = runtime.manifests[index(id::profile)];
        if (profile && profile->international_classic && !listed(id::profile, edition_builder))
            return "The International Classic profile is missing its pack builder.";
        for (const auto* path : {brand::engine_executable, "MANIFEST.tsv", "bbport.ini", "input.ini", brand::engine_preparer,
                                "prep/prepare.py", "prep/link_modules.py", "prep/link_libc.py", "prep/content_profile.py"})
            if (!listed(id::emulator, path)) return std::format("The game engine manifest does not cover {}.", path);
        for (const std::string_view path : {std::string_view(brand::server_python), script})
            if (!listed(id::server, path)) return std::format("The server manifest does not cover {}.", path);
        return {};
    }

    bool verify_play_runtime(const installed_runtime& runtime, const std::string_view launcher_version, std::string& message,
                             std::string_view script, const std::function<bool()>& cancel)
    {
        message = play_layout_error(runtime, script);
        if (message.empty())
            message = server_state_error(runtime.root.parent_path().parent_path(), runtime.manifests[index(id::server)]->version);
        return message.empty() && verify_runtime(runtime, launcher_version, message, cancel);
    }

    bool verify_play_runtime(const installed_runtime& runtime, const std::string_view launcher_version, std::string& message,
                             const server_layout& required, const std::function<bool()>& cancel)
    {
        if (const auto layout = runtime_layout(runtime, required))
            return verify_play_runtime(runtime, launcher_version, message, layout->script, cancel);
        if (!runtime.error.empty()) message = runtime.error;
        else if (runtime.root.empty()) message = "No active runtime to verify.";
        else message = "The server manifest must declare either offline-only play or card import.";
        return false;
    }
}
