#include "std_include.hpp"
#include "dry_run.hpp"
#include "show23/play_session.hpp"
#include "show23/game_record.hpp"
#include "updater/part_store.hpp"

#include <rapidjson/writer.h>
#include <shellapi.h>
#include <utils/finally.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <version.hpp>

namespace games
{
    std::string dry_run_plan(const game_descriptor& game, const std::filesystem::path& install,
                             std::string_view bundled_version, show23::resolution resolution)
    {
        const auto runtime = parts::read_runtime(install);
        const auto* shape = parts::server_shape(runtime, game);
        const auto engine = runtime.error.empty() && !runtime.root.empty()
            ? parts::component_folder(runtime, parts::id::emulator) : install / "runtime" / bundled_version / "emulator";
        const auto presence = game.inspect(install);
        const auto base = presence.record ? presence.record->base.path : install / game.game_directory / "base";
        const auto profile = install / "data" / "profiles" / "default";
        const auto cache = install / game.engine_cache / "<cache-key>";
        const auto native = [](std::filesystem::path path) { return path.make_preferred(); };
        show23::play_request request{install, base, {}, {}, engine, false, {}, resolution, {}};
        request.offline_only = parts::offline_only(runtime);
        if (&game == &show24intl)
            request.server_version = runtime.root.empty() ? std::string(bundled_version) : runtime.root.filename().string();
        const auto plan = (shape ? shape : &game)->build_launch_plan(request, {
            native(engine / game.engine_executable), native(cache / "boot-linked.bin"), native(cache / "content.bin"),
            native(base), native(profile / "engine"), native(profile / "engine" / "user"),
            native(profile / "server" / game.server_credentials), native(install / "data" / "logs")});

        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        const auto wide = [&](const std::wstring& text)
        {
            const auto utf8 = utils::string::convert(text);
            writer.String(utf8.data(), static_cast<rapidjson::SizeType>(utf8.size()));
        };
        writer.StartObject();
        writer.Key("executable");
        wide(plan.executable.native());
        writer.Key("arguments");
        writer.StartArray();
        for (const auto& argument : plan.arguments) wide(argument);
        writer.EndArray();
        writer.Key("environment");
        writer.StartObject();
        for (const auto& [key, value] : plan.environment) { wide(key); wide(value); }
        writer.EndObject();
        writer.Key("workingDirectory");
        wide(plan.directory.native());
        writer.EndObject();
        return std::string(buffer.GetString(), buffer.GetSize()) + '\n';
    }

    int run_dry_run()
    {
        const auto write = [](DWORD descriptor, std::string_view text)
        {
            auto stream = GetStdHandle(descriptor);
            if (!stream || stream == INVALID_HANDLE_VALUE)
            {
                AttachConsole(ATTACH_PARENT_PROCESS);
                stream = GetStdHandle(descriptor);
            }
            const auto size = static_cast<DWORD>(text.size());
            DWORD written{};
            return WriteFile(stream, text.data(), size, &written, nullptr) && written == size;
        };

        int count{};
        const auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) return 2;
        const auto release = utils::finally([&] { LocalFree(args); });
        for (int i = 1; i + 2 < count; ++i)
        {
            if (_wcsicmp(args[i], L"-dry-run-play") != 0) continue;
            const game_descriptor* game{};
            const std::wstring_view key(args[i + 1]);
            if (key == L"show23") game = &show23;
            if (key == L"show24" && show24_listed()) game = &show24;
            if (key == L"show20" && show20_listed()) game = &show20;
            if (key == L"show21" && show21_listed()) game = &show21;
            if (key == L"show22" && show22_listed()) game = &show22;
            if (key == L"show24intl" && show24intl_listed()) game = &show24intl;
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (key == L"fixture" && utils::test_instance::active()) game = &fixture;
#endif
            if (!game || !*args[i + 2]) break;
            try
            {
                const auto install = std::filesystem::absolute(args[i + 2]).lexically_normal();
                if (::show23::is_local_path(install))
                {
                    const auto resolution = show23::load_game_resolution(game->key).value_or(show23::default_resolution);
                    return write(STD_OUTPUT_HANDLE, dry_run_plan(*game, install, VERSION_RELEASE, resolution)) ? 0 : 1;
                }
            }
            catch (const std::exception& error)
            {
                write(STD_ERROR_HANDLE, std::string(error.what()) + '\n');
                return 1;
            }
            break;
        }
        write(STD_ERROR_HANDLE, "Usage: -dry-run-play <game> <local install folder>\n");
        return 2;
    }
}
