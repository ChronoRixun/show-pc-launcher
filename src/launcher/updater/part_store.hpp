#pragma once

#include "part_manifest.hpp"
#include "games/game.hpp"

#include <filesystem>
#include <functional>

namespace parts
{
    struct installed_runtime
    {
        std::filesystem::path root;
        install_set manifests;
        std::string error;
    };

    // Windows Play and manual entry points hold a shared lease for the game lifetime.
    // Staging and Repair acquire an exclusive lease before publishing any files.
    class runtime_lease
    {
    public:
        // Name a player action to allow a short wait on sharing violations and log the outcome. A named
        // shared lease waits only for an exclusive holder; other shared holders never block it. The wait
        // ends without the lease as soon as stop returns true.
        runtime_lease(const std::filesystem::path& install, bool exclusive, std::string_view operation = {},
                      const std::function<bool()>& stop = {});
        ~runtime_lease();
        runtime_lease(const runtime_lease&) = delete;
        runtime_lease& operator=(const runtime_lease&) = delete;
        explicit operator bool() const noexcept { return handle_ != nullptr; }
        bool busy() const noexcept { return busy_; }

    private:
        void* handle_{};
        bool busy_{};
    };

    struct runtime_check
    {
        bool ready{};
        bool fresh{}; // Setup or Play can stage, or finish an interrupted fresh stage.
        bool repairable{};
        std::string message;
        std::string update_version;
        std::string rollback_version;
        bool rollback_blocked{};
        // The active runtime failed its check and the runtime it replaced can be restored: what undoes an
        // update whose new runtime does not pass (change_runtime's rollback accepts it).
        std::string undo_version;
    };

    enum class runtime_change { update, rollback };

    // Uses only the current runtime and its manifests. Invalid metadata fails closed.
    installed_runtime installed();
    std::filesystem::path component_folder(const installed_runtime& runtime, id part);
    bool ordinary_path(const std::filesystem::path& path, bool allow_missing = false);
    installed_runtime read_runtime(const std::filesystem::path& install);
    installed_runtime read_runtime(const std::filesystem::path& install, const std::string& release);
    bool runtime_selection_missing(const std::filesystem::path& install);
    bool supports_mod_overlay(const installed_runtime& runtime);
    bool supports_ratings_import(const installed_runtime& runtime);
    // The active Show 23 or Show 24 set declares pvp-online-v1 (its server manifest carries pvp_online_v1).
    bool supports_pvp_online(const installed_runtime& runtime);
    bool supports_pvp_dd_modes(const installed_runtime& runtime);
    // The active Show 24 set declares mod-folder-files-v1: its engine and server manifests both carry
    // mod_folder_files_v1, so a mods manifest may map a pack folder in one entry.
    bool supports_mod_folder_files(const installed_runtime& runtime);
    // The active Show 24 set declares face-import-v1 (olserver.py import-faces).
    bool supports_face_import(const installed_runtime& runtime);
    bool supports_start_over(const installed_runtime& runtime);
    // The active Show 20 set declares art-overlay-108-v1 (engine BB_SHOW20_OVERLAY_DIR, server --art-108).
    bool supports_art_overlay_108(const installed_runtime& runtime);
    inline constexpr auto edition_builder = "edition/build_overlay.py";
    bool offline_only(const installed_runtime& runtime);
    // The active Show 21 or 22 set declares card-import-v1.
    bool supports_card_import(const installed_runtime& runtime);
    bool runtime_has_process(const installed_runtime& runtime);
    bool runtime_in_use(const std::filesystem::path& install);
    // The game's server files (games::game_descriptor::server_files) that a bundle's server part must
    // list, besides its Python and script, before it is installed, activated or used for a repair.
    // A path ending in '/' asks for at least one listed file in that folder.
    using server_files = games::server_requirements;
    struct server_layout
    {
        server_files files;
        std::string_view script;
        // Set for a game with two server shapes: each runtime is then held to the shape of its own server part.
        const games::game_descriptor* game{};

        server_layout(server_files required, std::string_view entry = "olserver.py") : files(required), script(entry) {}
        server_layout(const games::game_descriptor& descriptor) : files(descriptor.server_files),
            script(descriptor.server_script), game(descriptor.service_shape ? &descriptor : nullptr) {}
    };
    // The game as this runtime's server part makes it: `game` itself, or its service_shape. Null when the
    // game has two shapes and the server part declares neither of them, or both.
    const games::game_descriptor* server_shape(const installed_runtime& runtime, const games::game_descriptor& game);
    // The files and script this runtime's server part must have; empty when server_shape is null.
    std::optional<server_layout> runtime_layout(const installed_runtime& runtime, const server_layout& required);
    bool lists_server_files(const installed_runtime& runtime, server_files required);
    runtime_check inspect_bundled_runtime(const std::filesystem::path& bundle, const std::filesystem::path& install,
                                          std::string_view launcher_version, server_layout required);
    bool stage_bundled_runtime(const std::filesystem::path& bundle, const std::filesystem::path& install,
                               std::string_view launcher_version, server_layout required);
    // Empty on success. A version supplied by the caller binds the confirmation to its offer.
    std::string change_runtime(const std::filesystem::path& bundle, const std::filesystem::path& install,
                               std::string_view launcher_version, server_layout required, runtime_change action,
                               std::string_view expected = {}, std::string_view kit_base = {});
    std::string retained_runtime(const std::filesystem::path& install);
    std::string kit_base_error(const std::filesystem::path& install, std::string_view base,
                               std::string_view launcher_version, server_layout required);
    // Empty on success, "in-use" if leased, an active-slot image is running, or a replacement is blocked by a lock.
    std::string repair_bundled_runtime(const std::filesystem::path& bundle, const std::filesystem::path& install,
                                       std::string_view launcher_version, server_layout required);
    bool has_bundled_part(const installed_runtime& bundle, id part);
    bool card_server_supported(const installed_runtime& runtime, server_files required);
    // As above for a game; one with two server shapes imports cards only with its service_shape installed.
    bool card_server_supported(const installed_runtime& runtime, const games::game_descriptor& game);
    bool verify_card_import_runtime(const installed_runtime& runtime, std::string_view launcher_version,
                                    std::string& message, const games::game_descriptor& game = games::show23,
                                    const std::function<bool()>& cancel = {});
    bool verify_runtime(const installed_runtime& runtime, std::string_view launcher_version, std::string& message,
                        const std::function<bool()>& cancel = {});
    std::string play_layout_error(const installed_runtime& runtime, std::string_view script = "olserver.py");
    bool verify_play_runtime(const installed_runtime& runtime, std::string_view launcher_version, std::string& message,
                             std::string_view script = "olserver.py", const std::function<bool()>& cancel = {});
    bool verify_play_runtime(const installed_runtime& runtime, std::string_view launcher_version, std::string& message,
                             const server_layout& required, const std::function<bool()>& cancel = {});
    std::string server_state_error(const std::filesystem::path& install, std::string_view server_version);
    // Caller holds the exclusive lease, or a shared lease and the Play activity lock.
    bool remember_server_state_version(const std::filesystem::path& install, std::string_view server_version);

    bool ready(const installed_runtime& runtime);
    bool runtime_ready(const installed_runtime& runtime);
    std::string verify_files(const installed_runtime& runtime, const server_layout& required, const std::function<bool()>& cancel = {});
}
