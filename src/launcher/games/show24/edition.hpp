#pragma once

#include "show24.hpp"
#include "originals.hpp"
#include "mods/game_mods.hpp"

namespace show24::edition
{
    std::optional<fs::path> install_folder();
    show23::game_presence inspect_game(const fs::path& install);
    show23::setup_report setup(const show23::setup_request&, const show23::setup_options&, const show23::setup_progress&);
    // Show 24's references, plus the file counts that let a modded folder through.
    std::optional<references> base_references();
    std::vector<show23::finding> verify(const show23::game_record& record, const std::function<bool()>& cancel);
    show23::play_result play(const show23::play_request&, const show23::play_options&);
    show23::launch_plan build_launch_plan(const show23::play_request&, const show23::launch_paths&);
    fs::path manifest_path(const show23::play_request&);
    game_mods::edition_files mod_files(const fs::path& install, const parts::installed_runtime& runtime);
    enum class pack_status { not_built, recorded, build_refused, verification_failed };
    pack_status diagnostics(const fs::path& install);

    struct pack
    {
        std::string revision, manifest, fingerprint;
        std::vector<show23::input_paths::location> pins;
        std::vector<std::string> files;
    };

    std::optional<pack> verify_pack(const fs::path& out, const fs::path& base, const std::function<bool()>& cancel = {},
                                    bool require_plain_base = false,
                                    std::span<const originals::outcome::pinned_file> originals = {});
}
