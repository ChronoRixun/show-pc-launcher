#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace versioned_start
{
    struct paths
    {
        std::filesystem::path release, versions, bootstrap;
        std::string folder;
        explicit operator bool() const { return !bootstrap.empty(); }
    };

    paths locate(const std::filesystem::path& executable);
    void initialize(const std::filesystem::path& executable);
    const paths& layout();
    // One startup check, using the entry executable's folder, not the version slot.
    std::string_view hosting_program(const paths& layout, const std::filesystem::path& data, bool portable, bool recomp);
    void check_host(const std::filesystem::path& data, bool portable, bool recomp);
    std::string_view host_for(const paths& layout, std::string_view program, const std::filesystem::path& install);
    std::string_view host_for(const std::filesystem::path& install);
    bool accept_parent();
    bool hand_over(bool online = false);
    bool confirm();
    enum class gate { waiting, open, deferred };
    gate status();
    bool unlocked();
    // The read-only commands the page may send while a trial start is not yet confirmed.
    bool trial_allows(std::string_view command);
    bool command_allowed(std::string_view command);
    std::string take_notices();
    bool request_restart();
    bool restarting();
    void set_taskbar_target(void* window);
}
