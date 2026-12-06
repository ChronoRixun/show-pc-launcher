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
}
