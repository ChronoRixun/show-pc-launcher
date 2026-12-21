#include "std_include.hpp"
#include "edition.hpp"
#include "originals.hpp"
#include "mods/game_mods.hpp"
#include "updater/part_store.hpp"

#include <rapidjson/document.h>
#include <utils/cryptography.hpp>
#include <utils/named_mutex.hpp>
#include <utils/string.hpp>

#include <algorithm>
#include <format>
#include <mutex>
#include <sstream>

namespace show24::edition
{
    using namespace show23;
    namespace paths = input_paths;

    namespace
    {
        constexpr auto property = "show24intl-install";
        constexpr auto status_file = "edition-status.txt";

        bool readable_input(const paths::location& file)
        {
            return file.error == paths::path_error::none && file.present && !file.directory;
        }

        bool plain(const paths::location& file)
        {
            return readable_input(file) && file.links == 1;
        }

        std::string read(const fs::path& path, std::size_t limit)
        {
            const auto file = paths::inspect(path, false, true);
            if (!plain(file) || file.length > limit) return {};
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!paths::read_at(file.pins.back().get(), 0, bytes)) return {};
            return bytes;
        }

        std::string line(std::string text)
        {
            text.resize((std::min)(text.size(), text.find_first_of("\r\n")));
            if (text.size() > 512 || std::ranges::any_of(text, [](unsigned char c) { return c < 32; }) ||
                !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0))
                return {};
            return text;
        }

        std::string field(const rapidjson::Value& object, const char* key)
        {
            if (!object.IsObject()) return {};
            const auto it = object.FindMember(key);
            if (it == object.MemberEnd() || !it->value.IsString()) return {};
            return {it->value.GetString(), it->value.GetStringLength()};
        }

        std::string field_revision(const fs::path& out)
        {
            const auto bytes = read(out / "pack.json", 4 * 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            return line(field(doc, "revision"));
        }

        std::vector<std::string> menu_files(const parts::installed_runtime& runtime)
        {
            if (runtime.root.empty() || !runtime.error.empty()) return {};
            const auto profile = parts::component_folder(runtime, parts::id::profile);
            std::istringstream rows(read(profile / "edition/menu_originals.inc", 16 * 1024));
            std::vector<std::string> files;
            for (std::string row; std::getline(rows, row);)
            {
                if (!row.starts_with("EDITION_MENU(")) continue;
                const auto first = row.find('"');
                if (first == row.npos) continue;
                const auto last = row.find('"', first + 1);
                if (last != row.npos && last > first + 1)
                    files.push_back(row.substr(first + 1, last - first - 1));
            }
            return files;
        }

        // A rebuild may overwrite files left by a previous attempt. Never let the writer
        // follow a junction, symbolic link or hard link into another install or the base.
        bool safe_output(const fs::path& root)
        {
            std::error_code error;
            for (auto it = fs::recursive_directory_iterator(root, error);
                 !error && it != fs::recursive_directory_iterator(); it.increment(error))
            {
                const auto item = paths::inspect(it->path());
                if (item.error != paths::path_error::none || (!item.directory && !plain(item))) return false;
            }
            return !error;
        }

        bool build(const play_request& request, const play_options& options, const fs::path& out, std::string& reason)
        {
            if (!safe_output(out)) return false;
            if (options.phase) options.phase(play_phase::editionBuild);
            std::vector<std::wstring> args{L"--game", request.base.native(), L"--out", out.native()};
            const auto modern = !request.edition_originals.empty();
            if (modern) args.insert(args.end(), {L"--originals", request.edition_originals.native()});
            return originals::run_builder(request, options, std::move(args), "edition", modern, reason) == 0;
        }
    }

    std::optional<fs::path> install_folder()
    {
        const auto saved = saved_install(property);
        if (!saved) return {};
        const auto root = paths::inspect(*saved, true);
        if (root.error != paths::path_error::none) return {};
        if (const auto stock = show24::install_folder())
        {
            const auto other = paths::inspect(*stock, true);
            if (other.error != paths::path_error::none || paths::contains(root.path, other.path) ||
                paths::contains(other.path, root.path)) return {};
        }
        return root.path;
    }

    game_presence inspect_game(const fs::path& install)
    {
        return show23::inspect_game(install, games::show24intl);
    }

    std::optional<references> base_references()
    {
        auto refs = active_references();
        // Files in PS4, CROSS, FLUX and FRONTEND of the unpacked 1.00 base.
        if (refs && refs->base.directories == games::show24.base.folder.directories) refs->base.files = {67'911, 4'145, 242, 119};
        return refs;
    }

    std::vector<finding> verify(const game_record& record, const std::function<bool()>& cancel)
    {
        const auto refs = base_references();
        if (!refs || record.update) return {{"verify.record", finding_state::failed, {}}};
        std::vector<finding> findings;
        verify_folder(record.base.path, false, refs->base_executable, refs->base, findings, games::show24intl, cancel);
        return findings;
    }

    setup_report setup(const setup_request& request, const setup_options& given, const setup_progress& progress)
    {
        const auto refs = base_references();
        if (!refs || request.kind != source_kind::folder || request.update)
        {
            setup_report report;
            report.stages.front() = {stage_state::failed, {{"check.selection", finding_state::failed, {}}}};
            return report;
        }
        auto options = given;
        options.inputs.game = &games::show24intl;
        options.inputs.base = refs->base_executable;
        options.base = refs->base;
        options.other_install = games::show24.install_folder;
        options.remember = [](const fs::path& path) { return save_install(property, path); };
        return run_setup(request, options, progress);
    }

    fs::path manifest_path(const play_request& request)
    {
        return request.install / "data" / "edition-pack" / request.server_version / "overlay.txt";
    }

    game_mods::edition_files mod_files(const fs::path& install, const parts::installed_runtime& runtime)
    {
        game_mods::edition_files result;
        if (runtime.root.empty() || !runtime.error.empty()) return result;
        result.menus = menu_files(runtime);
        const auto bytes = read(install / "data/edition-pack" / runtime.root.filename() / "pack.json", 4 * 1024 * 1024);
        rapidjson::Document doc;
        if (doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size()).HasParseError() ||
            field(doc, "edition") != "intl-classic") return result;
        const auto files = doc.FindMember("files");
        if (files != doc.MemberEnd() && files->value.IsArray() && files->value.Size() <= 4096)
        {
            for (const auto& entry : files->value.GetArray())
                if (auto path = field(entry, "path"); !path.empty() && path.find('\0') == path.npos)
                    result.built.push_back(std::move(path));
        }
        return result;
    }

    launch_plan build_launch_plan(const play_request& given, const launch_paths& paths)
    {
        auto request = given;
        request.online.reset();
        auto plan = show24::build_launch_plan(request, paths);
        plan.environment.emplace_back(L"BB_EDITION", L"intl-classic");
        if (request.mod_manifest.empty())
            plan.environment.emplace_back(L"BB_MODS_MANIFEST", manifest_path(request).native());
        if (!request.edition_originals.empty())
            plan.environment.emplace_back(L"BB_EDITION_ORIGINALS", request.edition_originals.native());
        return plan;
    }

    std::optional<pack> verify_pack(const fs::path& out, const fs::path& base, const std::function<bool()>& cancel,
                                    const bool require_plain_base, std::span<const originals::outcome::pinned_file> store_files)
    {
        const auto bytes = read(out / "pack.json", 4 * 1024 * 1024);
        rapidjson::Document doc;
        if (bytes.empty() || bytes.find('\0') != bytes.npos ||
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size()).HasParseError() ||
            field(doc, "edition") != "intl-classic" || doc.MemberCount() != 4) return {};
        pack result;
        result.revision = field(doc, "revision");
        if (result.revision.empty() || line(result.revision) != result.revision) return {};
        for (const bool input : {true, false})
        {
            const auto list = doc.FindMember(input ? "base" : "files");
            if (list == doc.MemberEnd() || !list->value.IsArray() || list->value.Empty() || list->value.Size() > 4096)
                return {};
            for (const auto& entry : list->value.GetArray())
            {
                const auto path = field(entry, "path");
                const auto hash = field(entry, "sha256");
                if (path.empty() || path.find('\\') != path.npos || hash.size() != 64 ||
                    entry.MemberCount() != (input ? 2u : 3u)) return {};
                const auto target = paths::relative_child(input ? base : out / "files", utils::string::utf8_to_path(path));
                if (!target) return {};
                if (input && !store_files.empty())
                {
                    // The caller still holds the verified store files open.
                    const auto pinned = std::ranges::find(store_files, path, &originals::outcome::pinned_file::path);
                    if (pinned == store_files.end() || pinned->sha256 != hash) return {};
                    continue;
                }
                auto file = paths::inspect(*target, false, true);
                if (!(input && !require_plain_base ? readable_input(file) : plain(file))) return {};
                if (!input)
                {
                    const auto size = entry.FindMember("size");
                    if (size == entry.MemberEnd() || !size->value.IsUint64() || file.length != size->value.GetUint64()) return {};
                    result.files.push_back(path);
                }
                if (paths::sha256(file, cancel) != hash) return {};
                result.pins.push_back(std::move(file));
            }
        }
        auto manifest = game_mods::build_overlay(out, result.files);
        if (!manifest) return {};
        result.manifest = std::move(*manifest);
        result.fingerprint = utils::cryptography::sha256::compute(bytes, true);
        return result;
    }

    pack_status diagnostics(const fs::path& install)
    {
        const auto status = line(read(install / "data/edition-pack" / status_file, 2048));
        // Receipts can contain builder output or locally edited text. Expose only fixed states.
        if (status.empty()) return pack_status::not_built;
        if (status.find(" build refused: ") != status.npos) return pack_status::build_refused;
        if (status.ends_with(" verification failed")) return pack_status::verification_failed;
        return pack_status::recorded;
    }

    play_result play(const play_request& given, const play_options& options)
    {
        utils::named_mutex activity(games::show24intl.activity_mutex);
        if (!activity.try_lock(options.activity_wait)) return {"busyOther"};
        std::unique_lock lock(activity, std::adopt_lock);
        auto request = given;
        request.online.reset();
        request.versus.reset();
        request.mod_manifest.clear();
        request.server_stop_file.clear();
        // Assembled manifests carry the selected set version, including reused part ZIPs.
        if (!parts::is_version(request.server_version) || request.engine.parent_path().filename() != request.server_version)
            return {"editionInvalid"};
        const auto runtime = parts::read_runtime(request.install);
        const auto uses_store = !originals::marker(runtime).empty();
        if (uses_store)
        {
            const auto install = paths::inspect(request.install);
            const auto base = paths::inspect(request.base);
            if (!install.directory || !base.directory || paths::contains(install.path, base.path) ||
                paths::contains(base.path, install.path)) return {"originalsError"};
        }
        const auto manifest = manifest_path(request);
        const auto root = paths::ensure_directory(manifest.parent_path().parent_path());
        const auto out = paths::ensure_directory(manifest.parent_path());
        if (!root.directory || !out.directory) return {"editionInvalid"};
        const auto executable = paths::inspect(request.base / games::show24intl.source_executable, false, true);
        const auto digest = paths::sha256(executable, options.stop);
        const auto refs = active_references();
        if (!digest || !refs || *digest != refs->base_executable.sha256) return {"editionInvalid"};
        request.edition_originals.clear();
        originals::outcome originals_result;
        if (uses_store)
        {
            const auto spec = originals::read_marker(runtime);
            originals_result = spec ? originals::prepare(request, *spec, {}, options) : originals::outcome{"error"};
            if (options.originals_status) options.originals_status(originals_result);
            if (options.stop && options.stop()) return {"stopped"};
            const std::string_view state = originals_result.status;
            if (state != "complete")
                return {state == "missing" ? "originalsMissing" : state == "space" ? "originalsSpace" : "originalsError",
                    0, originals_result.reason};
            request.edition_originals = originals::store(request.install);
        }
        const auto use_originals = !request.edition_originals.empty();
        const auto& pack_base = use_originals ? request.edition_originals : request.base;
        const auto prefix = request.server_version + "\n" + *digest + "\n";
        const auto receipt = out.path / "verified.txt";
        auto current = verify_pack(out.path, pack_base, options.stop, use_originals, originals_result.pins);
        if (!current || read(receipt, 512) != prefix + current->fingerprint)
        {
            current.reset();
            if (options.stop && options.stop()) return {"stopped"};
            // Invalidate first so a failed or interrupted builder cannot publish partial results.
            if (!paths::atomically_write(out, receipt.filename(), "building")) return {"editionInvalid"};
            std::string reason;
            if (!build(request, options, out.path, reason))
            {
                if (options.stop && options.stop()) return {"stopped"};
                const auto revision = field_revision(out.path);
                paths::atomically_write(root, status_file, revision + " build refused: " + reason);
                return {"editionFailed", 0, reason};
            }
            current = verify_pack(out.path, pack_base, options.stop, use_originals, originals_result.pins);
            if (!current || !paths::atomically_write(out, receipt.filename(), prefix + current->fingerprint))
            {
                paths::atomically_write(root, status_file, field_revision(out.path) + " verification failed");
                return {"editionInvalid"};
            }
        }
        if (read(manifest, 4 * 1024 * 1024) != current->manifest &&
            !paths::atomically_write(out, manifest.filename(), current->manifest)) return {"editionInvalid"};
        const auto pinned = paths::inspect(manifest, false, true);
        if (!plain(pinned)) return {"editionInvalid"};
        paths::atomically_write(root, status_file, current->revision);
        std::string error;
        const game_mods::edition_files files{std::move(current->files), menu_files(runtime)};
        auto overlay = game_mods::build_overlay(request.install, request.base, error, nullptr, games::show24intl.key,
            &files, request.server_version);
        if (!overlay) return {"modPack", 0, std::move(error)};
        if (overlay->edition_limit) return {"editionModLimit", static_cast<std::uint32_t>(files.built.size())};
        request.mod_manifest = std::move(overlay->manifest);
        if (options.mod_status) options.mod_status(std::move(*overlay));
        return run_game_play(games::show24intl, request, options);
    }
}
