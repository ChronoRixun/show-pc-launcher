#include "std_include.hpp"
#include "show24.hpp"
#include "games/game.hpp"
#include "show23/input_paths.hpp"

#include <rapidjson/document.h>
#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <format>
#include <mutex>

namespace show24
{
    namespace
    {
        using namespace show23;
        constexpr auto install_property = "show24-install";

        setup_report refused(const char* id)
        {
            setup_report report;
            report.stages.front() = {stage_state::failed, {{id, finding_state::failed, {}}}};
            return report;
        }

        const rapidjson::Value* member(const rapidjson::Value& object, const char* name)
        {
            if (!object.IsObject()) return nullptr;
            const auto found = object.FindMember(name);
            return found == object.MemberEnd() ? nullptr : &found->value;
        }

        std::optional<executable_reference> executable(const rapidjson::Value* value, std::vector<std::string>& digests)
        {
            const auto size = value ? member(*value, "size") : nullptr;
            const auto sha = value ? member(*value, "sha256") : nullptr;
            if (!size || !sha || !size->IsUint64() || !sha->IsString()) return std::nullopt;
            std::string digest(sha->GetString(), sha->GetStringLength());
            if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos) return std::nullopt;
            // The reference keeps a view of the digest: the strings live as long as the parsed result.
            digests.push_back(std::move(digest));
            return executable_reference{size->GetUint64(), {}};
        }

        bool directories(const rapidjson::Value* value, std::array<std::uint64_t, 4>& sizes)
        {
            if (!value || !value->IsArray() || value->Size() != sizes.size()) return false;
            for (rapidjson::SizeType i = 0; i < value->Size(); ++i)
            {
                if (!(*value)[i].IsUint64()) return false;
                sizes[i] = (*value)[i].GetUint64();
            }
            return true;
        }

        // Parsed references with storage for their digests.
        struct parsed_references
        {
            references value;
            std::vector<std::string> digests;
        };

        std::optional<parsed_references> parse(std::string_view json)
        {
            rapidjson::Document doc;
            if (doc.Parse(json.data(), json.size()).HasParseError() || !doc.IsObject()) return std::nullopt;
            parsed_references out;
            out.digests.reserve(7);
            const auto base = member(doc, "base");
            const auto update = member(doc, "update");
            if (!base || !update) return std::nullopt;
            const auto base_exe = executable(member(*base, "executable"), out.digests);
            const auto update_exe = executable(member(*update, "executable"), out.digests);
            if (!base_exe || !update_exe || !directories(member(*base, "directories"), out.value.base.directories) ||
                !directories(member(*update, "directories"), out.value.update.directories)) return std::nullopt;
            // Optional: the number of files in each directory.
            if (const auto files = member(*base, "files"); files && !directories(files, out.value.base.files)) return std::nullopt;
            const auto modules = member(*base, "modules");
            if (!modules || !modules->IsArray() || modules->Size() != out.value.base.modules.size()) return std::nullopt;
            for (rapidjson::SizeType i = 0; i < modules->Size(); ++i)
            {
                const auto module = executable(&(*modules)[i], out.digests);
                if (!module) return std::nullopt;
                out.value.base.modules[i] = *module;
            }
            out.value.base_executable = *base_exe;
            out.value.update_executable = *update_exe;
            out.value.update.has_modules = false;
            return out;
        }

        references descriptor_references()
        {
            const auto& game = games::show24;
            return {game.base.executable, game.update.executable, game.base.folder, game.update.folder};
        }
    }

    std::optional<references> parse_references(std::string_view json)
    {
        // The digests are views of strings kept for the process: [0] base executable, [1] update
        // executable, [2..6] the modules, in the order parse read them.
        static std::mutex guard;
        static std::vector<std::unique_ptr<parsed_references>> kept;
        auto result = parse(json);
        if (!result) return std::nullopt;
        std::lock_guard lock(guard);
        kept.push_back(std::make_unique<parsed_references>(std::move(*result)));
        auto& stored = *kept.back();
        stored.value.base_executable.sha256 = stored.digests[0];
        stored.value.update_executable.sha256 = stored.digests[1];
        for (std::size_t i = 0; i < stored.value.base.modules.size(); ++i)
            stored.value.base.modules[i].sha256 = stored.digests[2 + i];
        return stored.value;
    }

    std::optional<references> active_references()
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::test_instance::active())
        {
            struct fixture_override
            {
                bool named{};
                std::optional<references> value;
            };
            static const auto overridden = []
            {
                wchar_t path[MAX_PATH]{};
                const auto length = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_SHOW24_REFERENCE", path, MAX_PATH);
                if (!length) return fixture_override{};
                if (length >= MAX_PATH) return fixture_override{true};
                const auto file = input_paths::inspect(path, false, true);
                if (file.error != input_paths::path_error::none || file.directory || !file.length || file.length > 64 * 1024)
                    return fixture_override{true};
                std::string text(static_cast<std::size_t>(file.length), '\0');
                if (!input_paths::read_at(file.pins.back().get(), 0, text)) return fixture_override{true};
                return fixture_override{true, parse_references(text)};
            }();
            if (overridden.named) return overridden.value;
        }
#endif
        return descriptor_references();
    }

    std::optional<fs::path> install_folder()
    {
        return saved_install(install_property);
    }

    std::optional<fs::path> saved_install(const char* key)
    {
        const auto saved = utils::properties::load(key);
        if (!saved) return std::nullopt;
        const auto path = utils::string::utf8_to_path(*saved);
        return is_local_path(path) ? std::optional(path) : std::nullopt;
    }

    bool remember_install(const fs::path& install)
    {
        return save_install(install_property, install);
    }

    bool save_install(const char* key, const fs::path& install)
    {
        const auto properties = input_paths::inspect(utils::properties::get_appdata_path() / "user" / "properties.json", true);
        if (properties.error != input_paths::path_error::none || properties.directory || properties.links > 1) return false;
        const auto path = utils::string::path_to_utf8(install);
        utils::properties::store(key, path);
        return utils::properties::load(key) == path;
    }

    game_presence inspect(const fs::path& install)
    {
        return inspect_game(install, games::show24);
    }

    setup_report setup(const setup_request& request, const setup_options& given, const setup_progress& progress)
    {
        // Show 24 packages have not been tried with the supported unpackers: the page offers folders only.
        if (request.kind != source_kind::folder) return refused("check.selection");
        const auto chosen = active_references();
        if (!chosen) return refused("check.internal");
        auto options = given;
        options.inputs.game = &games::show24;
        options.inputs.base = chosen->base_executable;
        options.inputs.update = chosen->update_executable;
        options.base = chosen->base;
        options.update = chosen->update;
        options.remember = remember_install;
        if (games::show24intl_listed()) options.other_install = games::show24intl.install_folder;
        return run_setup(request, options, progress);
    }

    std::vector<finding> verify(const game_record& record, const std::function<bool()>& cancel)
    {
        const auto chosen = active_references();
        if (!chosen) return {{"verify.record", finding_state::failed, {}}};
        std::vector<finding> findings;
        verify_folder(record.base.path, false, chosen->base_executable, chosen->base, findings, games::show24, cancel);
        if (record.update)
            verify_folder(record.update->path, true, chosen->update_executable, chosen->update, findings, games::show24, cancel);
        return findings;
    }

    play_result play(const play_request& request, const play_options& options)
    {
        // This launcher runs one Show 24 session at a time, so a held lock is another program's.
        utils::named_mutex activity(games::show24.activity_mutex);
        if (!activity.try_lock(options.activity_wait)) return {"busyOther"};
        std::unique_lock lock(activity, std::adopt_lock);
        return run_game_play(games::show24, request, options);
    }

    launch_plan build_launch_plan(const play_request& request, const launch_paths& paths)
    {
        std::vector<std::wstring> arguments{paths.boot.native(), L"--content-profile", paths.content.native(),
            L"--app0", paths.base.native(), L"--user", paths.user.native(), L"--timeout", L"0"};
        if (!paths.trophies.empty()) arguments.insert(arguments.end(), {L"--trophies", paths.trophies.native()});
        if (!request.offline_only) arguments.insert(arguments.end(), {L"--local-service-ca", paths.certificate.native()});
        // Online play: the engine installs its session and relay hooks (it needs --app0, the local service
        // and CUSA43942 01.00, which Play always gives it).
        if (!request.offline_only && request.online) arguments.emplace_back(L"--show24-pvp");
        std::vector<environment_entry> environment{
            {L"BB_CONFIG", (paths.engine_profile / "bbport.ini").native()},
            {L"BB_INPUT_CONFIG", (paths.engine_profile / "input.ini").native()},
            {L"BB_GPU_USER_DIR", paths.user.native()},
            {L"BB_VBLANK_HZ", L"60"},
            {L"BB_READBACK_SMALL_BUFFERS", L"1"},
            {L"BB_READBACK_SMALL_GATE", L"1"},
            {L"BB_READBACK_SMALL_MAX", L"4096"},
            {L"BB_READBACK_TARGETS", L"256x512"},
            {L"BB_EXE", utils::string::convert(std::string(games::show24.source_executable))},
            {L"BB_LOADEXEC_FILE", (paths.logs / "loadexec.txt").native()},
            {L"BB_LOG_BUFFER", L"1"},
            {L"BB_WINDOW_SIZE", std::format(L"{}x{}", request.display_resolution.width, request.display_resolution.height)},
            {L"BB_FULLSCREEN", request.fullscreen ? L"1" : L"0"},
            {L"BB_USER_NAME", request.player_name.empty() ? L"Player" : utils::string::convert(request.player_name)},
            {L"TEMP", paths.logs.native()},
            {L"TMP", paths.logs.native()},
        };
        return {paths.executable, paths.executable.parent_path(), std::move(arguments), std::move(environment), L"BB_"};
    }
}
