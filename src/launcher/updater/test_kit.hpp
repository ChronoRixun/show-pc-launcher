#pragma once

#include "release_index.hpp"
#include "set_manifest.hpp"
#include "tools/archive.hpp"

namespace test_kit
{
    inline constexpr std::string_view domain = "show-pc-test-kit-v1\n";
    inline constexpr auto manifest_name = "kit.json";
    inline constexpr auto signature_name = "kit.json.sig";
    inline constexpr std::uint64_t size_limit = 2ull * 1024 * 1024 * 1024;

    struct metadata
    {
        std::string game, version, base, title, set_hash;
        std::uint64_t set_size{};
    };

    bool supported_game(std::string_view game);
    bool reserved_version(std::string_view version);
    bool version_for(std::string_view version, std::string_view base);
    std::optional<metadata> verify(std::string_view body, std::string_view signature,
                                   std::span<const release_index::public_key> keys);
    std::optional<metadata> receipt(const std::filesystem::path& manifests, std::string_view version);
    bool same_server(const parts::manifest& candidate, const parts::manifest& base);

    // Keeps the original file open through inspection, confirmation and staging.
    class package
    {
    public:
        enum class kind { ordinary, refused, kit };
        kind open(const std::filesystem::path& source, std::string_view game, std::string_view launcher,
                  const std::function<bool()>& cancelled = {});
        bool copy_parts(const std::filesystem::path& folder,
                        std::array<std::filesystem::path, set_manifest::runtime_parts.size()>& paths,
                        const std::function<bool()>& cancelled = {});
        metadata info;
        set_manifest::manifest set;
        std::string body, signature, set_json, error;

    private:
        show23::input_paths::location source_;
        archive::zip_reader zip_;
        std::array<mz_uint, set_manifest::runtime_parts.size()> entries_{};
    };
}
