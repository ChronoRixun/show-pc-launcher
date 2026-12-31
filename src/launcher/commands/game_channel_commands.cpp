#include "std_include.hpp"
#include "game_channel_commands.hpp"
#include "downloaded_zip_commands.hpp"
#include "show26_preview.hpp"
#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "show23/game_record.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/test_kit.hpp"
#include <versions/records.hpp>

#include <utils/flags.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

#include <chrono>
#include <map>
#include <thread>

namespace commands::game_channel_commands
{
    namespace
    {
        // up-to-date: nothing newer than the active runtime; available: a newer set to download;
        // ready: a newer runtime is on disk and Update engine and server activates it.
        struct channel_state
        {
            game_hooks hooks;
            std::mutex mutex;
            std::string phase{"idle"};
            std::string latest, error;
            std::uint64_t missing{}, done{}, total{};
            double speed{};
            std::int64_t checked_at{};
            update_notice::check_window checks;
            bool check_failed{}, check_note{};
            std::optional<game_channel::offer> offer;
            std::filesystem::path phase_install;
            // The newest set needs a newer launcher: its version and min_launcher.
            std::string needs_version, needs_launcher;
            downloaded_zip::result import_error{};
            // The channel the last check asked; a check result is only for that channel.
            std::optional<release_channel::channel> checked_channel;
            bool working{};
            bool download_canceled{};
            std::atomic_bool cancel{};
            std::jthread worker;
            std::unique_ptr<test_kit::package> kit;
            std::filesystem::path kit_install;
            std::string kit_ticket, kit_phase, kit_error;
        };

        std::map<std::string, channel_state, std::less<>>& states()
        {
            static std::map<std::string, channel_state, std::less<>> entries;
            return entries;
        }

        channel_state* find(const rapidjson::Value& value)
        {
            if (!value.IsObject()) return nullptr;
            const auto field = value.FindMember("game");
            if (field == value.MemberEnd() || !field->value.IsString()) return nullptr;
            const auto it = states().find(std::string_view(field->value.GetString(), field->value.GetStringLength()));
            return it == states().end() ? nullptr : &it->second;
        }

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            return field != value.MemberEnd() && field->value.IsString() ?
                std::string(field->value.GetString(), field->value.GetStringLength()) : std::string{};
        }

        std::filesystem::path install_of(const channel_state& state)
        {
            const auto install = state.hooks.game->install_folder();
            return install ? *install : std::filesystem::path{};
        }

        // Where an offered set stands against what this PC already has.
        std::string_view phase_for(channel_state& state, const std::string& offered)
        {
            const auto install = install_of(state);
            state.phase_install = install;
            const auto active = install.empty() ? std::string{} : game_channel::release_of(install);
            const auto newest = game_channel::release_of(game_channel::select_bundle(*state.hooks.game, state.hooks.launcher_bundle()));
            return update_notice::channel_phase(offered, newest, active, &state.latest);
        }

        // A game that follows the launcher follows its current channel: when the launcher's channel (or the
        // game's own choice) changed since the last check, that check's result is for the other channel.
        // Called with the state locked.
        void forget_other_channel(channel_state& state)
        {
            if (state.working || !state.checked_channel ||
                *state.checked_channel == game_channel::channel_for(*state.hooks.game)) return;
            state.checked_channel.reset();
            state.phase = state.phase == "offline" ? "offline" : "idle";
            state.offer.reset();
            state.latest.clear();
            state.error.clear();
            state.check_failed = state.check_note = false;
            state.needs_version.clear();
            state.needs_launcher.clear();
            state.import_error = {};
            state.download_canceled = false;
            state.missing = state.done = state.total = 0;
        }

        template <typename Body>
        bool start(channel_state& state, Body body)
        {
            state.working = true;
            state.cancel = false;
            state.download_canceled = false;
            try
            {
                if (state.worker.joinable()) state.worker.join();
                state.worker = std::jthread([&state, body = std::move(body)]
                {
                    try { body(); }
                    catch (...)
                    {
                        std::lock_guard lock(state.mutex);
                        state.phase = "error";
                        state.error = "The runtime update could not be completed.";
                    }
                    std::lock_guard lock(state.mutex);
                    state.working = false;
                });
                return true;
            }
            catch (...) { state.working = false; }
            return false;
        }

        void check(channel_state& state, const release_channel::channel selected, const bool show_failure)
        {
            const auto& game = *state.hooks.game;
            const auto version = launcher_update::running_version();
            auto result = game_channel::check(game, selected, version);
            const auto now = update_notice::now_ms();
            update_notice::entry notice{selected, result.found ? result.found->set.version : result.needs_version,
                result.needs_launcher, result.found ? game_channel::missing_bytes(game_channel::packages_root(), result.found->set) : 0, now};
            std::lock_guard lock(state.mutex);
            state.check_failed = offline_mode() || !store_notice(game.key, notice, result.found.has_value(), result.unpublished);
            state.check_note = state.check_failed && show_failure;
            if (state.check_failed)
            {
                utils::logger::write("{} update check: {}", game.key, result.error);
                return;
            }
            state.checked_channel = selected;
            state.checked_at = now;
            state.error = std::move(result.error);
            state.import_error = {};
            state.offer = std::move(result.found);
            state.needs_version = std::move(result.needs_version);
            state.needs_launcher = std::move(result.needs_launcher);
            state.done = state.total = 0;
            state.latest = state.offer ? notice.version : "";
            state.missing = notice.size;
            state.phase = state.offer ? phase_for(state, state.offer->set.version) : result.unpublished ? "unpublished" : "error";
        }

        // What the tile says about an update (docs/game-channel.md#update-notice): the last check's
        // result for the game's channel, against the runtime this PC has now. Called with the state locked.
        void add_notice(rapidjson::Document& response, const channel_state& state, const std::filesystem::path& install,
                        const std::string& active)
        {
            auto& a = response.GetAllocator();
            const auto& game = *state.hooks.game;
            const auto selected = game_channel::channel_for(game);
            const auto offline = offline_mode();
            const auto cached = load_notice(game.key);
            const auto usable = cached && cached->channel == selected ? cached : std::nullopt;
            // The player went back from this version with Restore: no notice until a newer one appears.
            const auto refused = declined_version(game.key);
            update_notice::notice found;
            if (!offline && !install.empty())
            {
                const auto newest = game_channel::release_of(game_channel::select_bundle(game, state.hooks.launcher_bundle()));
                const auto running = launcher_update::running_version();
                found = update_notice::classify(usable, {active, newest, running, refused});
                if (found.kind == "available" && state.offer && state.offer->set.version == found.version) found.size = state.missing;
            }
            const auto& kind = found.kind;
            const auto& version = found.version;
            const auto& needs = found.min_launcher;
            const auto size = found.size;
            const auto due = !install.empty() && notice_due(cached, selected);
            const auto json = [&a](const std::string& text)
            {
                return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), a);
            };
            rapidjson::Value notice(rapidjson::kObjectType);
            notice.AddMember("kind", json(kind), a);
            notice.AddMember("version", json(version), a);
            notice.AddMember("size", size, a);
            notice.AddMember("minLauncher", json(needs), a);
            notice.AddMember("declined", json(refused), a);
            notice.AddMember("due", due, a);
            notice.AddMember("checkedAt", usable ? usable->checked_at : 0, a);
            notice.AddMember("playAfter", state.checks.play_after(update_notice::now_ms(), usable), a);
            response.AddMember("update", notice, a);
        }

        void download(channel_state& state, const std::vector<std::filesystem::path>& files,
                      const std::filesystem::path& first_install)
        {
            game_channel::offer offer;
            {
                std::lock_guard lock(state.mutex);
                offer = *state.offer;
                state.phase = "downloading";
                state.done = 0;
                state.speed = 0;
                state.total = state.missing;
            }
            const auto cancelled = [&state] { return state.cancel.load(); };
            if (!files.empty())
            {
                const auto root = game_channel::packages_root();
                const auto failure = downloaded_zip::import(game_channel::download_folder(root, state.hooks.game->key),
                    downloaded_zip::assets(offer.set.packages), files, cancelled);
                if (failure != downloaded_zip::result::ok)
                {
                    std::lock_guard lock(state.mutex);
                    state.import_error = failure;
                    state.missing = game_channel::missing_bytes(root, offer.set);
                    state.phase = "available";
                    return;
                }
            }
            const auto& game = *state.hooks.game;
            auto result = game_channel::fetch(game, offer, launcher_update::running_version(),
                [&state](std::uint64_t done, std::uint64_t total, double speed)
                {
                    std::lock_guard lock(state.mutex);
                    state.done = done;
                    state.total = total;
                    state.speed = speed;
                }, cancelled, install_of(state), !files.empty());
            bool canceled;
            {
                std::lock_guard lock(state.mutex);
                canceled = state.cancel.load();
                if (!canceled && result.error.empty() && !first_install.empty()) state.phase = "installing";
            }
            if (!canceled && result.error.empty() && !first_install.empty() &&
                (!state.hooks.idle() || install_of(state) != first_install ||
                    game.inspect(first_install).state != show23::record_state::ready ||
                    !parts::stage_bundled_runtime(result.bundle, first_install, launcher_update::running_version(), game)))
                result.error = "install-failed";
            {
                std::lock_guard lock(state.mutex);
                state.download_canceled = canceled;
                if (canceled)
                {
                    state.error.clear();
                    state.missing = game_channel::missing_bytes(game_channel::packages_root(), offer.set);
                    state.phase = "available";
                    return;
                }
                state.error = result.error;
                state.missing = result.error.empty() ? 0 : state.missing;
                state.phase = result.error.empty() ? phase_for(state, offer.set.version) : "error";
            }
            if (!result.bundle.empty() && state.hooks.changed) state.hooks.changed();
        }
    }

    void register_commands(cef::cef_ui& ui, std::vector<game_hooks> games)
    {
        for (auto& hooks : games) states()[hooks.game->key].hooks = std::move(hooks);

        ui.add_command("get-game-channel", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("get", value, response);
            auto* state = find(value);
            response.SetObject();
            if (!state) return;
            auto& a = response.GetAllocator();
            const auto& game = *state->hooks.game;
            const auto install = install_of(*state);
            const auto active = install.empty() ? std::string{} : game_channel::release_of(install);
            const bool kit_access = test_kit::supported_game(game.key) && !active.empty() &&
                game.inspect(install).state == show23::record_state::ready;
            const bool kit_blocked = kit_access && !state->hooks.idle();
            const auto launcher_bundle = state->hooks.launcher_bundle();
            const auto bundled = game_channel::release_of(launcher_bundle);
            // Set up with no engine and server and no launcher bundle (staged at Play): the newest downloaded
            // set waits for the game page's install action (commands.cpp runtimeUnavailable).
            const bool first_install = !install.empty() && bundled.empty() && parts::runtime_selection_missing(install);
            const auto selected = install.empty() || first_install ? game_channel::select_bundle(game, launcher_bundle) : launcher_bundle;
            const auto cached = selected != launcher_bundle ? game_channel::release_of(selected) : std::string{};
            // Before Set up: whether the version that waits for it brings its own server (Shows 21 and 22).
            const bool waiting = active.empty() && game.service_shape && !game_channel::release_of(selected).empty();
            const bool waiting_service = waiting && parts::server_shape(parts::read_runtime(selected), game) == game.service_shape;
            const auto json = [&a](const std::string& text)
            {
                return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), a);
            };
            std::lock_guard lock(state->mutex);
            forget_other_channel(*state);
            // The same live offer may already be installed in the newly chosen folder.
            if (!state->working && state->offer && (state->phase_install != install ||
                (state->phase == "ready" && state->latest == active)))
                state->phase = phase_for(*state, state->offer->set.version);
            response.AddMember("game", rapidjson::StringRef(game.key), a);
            response.AddMember("setting", json(game_channel::channel_setting(game)), a);
            response.AddMember("channel", rapidjson::StringRef(release_channel::channel_name(game_channel::channel_for(game))), a);
            response.AddMember("installed", json(active), a);
            response.AddMember("kitAccess", kit_access, a);
            response.AddMember("kitBlocked", kit_blocked, a);
            response.AddMember("testBuild", game_channel::active_kit(install, active, game.key), a);
            response.AddMember("bundled", json(bundled), a);
            response.AddMember("cached", json(cached), a);
            response.AddMember("firstInstall", first_install, a);
            if (active.empty() && game.service_shape)
                response.AddMember("newService", waiting ? waiting_service : state->offer && state->offer->set.card_import, a);
            response.AddMember("phase", json(state->working && state->phase != "downloading" &&
                state->phase != "installing" ? "checking" : state->phase), a);
            response.AddMember("busy", state->working, a);
            response.AddMember("canceled", state->download_canceled, a);
            response.AddMember("latest", json(state->latest), a);
            response.AddMember("prerelease", release_channel::is_prerelease(state->latest), a);
            response.AddMember("missing", state->missing, a);
            response.AddMember("done", state->done, a);
            response.AddMember("total", state->total, a);
            response.AddMember("speed", state->speed, a);
            response.AddMember("error", json(state->error), a);
            response.AddMember("checkFailed", state->check_failed, a);
            response.AddMember("checkNote", state->check_note, a);
            response.AddMember("checkedAt", state->checked_at, a);
            // Structured, so that the page need not read the English error: the set needs this launcher.
            response.AddMember("needsLauncher", json(state->needs_launcher), a);
            response.AddMember("needsVersion", json(state->needs_version), a);
            add_notice(response, *state, install, active);
            if (state->offer && (state->phase == "available" || state->phase == "error"))
                downloaded_zip_commands::status(response, a, downloaded_zip::assets(state->offer->set.packages),
                    state->import_error);
        });

        ui.add_command("open-game-release", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("release", value, response);
            auto* state = find(value);
            response.SetBool(false);
            if (!state || utils::flags::has_flag("offline")) return;
            std::string tag;
            {
                std::lock_guard lock(state->mutex);
                forget_other_channel(*state);
                if (state->offer && state->offer->set.version == string(value, "version")) tag = state->offer->release.tag;
            }
            response.SetBool(downloaded_zip_commands::open_release(state->hooks.game->runtime_repo, tag));
        });

        ui.add_command("check-game-channel", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("check", value, response);
            auto* state = find(value);
            response.SetBool(false);
            if (!state) return;
            if (offline_mode())
            {
                std::lock_guard lock(state->mutex);
                if (!state->working) state->phase = "offline";
                return;
            }
            const auto reason = string(value, "reason");
            const bool play = reason == "play";
            const bool home = reason == "home";
            const bool background = value.HasMember("background") && value["background"].IsTrue();
            if ((play || home || background) && !state->hooks.idle()) return;
            if (play && !background_checks_allowed()) return;
            const auto& game = *state->hooks.game;
            const auto selected = game_channel::channel_for(game);
            const auto cached = load_notice(game.key);
            if (background && (install_of(*state).empty() || !notice_due(cached, selected))) return;
            std::lock_guard lock(state->mutex);
            if (state->working)
            {
                response.SetBool(state->phase != "downloading" && state->phase != "installing");
                return;
            }
            const auto now = update_notice::now_ms();
            if ((play && state->checks.play_after(now, cached && cached->channel == selected ? cached : std::nullopt)) ||
                (home && !state->checks.home_due(now))) return;
            forget_other_channel(*state);
            const bool show_failure = !play && !home && !background;
            const auto started = start(*state, [state, selected, show_failure]
            {
                try { check(*state, selected, show_failure); }
                catch (const std::exception& error)
                {
                    std::lock_guard lock(state->mutex);
                    state->check_failed = true;
                    state->check_note = show_failure;
                    utils::logger::write("{} update check: {}", state->hooks.game->key, error.what());
                }
            });
            if (started) state->checks.last_attempt = now;
            response.SetBool(started);
        });

        ui.add_command("game-test-kit", [](const rapidjson::Value& request, rapidjson::Document& response)
        {
            auto* state = find(request);
            response.SetBool(false);
            if (!state || !test_kit::supported_game(state->hooks.game->key)) return;
            const auto action = string(request, "action");
            const bool changes = action == "inspect" || action == "confirm";
            if (changes && !state->hooks.idle()) return;
            const auto ticket = string(request, "ticket");
            const auto install = changes ? install_of(*state) : std::filesystem::path{};
            std::lock_guard lock(state->mutex);

            if (action == "status")
            {
                response.SetObject();
                auto& a = response.GetAllocator();
                const auto add = [&](const char* name, const std::string& value)
                {
                    response.AddMember(rapidjson::StringRef(name), rapidjson::Value(value, a), a);
                };
                const bool checking = state->working && (state->kit_phase == "ordinary" || state->kit_phase == "confirm");
                add("phase", checking ? "checking" : state->kit_phase);
                add("error", state->kit_error);
                if (state->kit && state->kit_phase == "confirm")
                {
                    add("ticket", state->kit_ticket);
                    add("title", state->kit->info.title);
                    add("version", state->kit->info.version);
                    add("base", state->kit->info.base);
                }
                return;
            }
            if (action == "cancel" && state->kit && ticket == state->kit_ticket)
            {
                state->kit.reset();
                state->kit_phase.clear();
                state->kit_ticket.clear();
                response.SetBool(true);
                return;
            }
            if (state->working || install.empty() || !changes ||
                state->hooks.game->inspect(install).state != show23::record_state::ready) return;

            if (action == "inspect")
            {
                auto files = downloaded_zip_commands::selection(request);
                if (files.size() != 1) return;
                state->kit.reset();
                state->kit_ticket.clear();
                state->kit_error.clear();
                state->kit_phase = "checking";
                const bool started = start(*state, [state, install, source = std::move(files.front())]
                {
                    auto kit = std::make_unique<test_kit::package>();
                    std::string phase = "error", error;
                    try
                    {
                        const auto& game = *state->hooks.game;
                        const auto launcher = launcher_update::running_version();
                        const auto kind = kit->open(source, game.key, launcher, [&] { return state->cancel.load(); });
                        if (kind == test_kit::package::kind::ordinary) phase = "ordinary";
                        else if (kind == test_kit::package::kind::refused) error = std::move(kit->error);
                        else
                        {
                            error = parts::kit_base_error(install, kit->info.base, launcher, game);
                            if (error.empty()) phase = "confirm";
                        }
                    }
                    catch (...) { error = "Could not check this test kit."; }
                    std::lock_guard done(state->mutex);
                    if (phase == "confirm")
                    {
                        state->kit = std::move(kit);
                        state->kit_install = install;
                        state->kit_ticket = versions::request_id();
                    }
                    state->kit_phase = std::move(phase);
                    state->kit_error = std::move(error);
                });
                if (!started) state->kit_phase = "error";
                response.SetBool(started);
                return;
            }

            if (!state->kit || state->kit_phase != "confirm" || ticket != state->kit_ticket || install != state->kit_install) return;
            auto kit = std::move(state->kit);
            state->kit_ticket.clear();
            state->kit_phase = "installing";
            const bool started = start(*state, [state, install, kit = std::move(kit)]
            {
                std::string error;
                try
                {
                    error = game_channel::install_kit(*kit, *state->hooks.game, install, launcher_update::running_version(),
                                                      [&] { return state->cancel.load(); });
                    if (error.empty()) state->hooks.changed();
                }
                catch (...) { error = "Could not install this test kit."; }
                std::lock_guard done(state->mutex);
                state->kit_phase = error.empty() ? "installed" : "error";
                state->kit_error = std::move(error);
            });
            if (!started) state->kit_phase = "error";
            response.SetBool(started);
        });

        ui.add_command("download-game-channel", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("download", value, response);
            auto* state = find(value);
            if (!state || utils::flags::has_flag("offline") || !state->hooks.idle())
            {
                response.SetBool(false);
                return;
            }
            std::filesystem::path first_install;
            if (value.HasMember("activate") && value["activate"].IsTrue())
            {
                first_install = install_of(*state);
                if (first_install.empty() || state->hooks.game->inspect(first_install).state != show23::record_state::ready ||
                    !parts::runtime_selection_missing(first_install))
                {
                    response.SetBool(false);
                    return;
                }
            }
            std::lock_guard lock(state->mutex);
            forget_other_channel(*state);
            auto files = downloaded_zip_commands::selection(value);
            const auto offered = state->phase == "available" || state->phase == "error" ||
                (!first_install.empty() && state->phase == "up-to-date");
            if (state->working || !offered || !state->offer ||
                (downloaded_zip_commands::manual(value) && files.empty()) ||
                state->offer->set.version != string(value, "version"))
            {
                response.SetBool(false);
                return;
            }
            state->phase = "downloading";
            state->error.clear();
            state->import_error = {};
            response.SetBool(start(*state, [state, files = std::move(files), first_install = std::move(first_install)]
            {
                download(*state, files, first_install);
            }));
        });

        ui.add_command("cancel-game-channel", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("cancel", value, response);
            auto* state = find(value);
            response.SetBool(false);
            if (!state) return;
            std::lock_guard lock(state->mutex);
            if (!state->working || state->phase != "downloading") return;
            state->cancel = true;
            response.SetBool(true);
        });

        ui.add_command("set-game-channel", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            if (string(value, "game") == "show26") return show26_preview::channel_command("set", value, response);
            auto* state = find(value);
            const auto channel = string(value, "channel");
            if (!state)
            {
                response.SetBool(false);
                return;
            }
            std::lock_guard lock(state->mutex);
            if (state->working || !game_channel::set_channel_setting(*state->hooks.game, channel))
            {
                response.SetBool(false);
                return;
            }
            // An earlier check was for the other channel.
            state->phase = "idle";
            state->offer.reset();
            state->latest.clear();
            state->error.clear();
            state->needs_version.clear();
            state->needs_launcher.clear();
            state->download_canceled = false;
            state->import_error = {};
            state->missing = 0;
            response.SetBool(true);
        });
    }

    bool busy(std::string_view game)
    {
        const auto it = states().find(game);
        if (it == states().end()) return false;
        std::lock_guard lock(it->second.mutex);
        return it->second.working && (it->second.phase == "downloading" || it->second.phase == "installing");
    }

    void stop_workers()
    {
        for (auto& [key, state] : states())
        {
            state.cancel = true;
            if (state.worker.joinable()) state.worker.join();
        }
    }

    bool background_checks_allowed()
    {
        if (!utils::test_instance::active()) return true;
        char flag[4]{};
        std::size_t length{};
        return !getenv_s(&length, flag, "LAUNCHER_FIXTURE_UPDATE_NOTICE") && length == 2 && flag[0] == '1';
    }

    bool offline_mode()
    {
        return utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true";
    }

    std::optional<update_notice::entry> load_notice(const std::string_view game)
    {
        const auto stored = utils::properties::load(update_notice::key(game));
        return stored ? update_notice::parse(*stored) : std::nullopt;
    }

    bool notice_due(const std::optional<update_notice::entry>& cached, const release_channel::channel selected)
    {
        return !offline_mode() && background_checks_allowed() && update_notice::should_check(cached, selected,
            update_notice::now_ms(), false, false, launcher_update::running_version());
    }

    void record_runtime_change(const std::string_view game, const bool restored, const std::string_view left)
    {
        utils::properties::store(update_notice::declined_key(game),
            restored && parts::is_version(left) ? std::string(left) : std::string{});
        const auto found = states().find(game);
        if (found == states().end()) return;
        auto& state = found->second;
        std::lock_guard lock(state.mutex);
        // The switch has committed. Keep a newer offer, download, or error as it was.
        if (state.offer && (state.phase == "ready" || state.phase == "up-to-date"))
        {
            state.phase = phase_for(state, state.offer->set.version);
            if (state.phase == "available" && state.offer)
                state.missing = game_channel::missing_bytes(game_channel::packages_root(), state.offer->set);
        }
    }

    std::string declined_version(const std::string_view game)
    {
        return utils::properties::load(update_notice::declined_key(game)).value_or("");
    }

    bool store_notice(const std::string_view game, const update_notice::entry& value, const bool has_offer, const bool unpublished)
    {
        const auto replacement = update_notice::cache_write(value, has_offer, unpublished);
        if (!replacement) return false;
        utils::properties::store(update_notice::key(game), *replacement);
        return true;
    }
}
