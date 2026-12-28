#include "std_include.hpp"
#include "game.hpp"

#ifdef LAUNCHER_UPDATE_FIXTURE
#include "show23/play_session.hpp"
#include "show23/setup_run.hpp"

#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <versions/records.hpp>

namespace games
{
    namespace
    {
        using namespace ::show23;
        constexpr auto record_text = "{\"title_id\":\"TEST00000\",\"version\":\"1.00\"}\n";
        constexpr auto content = "Synthetic fixture input\n";

        std::optional<fs::path> fixture_install()
        {
            return utils::properties::get_appdata_path() / "fixture-install";
        }

        game_presence inspect_fixture(const fs::path& install)
        {
            const auto dir = install / fixture.game_directory;
            const auto source = dir / "base";
            const auto marker = install / fixture.ready_marker;
            if (!fs::exists(marker) && !fs::exists(dir / fixture.record_file)) return {};
            if (versions::read_record(marker, 64) != fixture.ready_text ||
                versions::read_record(dir / fixture.record_file, 128) != record_text)
                return {record_state::invalid, source, {}};
            return {record_state::ready, source, game_record{{source, fixture.playable_version, 0, {}, {}}, {}, {}, false}};
        }

        std::vector<finding> verify_fixture(const game_record& record, const std::function<bool()>&)
        {
            const auto ok = versions::read_record(record.base.path / fixture.source_executable, 128) == content;
            return {{"fixture.content", ok ? finding_state::passed : finding_state::failed, {}}};
        }

        setup_report setup_fixture(const setup_request& request, const setup_options& options, const setup_progress&)
        {
            using namespace input_paths;
            setup_report report;
            const auto install = *fixture_install();
            const auto fail = [&](const char* id)
            {
                report.stages.front() = {stage_state::failed, {{id, finding_state::failed, {}}}};
                return report;
            };
            auto requested = request.install.lexically_normal();
            if (!requested.empty() && requested.make_preferred() != fs::path(install).make_preferred())
                return fail("check.selection");

            utils::named_mutex mutex(fixture.setup_mutex);
            std::unique_lock lock(mutex, std::try_to_lock);
            if (!lock) return fail("check.busy");
            if (options.cancel && options.cancel())
            {
                report.canceled = true;
                report.stages.front().state = stage_state::stopped;
                return report;
            }

            const auto game = ensure_directory(install / fixture.game_directory);
            const auto base = ensure_directory(install / fixture.game_directory / "base");
            const auto marker = install / fixture.ready_marker;
            const auto manifests = ensure_directory(marker.parent_path());
            if (!game.directory || !base.directory || !manifests.directory ||
                !ensure_directory(install / "data" / "profiles" / "default" / "server").directory ||
                !ensure_directory(install / "data" / "logs").directory ||
                !atomically_write(base, fixture.source_executable, content) ||
                !atomically_write(game, fixture.record_file, record_text) ||
                !atomically_write(manifests, marker.filename(), fixture.ready_text)) return fail("check.internal");
            for (auto& stage : report.stages) stage.state = stage_state::done;
            report.stages[static_cast<std::size_t>(setup_stage::unpack)].state = stage_state::not_needed;
            return report;
        }
    }

    const game_descriptor fixture = []
    {
        // The synthetic bundle follows the same layout and preparation protocol.
        auto game = show23;
        game.port = {};
        game.key = "fixture";
        game.title_id = "TEST00000";
        game.display_name = "Fixture";
        game.card_art = game.banner_art = game.thumb_art = game.content_id = "";
        game.game_directory = R"(data\games\TEST00000)";
        game.ready_text = "TEST00000\n";
        game.engine_cache = "data/engine-cache/TEST00000";
        game.activity_mutex = "fixture-local-server-activity";
        game.setup_mutex = "fixture-game-setup";
        game.runtime_repo = "ChronoRixun/show-pc-fixture-runtime";
        game.card_import = game.unlock_all_cards = game.mods = game.manual_commands = game.versus = false;
        game.roster_saves.reset();
        game.code_prefix = "";
        game.install_folder = fixture_install;
        game.inspect = inspect_fixture;
        game.setup = setup_fixture;
        game.verify = verify_fixture;
        game.play = ::show23::run_fixture_play;
        return game;
    }();
}
#endif
