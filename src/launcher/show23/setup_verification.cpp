#include "std_include.hpp"
#include "setup_verification.hpp"
#include "input_paths.hpp"

namespace show23
{
    const folder_reference& reference_folder(const bool update)
    {
        return update ? games::show23.update.folder : games::show23.base.folder;
    }

    bool findings_pass(const std::vector<finding>& findings)
    {
        return !findings.empty() && std::ranges::none_of(findings, [](const auto& row)
        {
            return row.state == finding_state::failed;
        });
    }

    game_folder verify_folder(const fs::path& root, const bool update, const executable_reference& executable,
                              const folder_reference& reference, std::vector<finding>& findings)
    {
        using enum finding_state;
        const std::string part = update ? "update" : "base";
        const auto add = [&](const std::string& kind, finding_state state, finding_values values = {})
        {
            values.emplace("part", part);
            findings.push_back({"verify." + kind, state, std::move(values)});
        };
        game_folder record{root, update ? games::show23.update.version : games::show23.base.version};
        const auto folder = input_paths::inspect(root);
        if (folder.error != input_paths::path_error::none || !folder.directory)
        {
            add("tree", failed);
            return record;
        }
        record.path = folder.path;
        const auto entry = [&](const char* name, const bool directory, const bool read = false)
        {
            auto item = input_paths::inspect(folder.path / name, false, read);
            if (!item.present || item.error != input_paths::path_error::none || item.directory != directory)
                add("entry", failed, {{"name", std::string(name)}});
            return item;
        };
        const auto binary = entry(games::show23.source_executable, false, true);
        if (binary.present && !binary.directory && binary.error == input_paths::path_error::none)
        {
            const auto digest = binary.length == executable.size ? input_paths::sha256(binary) : std::nullopt;
            const auto known = digest && *digest == executable.sha256;
            add("executable", known ? passed : failed);
            if (known)
            {
                record.executable_size = binary.length;
                record.executable_sha256 = *digest;
            }
        }
        entry("sce_sys/param.sfo", false, true);
        entry(update ? "PATCHLIST.BIN" : "FILELIST.BIN", false, true);
        if (!update) entry("BOOT", true);
        entry("sce_module", true);
        for (std::size_t i = 0; i < module_names.size(); ++i)
        {
            const std::string name = module_names[i];
            const auto module = entry(("sce_module/" + name).c_str(), false, true);
            if (!module.present || module.directory || module.error != input_paths::path_error::none) continue;
            const auto& expected = reference.modules[i];
            if (module.length != expected.size)
            {
                add("moduleSize", failed, {{"name", name}, {"actual", module.length}, {"expected", expected.size}});
                continue;
            }
            const auto digest = input_paths::sha256(module);
            if (!digest) add("entry", failed, {{"name", name}});
            else if (*digest != expected.sha256) add("moduleDigest", notice, {{"name", name}});
        }
        for (std::size_t i = 0; i < directory_names.size(); ++i)
        {
            const std::string name = directory_names[i];
            const auto directory = entry(directory_names[i], true);
            if (!directory.directory || directory.error != input_paths::path_error::none) continue;
            const auto size = input_paths::folder_size(directory.path);
            if (!size)
            {
                add("entry", failed, {{"name", name}});
                continue;
            }
            record.directories[i] = *size;
            const auto expected = reference.directories[i];
            const auto difference = *size < expected ? expected - *size : *size - expected;
            add("directory", *size < expected ? failed : *size > expected ? notice : passed,
                {{"name", name}, {"difference", difference}, {"actual", *size}});
        }
        if (!input_paths::folder_size(folder.path)) add("tree", failed);
        return record;
    }

    std::vector<finding> verify_recorded_game(const game_record& record)
    {
        const input_check_options options;
        std::vector<finding> findings;
        verify_folder(record.base.path, false, options.base, reference_folder(false), findings);
        if (record.update) verify_folder(record.update->path, true, options.update, reference_folder(true), findings);
        return findings;
    }
}
