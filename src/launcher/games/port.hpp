#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace games
{
    struct port_info
    {
        const char* author = nullptr;
        const char* base = nullptr;
        const char* base_author = nullptr;
        const char* base_repo = nullptr;
        const char* console = nullptr; // the console the PC version comes from, shown as it is: "PS4"
    };

    inline constexpr port_info ps4_port{"ChronoRixun", "mlb_pc", "victorgbd", "victorgbd/mlb_pc", "PS4"};

    inline std::string github_project(std::string_view address)
    {
        constexpr std::string_view prefix = "https://github.com/";
        if (!address.starts_with(prefix) || address.size() == prefix.size() ||
            std::ranges::any_of(address, [](unsigned char c) { return c <= ' ' || c == 127; }))
            return {};
        return std::string(address);
    }

    inline std::string project_url(const port_info& port, const char* repo, bool base)
    {
        if (!port.author || !*port.author) return {};
        if (base)
        {
            if (!port.base || !*port.base || !port.base_author || !*port.base_author) return {};
            repo = port.base_repo;
        }
        if (!repo || !*repo) return {};
        return github_project(std::string("https://github.com/") + repo);
    }
}
