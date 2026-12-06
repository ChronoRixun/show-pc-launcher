#include "std_include.hpp"
#include "game_channel_commands.hpp"
#include "downloaded_zip_commands.hpp"
#include "show26_preview.hpp"
#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "show23/game_record.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"

#include <utils/flags.hpp>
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
            std::optional<game_channel::offer> offer;
            // The newest set needs a newer launcher: its version and min_launcher.
            std::string needs_version, needs_launcher;
            downloaded_zip::result import_error{};
            // The channel the last check asked; a check result is only for that channel.
            std::optional<release_channel::channel> checked_channel;
            bool working{};
            bool download_canceled{};
            std::atomic_bool cancel{};
            std::jthread worker;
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
        std::string phase_for(const channel_state& state, const std::string& offered)
        {
            const auto install = install_of(state);
            const auto active = install.empty() ? std::string{} : game_channel::release_of(install);
            const auto newest = game_channel::release_of(game_channel::select_bundle(*state.hooks.game, state.hooks.launcher_bundle()));
            if (newest.empty() || release_channel::compare(offered, newest) > 0) return "available";
            if (!active.empty() && release_channel::compare(newest, active) > 0) return "ready";
            return "up-to-date";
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

        void check(channel_state& state)
        {
            const auto& game = *state.hooks.game;
            const auto version = launcher_update::running_version();
            const auto selected = game_channel::channel_for(game);
            auto result = game_channel::check(game, selected, version);
            const auto now = update_notice::now_ms();
            update_notice::entry notice{selected, {}, {}, 0, now};
            bool remember;
            {
                std::lock_guard lock(state.mutex);
                state.checked_channel = selected;
                state.checked_at = now;
                state.error = result.error;
                state.import_error = {};
                state.offer = std::move(result.found);
                state.needs_version = std::move(result.needs_version);
                state.needs_launcher = std::move(result.needs_launcher);
                state.done = state.total = 0;
                if (!state.offer)
                {
                    state.latest.clear();
                    state.missing = 0;
                    state.phase = utils::flags::has_flag("offline") ? "offline" : result.unpublished ? "unpublished" : "error";
                    notice.version = state.needs_version;
                    notice.needs_launcher = state.needs_launcher;
                    // A network or rate-limit error leaves no entry: no notice, and the next start asks again.
                    remember = result.unpublished || !state.needs_launcher.empty();
                }
                else
                {
                    state.latest = state.offer->set.version;
                    state.missing = game_channel::missing_bytes(game_channel::packages_root(), state.offer->set);
                    state.phase = phase_for(state, state.latest);
                    notice.version = state.latest;
                    notice.size = state.missing;
                    remember = true;
                }
            }
            store_notice(game.key, remember, notice);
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
            // A set that needed a newer launcher is asked for again once the launcher has been updated.
            const auto outgrown = usable && !usable->needs_launcher.empty() &&
                !update_notice::needs_newer_launcher(*usable, launcher_update::running_version());
            std::string kind, version, needs;
            std::uint64_t size{};
            if (!offline && !install.empty() && !active.empty())
            {
                const auto newest = game_channel::release_of(game_channel::select_bundle(game, state.hooks.launcher_bundle()));
                if (usable && !outgrown && usable->needs_launcher.empty() && !usable->version.empty() &&
                    (newest.empty() || release_channel::compare(usable->version, newest) > 0))
                {
                    kind = "available";
                    version = usable->version;
                    size = state.offer && state.offer->set.version == version ? state.missing : usable->size;
                }
                else if (!newest.empty() && release_channel::compare(newest, active) > 0)
                {
                    kind = "ready";
                    version = newest;
                }
                else if (usable && !outgrown && !usable->needs_launcher.empty() &&
                         (newest.empty() || release_channel::compare(usable->version, newest) > 0))
                {
                    kind = "needsLauncher";
                    version = usable->version;
                    needs = usable->needs_launcher;
                }
            }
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
            notice.AddMember("due", due, a);
            notice.AddMember("checkedAt", usable ? usable->checked_at : 0, a);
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
                    !parts::stage_bundled_runtime(result.bundle, first_install, launcher_update::running_version(),
                        {game.server_files, game.server_script})))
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
            const auto launcher_bundle = state->hooks.launcher_bundle();
            const auto bundled = game_channel::release_of(launcher_bundle);
            const auto selected = install.empty() ? game_channel::select_bundle(game, launcher_bundle) : launcher_bundle;
            const auto cached = selected != launcher_bundle ? game_channel::release_of(selected) : std::string{};
            const auto json = [&a](const std::string& text)
            {
                return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), a);
            };
            std::lock_guard lock(state->mutex);
            forget_other_channel(*state);
            response.AddMember("game", rapidjson::StringRef(game.key), a);
            response.AddMember("setting", json(game_channel::channel_setting(game)), a);
            response.AddMember("channel", rapidjson::StringRef(release_channel::channel_name(game_channel::channel_for(game))), a);
            response.AddMember("installed", json(active), a);
            response.AddMember("bundled", json(bundled), a);
            response.AddMember("cached", json(cached), a);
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
            if (!state || utils::flags::has_flag("offline"))
            {
                if (state)
                {
                    std::lock_guard lock(state->mutex);
                    state->phase = "offline";
                }
                response.SetBool(false);
                return;
            }
            // The start-up check: only when the last result is missing, for another channel or 6 hours old.
            if (value.HasMember("background") && value["background"].IsTrue() && (install_of(*state).empty() ||
                !notice_due(load_notice(state->hooks.game->key), game_channel::channel_for(*state->hooks.game))))
            {
                response.SetBool(false);
                return;
            }
            std::lock_guard lock(state->mutex);
            if (state->working)
            {
                response.SetBool(true);
                return;
            }
            state->phase = "checking";
            response.SetBool(start(*state, [state] { check(*state); }));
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

    void store_notice(const std::string_view game, const bool remember, const update_notice::entry& value)
    {
        utils::properties::store(update_notice::key(game), remember ? update_notice::serialize(value) : std::string{});
    }
}
