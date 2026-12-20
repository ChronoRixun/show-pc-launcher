#include "std_include.hpp"
#include "setup_verification.hpp"
#include "input_paths.hpp"
#include "sfo.hpp"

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
                              const folder_reference& reference, std::vector<finding>& findings,
                              const games::game_descriptor& game, const std::function<bool()>& cancel)
    {
        using enum finding_state;
        const std::string part = update ? "update" : "base";
        const auto add = [&](const std::string& kind, finding_state state, finding_values values = {})
        {
            values.emplace("part", part);
            findings.push_back({"verify." + kind, state, std::move(values)});
        };
        game_folder record{root, update ? game.update.version : game.base.version};
        if (cancel && cancel()) return record;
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
        const auto binary = entry(game.source_executable, false, true);
        if (binary.present && !binary.directory && binary.error == input_paths::path_error::none)
        {
            const auto digest = binary.length == executable.size ? input_paths::sha256(binary, cancel) : std::nullopt;
            const auto known = digest && *digest == executable.sha256;
            add("executable", known ? passed : failed);
            if (known)
            {
                record.executable_size = binary.length;
                record.executable_sha256 = *digest;
            }
        }
        const auto& required = reference.required;
        const auto check_file = [&](const std::string& path, const std::string& name, const executable_reference& expected)
        {
            const auto file = entry(path.c_str(), false, true);
            if (!file.present || file.directory || file.error != input_paths::path_error::none) return;
            if (file.length != expected.size)
            {
                add("moduleSize", failed, {{"name", name}, {"actual", file.length}, {"expected", expected.size}});
                return;
            }
            const auto digest = input_paths::sha256(file, cancel);
            if (!digest) add("entry", failed, {{"name", name}});
            else if (*digest != expected.sha256) add("moduleDigest", required.files ? failed : notice, {{"name", name}});
        };
        const auto check_metadata = [&]
        {
            const auto file = entry("sce_sys/param.sfo", false, true);
            if (!file.present || file.directory || file.error != input_paths::path_error::none) return;
            std::string bytes(static_cast<std::size_t>((std::min<std::uint64_t>)(file.length, sfo_limit + 1)), '\0');
            if (!input_paths::read_at(file.pins.back().get(), 0, bytes))
            {
                add("entry", failed, {{"name", std::string("sce_sys/param.sfo")}});
                return;
            }
            const auto& expected = update ? game.update : game.base;
            auto field = sfo_difference(bytes, {game.title_id, game.content_id, update ? "gp" : "gd",
                expected.metadata_version, required.metadata.title, required.metadata.attribute});
            if (field == "PSF") add("metadataUnreadable", failed);
            else if (!field.empty()) add("metadataField", failed, {{"name", std::move(field)}});
        };
        if (required.files)
        {
            check_metadata();
            check_file("PS4/ffmpeg.prx", "PS4/ffmpeg.prx", required.ffmpeg);
        }
        else
        {
            entry("sce_sys/param.sfo", false, true);
            entry(update ? "PATCHLIST.BIN" : "FILELIST.BIN", false, true);
            if (!update) entry("BOOT", true);
        }
        if (reference.has_modules) entry("sce_module", true);
        for (std::size_t i = 0; reference.has_modules && i < game.module_names.size() && i < reference.modules.size(); ++i)
        {
            if (cancel && cancel()) return record;
            const std::string name = game.module_names[i];
            check_file("sce_module/" + name, name, reference.modules[i]);
        }
        for (std::size_t i = 0; i < game.directory_names.size() && i < record.directories.size(); ++i)
        {
            if (cancel && cancel()) return record;
            const std::string name = game.directory_names[i];
            const auto directory = entry(game.directory_names[i], true);
            if (!directory.directory || directory.error != input_paths::path_error::none) continue;
            const auto contents = input_paths::folder_contents(directory.path, false, cancel);
            if (!contents)
            {
                add("entry", failed, {{"name", name}});
                continue;
            }
            const auto size = contents->bytes;
            record.directories[i] = size;
            const auto expected = reference.directories[i];
            const auto difference = size < expected ? expected - size : size - expected;
            const auto files = contents->files - contents->explorer_files;
            const auto modded = size < expected && reference.files[i] && files >= reference.files[i];
            add(modded ? "directoryChanged" : "directory", modded || size > expected ? notice : size < expected ? failed : passed,
                {{"name", name}, {"difference", difference}, {"actual", size}});
        }
        if (required.files)
        {
            const auto totals = input_paths::game_data_totals(folder.path, cancel);
            if (!totals) add("tree", failed);
            else if (totals->files < required.files || totals->bytes < required.bytes) add("incompleteBase", failed);
        }
        else if (!input_paths::folder_size(folder.path, false, cancel)) add("tree", failed);
        return record;
    }

    std::vector<finding> verify_recorded_game(const game_record& record, const std::function<bool()>& cancel)
    {
        return verify_recorded_game(record, games::show23, cancel);
    }

    std::vector<finding> verify_recorded_game(const game_record& record, const games::game_descriptor& game,
                                              const std::function<bool()>& cancel)
    {
        std::vector<finding> findings;
        verify_folder(record.base.path, false, game.base.executable, game.base.folder, findings, game, cancel);
        if (record.update) verify_folder(record.update->path, true, game.update.executable, game.update.folder, findings, game, cancel);
        return findings;
    }
}
