#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <variant>
#include <vector>
#include <optional>
#include <string>

namespace show23
{
    namespace fs = std::filesystem;

    enum class source_kind { package, folder, automatic };

    struct setup_request
    {
        source_kind kind;
        fs::path base;
        std::optional<fs::path> update;
        fs::path install;
        fs::path unpacker;
        std::string unpacker_consent;
        std::string existing_copy;
        std::string displayed_unpacker;
    };

    enum class finding_state { passed, failed, notice, later };
    const char* state_name(finding_state value);

    using finding_values = std::map<std::string, std::variant<std::string, std::uint64_t>>;
    struct finding
    {
        std::string id;
        finding_state state;
        finding_values values;
    };

    // Successful checks carry canonical source paths and the detected kinds.
    struct checked_inputs
    {
        setup_request request;
        std::string base_version;
        bool has_update{};
        bool update_is_package{};
        std::uint64_t base_image_bytes{};
        std::uint64_t update_image_bytes{};
        std::string update_version;
        std::optional<std::uint64_t> needed_bytes;
        std::optional<std::uint64_t> available_bytes;
        std::vector<finding> findings;

        bool passed() const;
    };

    std::optional<fs::path> install_folder();
    bool is_local_path(const fs::path& path);
    bool remember_install(const fs::path& install);
}
