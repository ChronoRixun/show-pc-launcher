#pragma once

#include "show26.hpp"

#include <optional>
#include <vector>

namespace show26_install
{
    namespace fs = std::filesystem;

    struct slot
    {
        std::string version, fingerprint, input_key;
        explicit operator bool() const { return !version.empty(); }
    };

    struct selection
    {
        fs::path dump;
        slot current, previous, trial;
        bool previous_legacy{};
        bool valid{true};

        const slot& selected() const { return trial ? trial : current; }
        void confirm();
        std::vector<std::string> retained_versions() const;
    };

    fs::path root(const fs::path& data);
    selection read(const fs::path& install);
    bool write(const fs::path& install, const selection& state);
    std::string prepared_key(const fs::path& install, const show26::package& package);
    bool valid_receipt(const fs::path& receipt, const slot& trial, const fs::path& run, std::string_view mode);
    bool offline_can_confirm(std::string_view current_server, std::string_view trial_server);
    void prune(const fs::path& install, const fs::path& packages, const selection& state);

    enum class retirement { kept, removed, archived };
    retirement retire_legacy(const fs::path& install, const fs::path& run, std::string_view version);
    void prune_legacy_package(const fs::path& install, const fs::path& packages, std::string_view version);
}
