#pragma once

#include "show23/play_session.hpp"
#include "show23/setup_run.hpp"

namespace show20
{
    std::optional<std::filesystem::path> install_folder();
    bool remember_install(const std::filesystem::path& install);
    show23::game_presence inspect(const std::filesystem::path& install);
    show23::setup_report setup(const show23::setup_request& request, const show23::setup_options& options,
                               const show23::setup_progress& progress);
    std::vector<show23::finding> verify(const show23::game_record& record, const std::function<bool()>& cancel);
    show23::play_result play(const show23::play_request& request, const show23::play_options& options);
    show23::launch_plan build_launch_plan(const show23::play_request& request, const show23::launch_paths& paths);
    std::vector<std::wstring> build_server_arguments(const show23::play_request& request,
        const std::filesystem::path& server_data, std::uint16_t port, bool prepare);

    // The folder for play_request::art_overlay: the recorded 1.08 update, when the installed set declares
    // art-overlay-108-v1 (`capable`), the record has an update that still holds PS4/LIVECONTENT, and the game
    // runs 1.00. Otherwise empty, with `skipped` saying why when there is an update to mention.
    std::filesystem::path art_overlay_folder(bool capable, const show23::game_record& record, std::string& skipped);
}
