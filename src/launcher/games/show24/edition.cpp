#include "std_include.hpp"
#include "edition.hpp"
#include "mods/game_mods.hpp"
#include "updater/part_store.hpp"

#include <rapidjson/document.h>
#include <utils/cryptography.hpp>
#include <utils/named_mutex.hpp>
#include <utils/string.hpp>

#include <algorithm>
#include <format>
#include <mutex>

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
            const auto script = paths::inspect(request.engine.parent_path() / "tools/profile" / parts::edition_builder, false, true);
            const auto python = paths::inspect(request.python, false, true);
            const auto logs = paths::inspect(request.install / "data/logs");
            if (!plain(script) || !plain(python) || !logs.directory || !safe_output(out)) return false;
            if (options.phase) options.phase(play_phase::editionBuild);
            const auto log = logs.path / std::format("edition-{}-{}.log", GetCurrentProcessId(), GetTickCount64());
            SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
            child_process child;
            {
                const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                const paths::handle sink(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
                const paths::handle output(CreateFileW(paths::extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                    &inherit, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
                const std::vector<std::wstring> args{L"-B", L"-X", L"utf8", L"-u", script.path.native(),
                    L"--game", request.base.native(), L"--out", out.native()};
                if (!input || !sink || !output || !child.start(python.path, script.path.parent_path(), args, input.get(),
                    sink.get(), output.get(), true, {}, L"BB_")) return false;
            }
            while (child.running() && !(options.stop && options.stop())) Sleep(30);
            const auto code = child.exit_code();
            if (!child.stop() || !code || *code)
            {
                reason = line(read(log, 4096));
                return false;
            }
            return true;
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

    setup_report setup(const setup_request& request, const setup_options& given, const setup_progress& progress)
    {
        const auto refs = active_references();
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

    launch_plan build_launch_plan(const play_request& given, const launch_paths& paths)
    {
        auto request = given;
        request.online.reset();
        auto plan = show24::build_launch_plan(request, paths);
        plan.environment.emplace_back(L"BB_EDITION", L"intl-classic");
        plan.environment.emplace_back(L"BB_MODS_MANIFEST", manifest_path(request).native());
        return plan;
    }

    std::optional<pack> verify_pack(const fs::path& out, const fs::path& base, const std::function<bool()>& cancel)
    {
        const auto bytes = read(out / "pack.json", 4 * 1024 * 1024);
        rapidjson::Document doc;
        if (bytes.empty() || bytes.find('\0') != bytes.npos ||
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size()).HasParseError() ||
            field(doc, "edition") != "intl-classic" || doc.MemberCount() != 4) return {};
        pack result;
        result.revision = field(doc, "revision");
        if (result.revision.empty() || line(result.revision) != result.revision) return {};
        std::vector<std::string> files;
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
                auto file = paths::inspect(*target, false, true);
                if (!(input ? readable_input(file) : plain(file))) return {};
                if (!input)
                {
                    const auto size = entry.FindMember("size");
                    if (size == entry.MemberEnd() || !size->value.IsUint64() || file.length != size->value.GetUint64()) return {};
                    files.push_back(path);
                }
                if (paths::sha256(file, cancel) != hash) return {};
                result.pins.push_back(std::move(file));
            }
        }
        auto manifest = game_mods::build_overlay(out, files);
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
        const auto manifest = manifest_path(request);
        const auto root = paths::ensure_directory(manifest.parent_path().parent_path());
        const auto out = paths::ensure_directory(manifest.parent_path());
        if (!root.directory || !out.directory) return {"editionInvalid"};
        const auto executable = paths::inspect(request.base / games::show24intl.source_executable, false, true);
        const auto digest = paths::sha256(executable, options.stop);
        const auto refs = active_references();
        if (!digest || !refs || *digest != refs->base_executable.sha256) return {"editionInvalid"};
        const auto prefix = request.server_version + "\n" + *digest + "\n";
        const auto receipt = out.path / "verified.txt";
        auto current = verify_pack(out.path, request.base, options.stop);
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
            current = verify_pack(out.path, request.base, options.stop);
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
        return run_game_play(games::show24intl, request, options);
    }
}
