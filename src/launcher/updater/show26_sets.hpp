#pragma once

#include "show26_packages.hpp"

#include <span>
#include <vector>

namespace show26_sets
{
    namespace fs = std::filesystem;

    enum class role { runtime, server, tools, python, content };
    struct part
    {
        role kind;
        std::string version, name, sha256;
        std::uint64_t size{};
    };
    struct manifest
    {
        std::string version;
        release_channel::channel channel{};
        std::vector<part> parts;
        std::string min_launcher, filename;
    };
    struct offer
    {
        manifest set;
        std::string json;
        std::vector<std::string> urls;
        std::string tag;
    };

    inline constexpr auto index = "set.json";
    inline constexpr auto index_v3 = "set-v3.json";
    inline constexpr auto minimum_launcher = "1.4.0";
    std::optional<manifest> parse(std::string_view json, std::string_view filename = index);
    bool allowed(role kind, std::string_view name);
    std::string activation_error(const manifest& set, std::string_view launcher, std::string_view active);
    // `needs_launcher` (if given) receives the set's minimum when only the launcher is too old.
    std::string offer_error(const manifest& set, const release_channel::release& release,
                            release_channel::channel selected, std::string_view launcher,
                            std::string* needs_launcher = nullptr);
    fs::path folder(const fs::path& packages, std::string_view version);
    fs::path download_folder(const fs::path& packages);
    std::optional<manifest> cached(const fs::path& packages, std::string_view version);
    std::optional<manifest> newest(const fs::path& packages, release_channel::channel selected,
                                   std::string_view launcher);
    std::uint64_t missing_bytes(const fs::path& packages, const manifest& set);
    show26_packages::result fetch(const fs::path& packages, const offer& candidate,
        const show26_packages::progress& report, show26_packages::download transport);
    std::string assemble(const fs::path& packages, std::string_view json, std::span<const fs::path> archives,
                         const checked_download::cancel_check& cancelled = {}, std::string_view filename = index,
                         const show26_packages::unpack_callback& unpacking = {});
    bool prune(const fs::path& packages, std::span<const std::string> keep,
               const std::function<bool(const fs::path&)>& discard, std::string_view keep_newer_than = {});
}
