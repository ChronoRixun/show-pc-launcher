#pragma once

#include "list.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The installed copies of an outside game's program (docs/outside-games.md#installed-files). One ZIP
// becomes one version folder; there is no set.json, server or profile part.
//
//   <root>/versions/<version>/program/...   the ZIP's files
//   <root>/versions/<version>/package.json  what was installed: the ZIP's hash and every file's
//   <root>/selection.json                   the version Play starts and the one before it
//   <root>/downloads/<sha256>.zip           the checked ZIP, removed after it was installed
//
// Saves are never in here, so replacing or removing a version can't touch them.
namespace outside
{
    namespace fs = std::filesystem;
    using cancel_check = std::function<bool()>;

    struct package_file
    {
        std::string path, sha256; // '/' separators
        std::uint64_t size{};
    };

    struct package
    {
        std::string version, tag, sha256; // of the ZIP
        std::vector<package_file> files;
        fs::path folder; // .../program
    };

    struct selection
    {
        std::string current, previous; // "" when none
    };

    fs::path downloads_folder(const fs::path& root);
    selection read_selection(const fs::path& root);
    // The record of an installed version, without reading its files; nullopt when missing or damaged.
    std::optional<package> read_package(const fs::path& root, std::string_view version);

    // Checks `zip` against the listed size and SHA-256, unpacks it beside the installed versions and
    // selects it. `program` must be a file at the top of the ZIP. Until the last step the version
    // selected before stays as it was. Empty on success, "cancelled", else an error for the log.
    std::string install(const fs::path& root, const release& listed, const fs::path& zip, std::string_view program,
                        const cancel_check& cancelled = {});

    // Every recorded file is there with its size and SHA-256. Files the program added are ignored.
    std::string verify(const package& value, const cancel_check& cancelled = {});

    // Selects the version before, after checking its files; the current one becomes the previous one.
    // "withdrawn" when that version is one of `withdrawn`: going back never leads to a broken version.
    std::string restore(const fs::path& root, const std::vector<std::string>& withdrawn, const cancel_check& cancelled = {});
}
