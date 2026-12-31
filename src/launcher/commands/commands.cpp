#include "std_include.hpp"
#include "downloaded_zip_commands.hpp"
#include "versioned_start.hpp"
#include "commands.hpp"
#include "project.hpp"
#include "game_channel_commands.hpp"
#include "outside_commands.hpp"
#include "game_status.hpp"
#include "show26_preview.hpp"
#include "match_commands.hpp"
#include "migration_commands.hpp"
#include "migration/import.hpp"
#include "games/show23/fingerprint.hpp"
#include "games/show26.hpp"
#include "games/own_cover.hpp"
#include "games/start_over.hpp"
#include "games/show24/faces.hpp"
#include "games/show24/online.hpp"
#include "games/show24/originals.hpp"
#include "mods/game_mods.hpp"
#include <utils/logger.hpp>
#include <utils/named_mutex.hpp>
#include "pvp/friend_match.hpp"
#include "mod_commands.hpp"
#include "roster_commands.hpp"
#include "support_commands.hpp"
#include "ui_commands.hpp"
#include "cef/cef_ui.hpp"
#include "presence/presence.hpp"
#include "show23/setup_run.hpp"
#include "show23/play_session.hpp"
#include "games/show20/show20.hpp"
#include "show23/card_import.hpp"
#include "show23/input_paths.hpp"
#include "show23/server_paths.hpp"
#include "show23/player_name.hpp"
#include "show23/profile_settings.hpp"
#include "show23/shortcuts.hpp"
#include "show23/unpacker.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/part_store.hpp"
#include "updater/release_source.hpp"

#include <utils/flags.hpp>
#include <utils/cryptography.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <versions/records.hpp>
#include <shellapi.h>
#include <chrono>
#include <map>
#include <thread>

namespace commands
{
    namespace
    {
        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            if (field == value.MemberEnd() || !field->value.IsString()) return {};
            return {field->value.GetString(), field->value.GetStringLength()};
        }

        rapidjson::Value json(const std::string& text, rapidjson::Document::AllocatorType& allocator)
        {
            return rapidjson::Value(text.data(), static_cast<rapidjson::SizeType>(text.size()), allocator);
        }

        void result(rapidjson::Document& response, const std::string& message)
        {
            response.SetObject();
            response.AddMember("message", json(message, response.GetAllocator()), response.GetAllocator());
        }

        struct task
        {
            std::mutex mutex;
            bool busy{};
            std::string message;
            std::vector<show23::finding> findings;
        };
        // The commands of one game tile. Show 23 keeps the names it had before there were tiles.
        struct command_names
        {
            const char *status, *setup, *setup_status, *cancel_setup, *play, *play_status, *stop_play,
                *verify, *verify_status, *repair, *change_runtime, *runtime_status;
        };
        constexpr command_names show23_commands{"get-show23", "setup-show23", "get-setup-inputs", "cancel-setup",
            "play-show23", "get-play", "stop-play", "verify-show23", "get-verify", "repair-runtime", "change-runtime",
            "get-runtime-repair"};
        constexpr command_names show24_commands{"get-show24", "setup-show24", "get-show24-setup",
            "cancel-show24-setup", "play-show24", "get-show24-play", "stop-show24-play", "verify-show24",
            "get-show24-verify", "repair-show24-runtime", "change-show24-runtime", "get-show24-runtime-repair"};
        constexpr command_names show20_commands{"get-show20", "setup-show20", "get-show20-setup",
            "cancel-show20-setup", "play-show20", "get-show20-play", "stop-show20-play", "verify-show20",
            "get-show20-verify", "repair-show20-runtime", "change-show20-runtime", "get-show20-runtime-repair"};
        constexpr command_names show21_commands{"get-show21", "setup-show21", "get-show21-setup",
            "cancel-show21-setup", "play-show21", "get-show21-play", "stop-show21-play", "verify-show21",
            "get-show21-verify", "repair-show21-runtime", "change-show21-runtime", "get-show21-runtime-repair"};
        constexpr command_names show22_commands{"get-show22", "setup-show22", "get-show22-setup",
            "cancel-show22-setup", "play-show22", "get-show22-play", "stop-show22-play", "verify-show22",
            "get-show22-verify", "repair-show22-runtime", "change-show22-runtime", "get-show22-runtime-repair"};
        constexpr command_names show24intl_commands{"get-show24intl", "setup-show24intl", "get-show24intl-setup",
            "cancel-show24intl-setup", "play-show24intl", "get-show24intl-play", "stop-show24intl-play", "verify-show24intl",
            "get-show24intl-verify", "repair-show24intl-runtime", "change-show24intl-runtime", "get-show24intl-runtime-repair"};
        constexpr command_names fixture_commands{"get-fixture", "setup-fixture", "get-fixture-setup",
            "cancel-fixture-setup", "play-fixture", "get-fixture-play", "stop-fixture-play", "verify-fixture",
            "get-fixture-verify", "repair-fixture-runtime", "change-fixture-runtime", "get-fixture-runtime-repair"};

        std::atomic_bool shutting_down{};
        // The player closed the launcher again while a server was saving: stop it now.
        std::atomic_bool cut_stops{};

        std::filesystem::path card_request_file(const games::game_descriptor& game)
        {
            return utils::properties::get_appdata_path() / "user" / (std::string(game.key) + "-card-download");
        }

        struct game_session
        {
            explicit game_session(const games::game_descriptor& game) : descriptor(game),
                card_request(game.card_import ? versions::read_record(card_request_file(game), 128 * 1024) : "") {}
            const games::game_descriptor& descriptor;
            const command_names& names() const
            {
                return &descriptor == &games::show23 ? show23_commands :
                    &descriptor == &games::show24 ? show24_commands :
                    &descriptor == &games::show20 ? show20_commands :
                    &descriptor == &games::show21 ? show21_commands :
                    &descriptor == &games::show22 ? show22_commands :
                    &descriptor == &games::show24intl ? show24intl_commands : fixture_commands;
            }

            task verify;
            std::jthread verify_worker;
            bool setup_busy{};
            std::atomic_bool setup_canceled{};
            show23::setup_report setup_result;
            std::jthread setup_worker;
            std::atomic<show23::play_phase> play_status{show23::play_phase::idle};
            std::atomic_bool play_stop{};
            // The last Play's server did not finish within its stop wait and was stopped.
            std::atomic_bool server_stop_timed_out{};
            // For the play status (no UI): how the last Play's server ended and its stop file. Under verify.mutex.
            bool server_ended{};
            std::optional<DWORD> server_exit_code;
            std::string server_stop_file;
            // Why this Play went offline (onlineName, onlineExit, ...). Under verify.mutex.
            std::string online_notice;
            show24::online::match_poller online_match;
            show23::fs::path active_versus_result;
            show23::play_result last_play;
            std::vector<game_mods::skipped_pack> skipped_mods;
            std::size_t edition_menus_skipped{};
            std::jthread play_worker;
            cef::cef_ui* play_ui{};
            bool match_reserved{};

            bool runtime_worker_busy{};
            std::optional<show23::fs::path> runtime_target;
            parts::runtime_check runtime_status;
            release_channel::channel runtime_channel{};
            bool repair_busy{}, repair_success{};
            std::string repair_error;
            std::jthread runtime_worker;
            bool originals_busy{};
            std::atomic_bool originals_cancel{};
            show23::fs::path originals_runtime, originals_base;
            std::string originals_marker;
            const char* originals_state = "notChecked";
            std::optional<show24::originals::report> originals_report;
            show24::originals::progress originals_progress;
            std::jthread originals_worker;

            std::atomic_bool importing_cards{};
            std::atomic_bool cancel_cards{};
            show23::card_download_request card_request;
            bool card_record_dirty{};
            show23::card_step card_step_{};
            show23::card_status_cache card_statuses;
            show23::card_progress card_progress;
            show23::card_progress ratings_progress;
            show23::card_import_result card_result{};
            std::optional<show23::fs::path> card_target;
            std::jthread card_worker;
            start_over::result reset{"idle"};
            std::jthread reset_worker;

            bool reset_busy();
            void start_reset(rapidjson::Document& response);

            bool cards_supported(const std::optional<show23::fs::path>& install) const;
            const char* card_import_block(const std::optional<show23::fs::path>& install);
            bool save_card_request(const show23::card_download_request& request) const;
            void sync_card_install(const std::optional<show23::fs::path>& install);
            void resume_cards_if_ready(const std::optional<show23::fs::path>& install);
            bool launch_card_worker(const show23::fs::path& install);
            void get_cards(rapidjson::Document& response);
            void start_cards(rapidjson::Document& response);
            void cancel_card_import(rapidjson::Document& response);
            bool set_unlock_all_cards(bool enabled);
            void register_game(cef::cef_ui& ui);
            void write_tile(rapidjson::Value& tile, rapidjson::Document::AllocatorType& allocator);
            void verify_runtime_for(const show23::fs::path& install);
            bool start_originals(const show23::fs::path& install, const show23::fs::path& base,
                                 const parts::installed_runtime& runtime, bool again, const show23::fs::path& source = {},
                                 bool download_finished = false);
            void write_originals(rapidjson::Document& response, const show23::fs::path& base,
                                 const parts::installed_runtime& runtime);
            bool start_runtime_change(std::optional<parts::runtime_change> action, std::string target);
            bool play_active() const;
            bool playing_online() const;
            // Starts Play, or names why not (a play.busy... key of the page) in refused.
            bool start_play(const std::string& requested_name, std::optional<show23::versus_launch> versus,
                            const char** refused = nullptr);
            const char* pause_cards_for_match();
            void end_match();
            void resume_after_play_or_match();
            const char* versus_block();
            // Show 23 only: the show23-pc launcher shares the install and is running, or an import is.
            const char* shared_install_block() const;
            bool restart(std::string& error);
            void stop_workers();
        };

        auto& sessions()
        {
            static auto games_by_key = []
            {
                std::map<std::string_view, game_session> entries;
                entries.try_emplace(games::show23.key, games::show23);
                if (games::show24_listed()) entries.try_emplace(games::show24.key, games::show24);
                if (games::show20_listed()) entries.try_emplace(games::show20.key, games::show20);
                if (games::show21_listed()) entries.try_emplace(games::show21.key, games::show21);
                if (games::show22_listed()) entries.try_emplace(games::show22.key, games::show22);
                if (games::show24intl_listed()) entries.try_emplace(games::show24intl.key, games::show24intl);
#ifdef LAUNCHER_UPDATE_FIXTURE
                if (utils::test_instance::active()) entries.try_emplace(games::fixture.key, games::fixture);
#endif
                return entries;
            }();
            return games_by_key;
        }

        std::string saved_folder(const char* key)
        {
            return utils::properties::load(std::string(key) + "-install").value_or("");
        }

        void remember_launcher_folder()
        {
            namespace settings = utils::properties;
            if (!settings::is_portable() || utils::test_instance::active()) return;
            const auto root = settings::get_appdata_path();
            const auto stamp = migration::root_stamp(root);
            const auto saved = settings::load("launcher-folder").value_or("");
            if (stamp.empty() || stamp == saved) return;
            const auto old = migration::moved_from(saved, stamp);
            if (old.empty())
            {
                settings::store("launcher-folder", stamp);
                return;
            }
            const auto notice = [&](const char* key)
            {
                const auto install = utils::string::utf8_to_path(saved_folder(key));
                return migration::moved_install(old, root.parent_path(), install);
            };
            settings::store_many({{"launcher-folder", stamp}, {"show20-moved", notice("show20")},
                {"show21-moved", notice("show21")}, {"show22-moved", notice("show22")},
                {"show23-moved", notice("show23")}, {"show24-moved", notice("show24")},
                {"show24intl-moved", notice("show24intl")}});
        }

        std::string move_notice(const char* key, const std::string& folder)
        {
            if (folder.empty() || !utils::properties::is_portable() || utils::test_instance::active()) return {};
            const auto pending = utils::properties::load(std::string(key) + "-moved").value_or("");
            return pending.starts_with(folder + "\n") ? pending.substr(folder.size()) : "";
        }

        std::optional<migration::install_choice> selectable_install(const show23::fs::path& path,
            const show23::fs::path& previous, const games::game_descriptor& game)
        {
            namespace paths = show23::input_paths;
            const auto target = paths::inspect(path);
            if (target.error != paths::path_error::none || paths::contains(utils::properties::get_appdata_path(), target.path))
                return std::nullopt;
            if (&game == &games::show24 || &game == &games::show24intl)
            {
                if (const auto other = (&game == &games::show24 ? games::show24intl : games::show24).install_folder())
                {
                    const auto root = paths::inspect(*other, true);
                    if (root.error != paths::path_error::none || paths::contains(root.path, target.path) ||
                        paths::contains(target.path, root.path)) return std::nullopt;
                }
            }
            return migration::complete_install(path, game, launcher_update::running_version(), previous);
        }

        void write_external_folder(rapidjson::Document& response, const games::game_descriptor& game,
            const std::optional<show23::fs::path>& install, show23::record_state state)
        {
            if (!utils::properties::is_portable() || response.HasMember("movedFolder")) return;
            // International Classic can reject a saved install when its drive is missing.
            const auto path = install ? *install : utils::string::utf8_to_path(saved_folder(game.key));
            if (!show23::is_local_path(path) || !migration::outside_launcher(
                utils::properties::get_appdata_path().parent_path(), path)) return;
            if (state == show23::record_state::absent)
            {
                const auto current = show23::input_paths::inspect(path);
                if (current.error != show23::input_paths::path_error::missing && current.windows_error != ERROR_INVALID_DRIVE)
                    return;
            }
            auto& a = response.GetAllocator();
            response.AddMember("externalFolder", json(utils::string::path_to_utf8(path), a), a);
        }

        void write_move_notice(rapidjson::Document& response, const games::game_descriptor& game)
        {
            const auto folder = saved_folder(game.key);
            const auto notice = move_notice(game.key, folder);
            if (notice.empty()) return;
            auto& a = response.GetAllocator();
            const auto path = show23::move_path(utils::string::utf8_to_path(folder));
            response.AddMember("movedFolder", json(folder, a), a);
            const auto current = show23::input_paths::inspect(path);
            response.AddMember("folderMissing", current.error == show23::input_paths::path_error::missing ||
                current.windows_error == ERROR_INVALID_DRIVE, a);
            const auto candidate = notice.substr(1);
            if (!candidate.empty() && selectable_install(show23::move_path(utils::string::utf8_to_path(candidate)), path, game))
                response.AddMember("localFolder", json(candidate, a), a);
        }

        void choose_install(const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetString(rapidjson::StringRef("busy"));
            const auto key = string(value, "game");
            const auto folder = string(value, "folder");
            const auto it = sessions().find(key);
            if (it == sessions().end() || saved_folder(key.c_str()) != folder || move_notice(key.c_str(), folder).empty()) return;
            if (!value.HasMember("chosen") || !value["chosen"].IsString()) return;
            if (outside_commands::busy() || show26_preview::busy()) return;
            for (auto& [name, session] : sessions())
            {
                std::lock_guard lock(session.verify.mutex);
                if (session.reset_busy() || session.originals_busy) return;
            }
            auto& session = it->second;
            std::unique_lock lock(session.verify.mutex);
            const auto chosen = string(value, "chosen");
            const auto apply_choice = [&session, key, folder, chosen](std::unique_lock<std::mutex>& guard) -> const char*
            {
                const auto path = show23::move_path(utils::string::utf8_to_path(chosen));
                const auto previous = show23::move_path(utils::string::utf8_to_path(folder));
                utils::named_mutex setup(session.descriptor.setup_mutex);
                std::unique_lock setup_lock(setup, std::defer_lock);
                if (shutting_down || parts::runtime_in_use(previous) ||
                    !show23::input_paths::replaceable(utils::properties::get_appdata_path() / "user" / "properties.json")) return "busy";
                if (!chosen.empty())
                {
                    if (session.descriptor.setup_packages && !setup_lock.try_lock()) return "busy";
                    const auto choice = selectable_install(path, previous, session.descriptor);
                    if (!choice) return "invalid";
                    if (parts::runtime_in_use(path) || shutting_down) return "busy";
                    const auto result = choice->apply(session.descriptor, [] { return shutting_down.load(); });
                    if (result != migration::install_choice::result::ok)
                        return result == migration::install_choice::result::invalid ? "invalid" : "busy";
                }
                if (!guard.owns_lock()) guard.lock();
                const auto selected = chosen.empty() ? folder : utils::string::path_to_utf8(path);
                if (!utils::properties::store_many({{key + "-install", selected}, {key + "-moved", ""}})) return "busy";
                if (!chosen.empty())
                {
                    session.runtime_target.reset();
                    session.sync_card_install(session.descriptor.install_folder());
                }
                return "ok";
            };
            if (chosen.empty() || !session.descriptor.setup_packages)
            {
                response.SetString(rapidjson::StringRef(apply_choice(lock)));
                return;
            }
            // Acquire and release the setup mutex on the worker. Verify Files already gates Play and Close.
            auto& verification = session.verify;
            verification.busy = true;
            verification.message.clear();
            verification.findings.clear();
            try
            {
                session.verify_worker = std::jthread([&verification, apply_choice]
                {
                    std::unique_lock finish(verification.mutex, std::defer_lock);
                    const char* outcome = "busy";
                    try { outcome = apply_choice(finish); } catch (...) {}
                    if (!finish.owns_lock()) finish.lock();
                    verification.message = outcome;
                    verification.busy = false;
                });
                response.SetString(rapidjson::StringRef("verifying"));
            }
            catch (...) { verification.busy = false; }
        }

        const char* game_session::shared_install_block() const
        {
            if (&descriptor != &games::show23) return nullptr;
            if (migration_commands::active()) return "importing";
            return migration::old_launcher_running() ? "oldLauncher" : nullptr;
        }

        game_session* cards_session(const rapidjson::Value& request)
        {
            const auto game = string(request, "game");
            if (game.empty() && request.IsObject() && request.HasMember("game")) return nullptr;
            const auto it = sessions().find(game.empty() ? games::show23.key : std::string_view(game));
            return it != sessions().end() && it->second.descriptor.card_import ? &it->second : nullptr;
        }

        bool game_session::cards_supported(const std::optional<show23::fs::path>& install) const
        {
            return descriptor.server_files.minimum_card_server.empty() ||
                (install && show23::cards_available(parts::read_runtime(*install), descriptor));
        }

        const char* game_session::card_import_block(const std::optional<show23::fs::path>& install)
        {
            if (shutting_down || !versioned_start::unlocked()) return "busy";
            if (utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true")
                return "offline";
            if (const auto blocked = shared_install_block()) return blocked;
            if (play_active() || match_reserved) return "playing";
            if (setup_busy || verify.busy || runtime_worker_busy || game_channel_commands::busy(descriptor.key)) return "busy";
            if (!install || descriptor.inspect(*install).state != show23::record_state::ready) return "setup";
            if (runtime_target != install || !runtime_status.ready) return "runtime";
            return nullptr;
        }

        bool game_session::save_card_request(const show23::card_download_request& request) const
        {
            try
            {
                const auto path = card_request_file(descriptor);
                const auto parent = show23::input_paths::ensure_directory(path.parent_path());
                return show23::input_paths::atomically_write(parent, path.filename(), request.record());
            }
            catch (...) { return false; }
        }

        void game_session::sync_card_install(const std::optional<show23::fs::path>& install)
        {
            if (card_request.forget_other_install(install)) card_record_dirty = true;
            if (card_record_dirty && save_card_request(card_request))
            {
                card_record_dirty = false;
                if (card_result.status && std::string_view(card_result.status) == "saveCompletion")
                    card_result.status = "complete";
            }
        }

        // Called with verify.mutex held. Runtime inspection may still be running when the UI first
        // asks for status, so spend the resume attempt only when the usual download checks pass.
        void game_session::resume_cards_if_ready(const std::optional<show23::fs::path>& install)
        {
            sync_card_install(install);
            if (!card_request.resume_pending() ||
                !card_request.take_resume(importing_cards || card_import_block(install) || !cards_supported(install))) return;
            if (!launch_card_worker(*install)) card_result = {"launch"};
        }

        bool game_session::set_unlock_all_cards(const bool enabled)
        {
            const auto install = descriptor.install_folder();
            if (!install || !descriptor.unlock_all_cards) return false;
            if (&descriptor == &games::show23)
                return show23::write_unlock_all_cards(*install, enabled);

            std::lock_guard lock(verify.mutex);
            if (play_active() || setup_busy || runtime_worker_busy || importing_cards) return false;
            const parts::runtime_lease lease(*install, true, "change all-cards setting");
            if (!lease || !cards_supported(install)) return false;
            const show23::activity_lock activity(show23::activity::manual, {}, descriptor);
            return activity && (enabled ? show23::write_unlock_all_cards(*install, true) :
                show23::remove_unlock_all_cards(*install));
        }

        void game_session::get_cards(rapidjson::Document& response)
        {
            const auto install = descriptor.install_folder();
            std::lock_guard lock(verify.mutex);
            resume_cards_if_ready(install);
            response.SetObject();
            auto& a = response.GetAllocator();
            const bool supported = cards_supported(install);
            response.AddMember("supported", supported, a);
            if (!supported)
            {
                response.AddMember("blocked", rapidjson::StringRef("unsupported"), a);
                return;
            }
            const auto running = importing_cards && card_target == install ? std::optional(card_step_) : std::nullopt;
            const auto latest = install ? card_statuses.cards(*install, descriptor, running) : std::nullopt;
            response.AddMember("busy", importing_cards.load(), a);
            response.AddMember("paused", card_request.paused(), a);
            response.AddMember("wanted", card_request.wanted(), a);
            response.AddMember("resuming", card_request.resume_pending() && !card_request.paused() && runtime_worker_busy, a);
            response.AddMember("canceling", importing_cards.load() && cancel_cards.load() && !card_request.paused(), a);
            const bool ratings = install && &descriptor == &games::show20 &&
                parts::supports_ratings_import(parts::read_runtime(*install));
            if (ratings)
            {
                response.AddMember("ratings", true, a);
                response.AddMember("ratingsReady", card_statuses.ratings(*install, running), a);
            }
            if (const auto blocked = card_import_block(install))
                response.AddMember("blocked", rapidjson::StringRef(blocked), a);
            if (latest)
            {
                response.AddMember("cards", latest->cards, a);
                response.AddMember("date", json(latest->date, a), a);
                if (!latest->finished.empty()) response.AddMember("finished", json(latest->finished, a), a);
                if (latest->missing_pictures && descriptor.card_pictures) response.AddMember("missingPictures", latest->missing_pictures, a);
            }
            // Without the 1.21 update most card pictures are not in the game files: the first import
            // downloads thousands of them.
            if (install && &descriptor == &games::show23)
            {
                const auto game = descriptor.inspect(*install);
                if (game.state == show23::record_state::ready && game.record)
                    response.AddMember("gameUpdate", game.record->update.has_value(), a);
            }
            if (card_target != install) return;
            response.AddMember("page", card_progress.page, a);
            response.AddMember("total", card_progress.total, a);
            if (card_progress.reused_pages) response.AddMember("reusedPages", card_progress.reused_pages, a);
            if (card_progress.eta_seconds) response.AddMember("etaSeconds", *card_progress.eta_seconds, a);
            if (ratings)
            {
                response.AddMember("step", rapidjson::StringRef(card_step_ == show23::card_step::ratings ? "ratings" : "cards"), a);
                response.AddMember("ratingsPage", ratings_progress.page, a);
                response.AddMember("ratingsTotal", ratings_progress.total, a);
                if (ratings_progress.reused_pages) response.AddMember("ratingsReusedPages", ratings_progress.reused_pages, a);
                if (ratings_progress.eta_seconds) response.AddMember("ratingsEtaSeconds", *ratings_progress.eta_seconds, a);
            }
            if (card_progress.counted)
            {
                response.AddMember("pictures", card_progress.pictures, a);
                response.AddMember("pictureTotal", card_progress.picture_total, a);
            }
            if (card_result.status && !card_request.paused()) response.AddMember("result", rapidjson::StringRef(card_result.status), a);
            if (!card_result.log.empty()) response.AddMember("log", json(utils::string::path_to_utf8(card_result.log), a), a);
        }

        void game_session::start_cards(rapidjson::Document& response)
        {
            std::lock_guard lock(verify.mutex);
            const auto install = descriptor.install_folder();
            sync_card_install(install);
            if (importing_cards)
            {
                response.SetString(rapidjson::StringRef("busy"));
                return;
            }
            if (!cards_supported(install))
            {
                response.SetString(rapidjson::StringRef("unsupported"));
                return;
            }
            if (const auto blocked = card_import_block(install))
            {
                response.SetString(rapidjson::StringRef(blocked));
                return;
            }
            if (!card_request.wanted())
            {
                auto pending = card_request;
                pending.begin(*install);
                if (!save_card_request(pending))
                {
                    response.SetString(rapidjson::StringRef("launch"));
                    return;
                }
                card_request = std::move(pending);
                card_record_dirty = false;
            }
            card_request.take_resume(false);
            response.SetString(rapidjson::StringRef(launch_card_worker(*install) ? "started" : "launch"));
        }

        bool game_session::launch_card_worker(const show23::fs::path& install)
        {
            using enum show23::card_step;
            cancel_cards = false;
            importing_cards = true;
            card_step_ = card_request.step();
            if (card_target != install || card_step_ == cards) card_progress = {};
            ratings_progress = {};
            card_target = install;
            card_result = {};
            try
            {
                card_worker = std::jthread([this, install, step = card_step_]() mutable
                {
                    show23::card_import_result outcome{"runtime"};
                    try
                    {
                        const auto canceled = [this] { return cancel_cards.load() || shutting_down.load(); };
                        const parts::runtime_lease lease(install, false, "card import", canceled);
                        const auto runtime = lease ? parts::read_runtime(install) : parts::installed_runtime{};
                        std::string message;
                        if (parts::verify_card_import_runtime(runtime, launcher_update::running_version(), message, descriptor, canceled))
                        {
                            const bool has_ratings = &descriptor == &games::show20 && parts::supports_ratings_import(runtime);
                            const auto server = parts::component_folder(runtime, parts::id::server);
                            // A rollback to a runtime without ratings leaves only the already completed cards.
                            if (step == ratings && !has_ratings) outcome = {"complete"};
                            else for (;;)
                            {
                                outcome = show23::import_cards(install, server, canceled, [this, step](const auto& next)
                                {
                                    std::lock_guard lock(verify.mutex);
                                    (step == cards ? card_progress : ratings_progress) = next;
                                }, *parts::server_shape(runtime, descriptor), step); // never null: verified above
                                if (step == ratings || !has_ratings || std::string_view(outcome.status) != "complete") break;
                                std::lock_guard lock(verify.mutex);
                                if (!card_request.wanted()) break;
                                auto pending = card_request;
                                pending.cards_finished();
                                if (!save_card_request(pending))
                                {
                                    outcome.status = "failed";
                                    break;
                                }
                                card_request = std::move(pending);
                                step = card_step_ = ratings;
                            }
                        }
                        else if (canceled()) outcome = {"canceled"};
                    }
                    catch (...) {}
                    std::lock_guard lock(verify.mutex);
                    if (std::string_view(outcome.status) == "complete" && card_request.wanted())
                    {
                        card_request.clear();
                        card_record_dirty = !save_card_request(card_request);
                        if (card_record_dirty) outcome.status = "saveCompletion";
                    }
                    card_result = std::move(outcome);
                    importing_cards = false;
                });
                return true;
            }
            catch (...)
            {
                importing_cards = false;
                return false;
            }
        }

        void game_session::cancel_card_import(rapidjson::Document& response)
        {
            std::lock_guard lock(verify.mutex);
            const auto wanted = card_request.wanted();
            auto canceled = card_request;
            canceled.clear();
            if (wanted && !save_card_request(canceled))
            {
                response.SetBool(false);
                return;
            }
            card_request = std::move(canceled);
            if (wanted) card_record_dirty = false;
            if (importing_cards) cancel_cards = true;
            else if (wanted && card_target == descriptor.install_folder()) card_result.status = "canceled";
            response.SetBool(wanted || importing_cards.load());
        }

        // The runtime this launcher carries for a game; game_channel adds the assembled sets. The package
        // carries Show 23's runtime. The other games can use a locally staged bundle in the data folder.
        std::filesystem::path launcher_bundle(const games::game_descriptor& game)
        {
            if (&game != &games::show23)
                return utils::properties::get_appdata_path() / (std::string(game.key) + "-bundle");
            const auto& layout = versioned_start::layout();
            return layout ? layout.release : utils::properties::get_appdata_path();
        }

        std::filesystem::path bundle_root(const games::game_descriptor& game = games::show23)
        {
            return game_channel::select_bundle(game, launcher_bundle(game));
        }

        bool prepare_runtime(const std::filesystem::path& install, const games::game_descriptor& game)
        {
            if (!versioned_start::unlocked()) return false;
            return parts::stage_bundled_runtime(bundle_root(game), install, launcher_update::running_version(), game);
        }

        parts::runtime_check inspect_play_runtime(const show23::fs::path& install, const games::game_descriptor& game)
        {
            return game_channel::inspect(game, launcher_bundle(game), install, launcher_update::running_version());
        }

        void game_session::verify_runtime_for(const show23::fs::path& install)
        {
            if (runtime_worker_busy) return;
            const auto channel = game_channel::channel_for(descriptor);
            if (runtime_target == install && runtime_channel == channel) return;
            runtime_channel = channel;
            runtime_target = install;
            runtime_status = {};
            runtime_worker_busy = true;
            try
            {
                runtime_worker = std::jthread([this, install]
                {
                    parts::runtime_check checked;
                    try { checked = inspect_play_runtime(install, descriptor); }
                    catch (...) { checked.message = "Could not verify the runtime files."; }
                    std::lock_guard lock(verify.mutex);
                    runtime_status = std::move(checked);
                    runtime_worker_busy = false;
                    resume_cards_if_ready(descriptor.install_folder());
                });
            }
            catch (...) { runtime_worker_busy = false; }
        }

        bool game_session::start_originals(const show23::fs::path& install, const show23::fs::path& base,
                                           const parts::installed_runtime& runtime, bool again, const show23::fs::path& source,
                                           bool download_finished)
        {
            namespace originals = show24::originals;
            if (&descriptor != &games::show24intl || shutting_down || !versioned_start::unlocked() ||
                setup_busy || verify.busy || runtime_worker_busy || play_active() ||
                (!download_finished && game_channel_commands::busy(descriptor.key)))
                return false;
            auto marker = originals::marker(runtime);
            if (base.empty() || marker.empty()) return false;
            const auto same = originals_runtime == runtime.root && originals_base == base && originals_marker == marker;
            if (!again && same) return false;
            if (parts::runtime_in_use(install)) return false;
            if (!same) originals_report.reset();
            originals_runtime = runtime.root;
            originals_base = base;
            originals_marker = std::move(marker);
            originals_state = "notChecked";
            originals_progress = {};
            originals_cancel = false;
            originals_busy = runtime_worker_busy = true;
            try
            {
                originals_worker = std::jthread([this, install, base, runtime, source, again]
                {
                    namespace originals = show24::originals;
                    originals::outcome result{"notChecked"};
                    bool retry = false;
                    try
                    {
                        show23::play_options options;
                        options.stop = [this] { return originals_cancel.load() || shutting_down.load(); };
                        options.originals_progress = [this](const auto& count)
                        {
                            std::lock_guard lock(verify.mutex);
                            originals_progress = count;
                        };
                        utils::named_mutex activity(descriptor.activity_mutex);
                        if (activity.try_lock(std::chrono::milliseconds(0)))
                        {
                            std::unique_lock lock(activity, std::adopt_lock);
                            const parts::runtime_lease lease(install, true, "edition originals", options.stop);
                            const auto now = parts::read_runtime(install);
                            if (lease && now.root == runtime.root && originals::marker(now) == originals::marker(runtime))
                            {
                                std::string error;
                                result.status = "error";
                                const auto spec = originals::read_marker(now);
                                if (spec && parts::verify_play_runtime(now, launcher_update::running_version(), error,
                                    descriptor.server_script, options.stop))
                                {
                                    const auto server = show23::server_paths(parts::component_folder(now, parts::id::server), descriptor);
                                    show23::play_request request{install, base, server.python, server.script,
                                        parts::component_folder(now, parts::id::emulator)};
                                    result = originals::prepare(request, *spec, source, options, again);
                                }
                            }
                            else retry = !options.stop();
                        }
                        else retry = true;
                    }
                    catch (...) { result.status = "error"; }
                    originals::remember_status(runtime, result.status);
                    result.pins.clear();
                    std::lock_guard completed(verify.mutex);
                    if (retry) originals_marker.clear();
                    if (std::string_view(result.status) != "notChecked") originals_report = std::move(result.details);
                    originals_state = originals_report && std::string_view(result.status) == "notChecked" ? "missing" : result.status;
                    originals_busy = runtime_worker_busy = false;
                });
                return true;
            }
            catch (...) { originals_busy = runtime_worker_busy = false; }
            return false;
        }

        void game_session::write_originals(rapidjson::Document& response, const show23::fs::path& base,
                                           const parts::installed_runtime& runtime)
        {
            namespace originals = show24::originals;
            auto& a = response.GetAllocator();
            if (!base.empty()) response.AddMember("baseFolder", json(utils::string::path_to_utf8(base), a), a);
            const auto marker = originals::marker(runtime);
            if (marker.empty()) return;
            const auto current = originals_runtime == runtime.root && originals_base == base && marker == originals_marker;
            rapidjson::Value item(rapidjson::kObjectType);
            item.AddMember("state", rapidjson::StringRef(current ? originals_state : "notChecked"), a);
            item.AddMember("busy", current && (originals_busy || play_status == show23::play_phase::editionOriginals), a);
            item.AddMember("cancelable", current && originals_busy, a);
            if (current)
            {
                item.AddMember("filesDone", originals_progress.files, a);
                item.AddMember("filesTotal", originals_progress.total_files, a);
                item.AddMember("bytesDone", originals_progress.bytes, a);
                item.AddMember("bytesTotal", originals_progress.total_bytes, a);
            }
            if (current && originals_report)
            {
                rapidjson::Value rows(rapidjson::kArrayType);
                for (const auto& file : originals_report->files)
                {
                    rapidjson::Value row(rapidjson::kObjectType);
                    row.AddMember("group", json(file.group, a), a);
                    row.AddMember("state", json(file.state, a), a);
                    row.AddMember("where", json(file.where, a), a);
                    if (!file.found.empty()) row.AddMember("found", json(file.found, a), a);
                    if (!file.source_state.empty()) row.AddMember("sourceState", json(file.source_state, a), a);
                    rows.PushBack(row, a);
                }
                item.AddMember("files", rows, a);
            }
            response.AddMember("originals", item, a);
        }

        rapidjson::Value write_findings(const std::vector<show23::finding>& rows, rapidjson::Document::AllocatorType& allocator)
        {
            rapidjson::Value findings(rapidjson::kArrayType);
            for (const auto& finding : rows)
            {
                rapidjson::Value row(rapidjson::kObjectType);
                row.AddMember("id", json(finding.id, allocator), allocator);
                row.AddMember("state", rapidjson::StringRef(show23::state_name(finding.state)), allocator);
                rapidjson::Value values(rapidjson::kObjectType);
                for (const auto& [key, value] : finding.values)
                {
                    if (const auto number = std::get_if<std::uint64_t>(&value))
                        values.AddMember(json(key, allocator), rapidjson::Value(*number), allocator);
                    else
                        values.AddMember(json(key, allocator), json(std::get<std::string>(value), allocator), allocator);
                }
                row.AddMember("values", values, allocator);
                findings.PushBack(row, allocator);
            }
            return findings;
        }

        void write_setup(rapidjson::Document& response, const show23::setup_report& report, const bool busy = false)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("busy", busy, a);
            response.AddMember("canCancel", busy && report.can_cancel, a);
            response.AddMember("canceled", report.canceled, a);
            if (report.extraction)
            {
                rapidjson::Value progress(rapidjson::kObjectType);
                progress.AddMember("elapsed", report.extraction->elapsed, a);
                progress.AddMember("written", report.extraction->written, a);
                progress.AddMember("expected", report.extraction->expected, a);
                response.AddMember("unpackProgress", progress, a);
            }
            rapidjson::Value stages(rapidjson::kObjectType);
            for (std::size_t i = 0; i < report.stages.size(); ++i)
            {
                const auto& stage = report.stages[i];
                rapidjson::Value item(rapidjson::kObjectType);
                item.AddMember("state", rapidjson::StringRef(show23::stage_state_name(stage.state)), a);
                item.AddMember("findings", write_findings(stage.findings, a), a);
                const auto name = show23::stage_name(static_cast<show23::setup_stage>(i));
                stages.AddMember(rapidjson::Value(rapidjson::StringRef(name)), item, a);
            }
            response.AddMember("stages", stages, a);
        }

        show23::setup_report setup_failure(const char* id)
        {
            show23::setup_report report;
            report.stages.front() = {show23::stage_state::failed, {{id, show23::finding_state::failed, {}}}};
            return report;
        }

        // Whether the launcher can write to the folder its data lives in. Asked once per run: the player
        // is told at startup, and a folder that stops being writable later is unusual.
        struct data_folder_state
        {
            bool writable{};
            std::string folder;
        };

        const data_folder_state& data_folder()
        {
            static const data_folder_state state = []
            {
                data_folder_state result;
                const auto root = utils::properties::get_appdata_path();
                result.folder = utils::string::path_to_utf8(root);
                result.writable = utils::io::folder_is_writable(root / "user");
                if (!result.writable)
                    utils::logger::write("launcher: cannot write to the data folder {}", result.folder);
                return result;
            }();
            return state;
        }

        void register_settings(cef::cef_ui& ui)
        {
            ui.add_command("use-this-copy", [](const auto&, rapidjson::Document& response)
            {
                show23::shortcut_result updated;
                try { updated = show23::update_shortcuts(true); }
                catch (...) {}
                response.SetObject();
                auto& a = response.GetAllocator();
                response.AddMember("desktop", updated.desktop, a);
                response.AddMember("startMenu", updated.start_menu, a);
            });

            ui.add_command("suggest-player-name", [](const auto&, rapidjson::Document& response)
            {
                response.CopyFrom(json(show23::windows_player_name(), response.GetAllocator()), response.GetAllocator());
            });

            ui.add_command("get-settings", [](const auto& request, rapidjson::Document& response)
            {
                response.SetObject();
                auto& a = response.GetAllocator();
                const auto name = show23::load_player_name();
                response.AddMember("playerName", json(name.name, a), a);
                response.AddMember("playerNameReplaced", json(name.replaced, a), a);
                response.AddMember("cardsOffered", utils::properties::load(property_keys::CARDS_OFFERED) == "true", a);
                if (const auto resolution = show23::load_game_resolution(string(request, "game")))
                    response.AddMember("resolution", json(std::string(resolution->id), a), a);
                response.AddMember("fullscreen", utils::properties::load(property_keys::FULLSCREEN) == "true", a);
                const auto* session = cards_session(request);
                const auto install = session ? session->descriptor.install_folder() : std::nullopt;
                const bool profile_ready = install && session->descriptor.unlock_all_cards &&
                    session->cards_supported(install) && show23::profile_settings_available(*install);
                response.AddMember("unlockAllCardsAvailable", profile_ready, a);
                response.AddMember("unlockAllCards", profile_ready && show23::read_unlock_all_cards(*install), a);
                response.AddMember("offline", utils::flags::has_flag("offline"), a);
                response.AddMember("offlineSaved", utils::properties::load(property_keys::OFFLINE_MODE) == "true", a);
                response.AddMember("minimizeOnPlay", utils::properties::load(property_keys::MINIMIZE_ON_PLAY) == "true", a);
                response.AddMember("minimizeToTray", utils::properties::load(property_keys::MINIMIZE_TO_TRAY) == "true", a);
                response.AddMember("developerVersus", pvp::friend_match::page_enabled(), a);
                response.AddMember("testInstance", utils::test_instance::active(), a);
                response.AddMember("portable", utils::properties::is_portable(), a);
                response.AddMember("unpacker", json(utils::properties::load(property_keys::UNPACKER).value_or(""), a), a);
                const auto bundled = show23::find_unpacker({}, utils::properties::get_appdata_path() / "unpacker");
                response.AddMember("bundledUnpacker", json(bundled.error ? std::string{} :
                    utils::string::path_to_utf8(bundled.file.path), a), a);
                response.AddMember("language", json(utils::properties::load(property_keys::LANGUAGE).value_or("en"), a), a);
                response.AddMember("lastGame", json(utils::properties::load(property_keys::LAST_GAME).value_or(""), a), a);
                response.AddMember("channel", rapidjson::StringRef(release_channel::channel_name(release_source::current_channel())), a);
                const auto presence_on = presence::enabled_from(utils::properties::load(property_keys::DISCORD_PRESENCE));
                response.AddMember("discordPresence", presence_on, a);
                response.AddMember("discordPresenceNotice", presence::notice_pending(
                    presence_on, utils::properties::load(property_keys::DISCORD_PRESENCE_NOTICE)), a);
                // A launcher opened "as administrator" writes files the normal start then cannot open.
                response.AddMember("elevated", utils::nt::is_elevated(), a);
                const auto& folder = data_folder();
                response.AddMember("dataWritable", folder.writable, a);
                response.AddMember("dataFolder", json(folder.folder, a), a);
            });

            ui.add_command("save-setting", [](const rapidjson::Value& request, rapidjson::Document& response)
            {
                const auto key = string(request, "key");
                const auto value = string(request, "value");
                bool saved = false;
                if (key == "language" && (value == "en" || value == "fr" || value == "es" || value == "ru"))
                    saved = utils::properties::store(property_keys::LANGUAGE, value);
                else if (key == "lastGame" && (sessions().contains(value) || value == show26::key))
                    saved = utils::properties::store(property_keys::LAST_GAME, value);
                else if (key == "playerName")
                {
                    const auto name = show23::normalize_player_name(value);
                    saved = name && show23::store_player_name(*name);
                }
                else if (key == "cardsOffered" && value == "true")
                    saved = utils::properties::store(property_keys::CARDS_OFFERED, value);
                else if (key == "resolution")
                    saved = show23::store_game_resolution(string(request, "game"), value);
                else if (key == "fullscreen" && (value == "true" || value == "false"))
                    saved = utils::properties::store(property_keys::FULLSCREEN, value);
                else if (key == "unlockAllCards" && (value == "true" || value == "false"))
                {
                    auto* session = cards_session(request);
                    saved = session && session->set_unlock_all_cards(value == "true");
                }
                else if (key == "developerVersus" && (value == "true" || value == "false"))
                    saved = utils::properties::store(property_keys::DEVELOPER_VERSUS, value);
                else if (key == "minimizeOnPlay" && (value == "true" || value == "false"))
                    saved = utils::properties::store(property_keys::MINIMIZE_ON_PLAY, value);
                else if (key == "minimizeToTray" && (value == "true" || value == "false"))
                    saved = utils::properties::store(property_keys::MINIMIZE_TO_TRAY, value);
                else if (key == "offline" && (value == "true" || value == "false"))
                    saved = utils::properties::store(property_keys::OFFLINE_MODE, value);
                else if (key == "unpacker" &&
                         (value.empty() || show23::is_local_path(utils::string::utf8_to_path(value))))
                    saved = utils::properties::store(property_keys::UNPACKER, value);
                else if (key == "channel" && (value == "stable" || value == "beta"))
                    saved = launcher_update::channel_changed(release_channel::parse_channel(value));
                else if (key == "discordPresence" && (value == "true" || value == "false"))
                {
                    saved = utils::properties::store(property_keys::DISCORD_PRESENCE, value);
                    // Turning it off clears what is shown at once; turning it on takes effect at the next Play.
                    if (saved && value == "false") presence::shared().stopped();
                }
                else if (key == "discordPresenceNotice" && value == "dismissed")
                    saved = utils::properties::store(property_keys::DISCORD_PRESENCE_NOTICE, value);
                response.SetBool(saved);
            });
        }

        void register_updates(cef::cef_ui& ui)
        {
            const auto launcher_status = [](rapidjson::Document& response)
            {
                rapidjson::Value status;
                launcher_update::write_status(status, response.GetAllocator());
                response.CopyFrom(status, response.GetAllocator());
            };
            ui.add_command("get-launcher-update", [launcher_status](const auto&, rapidjson::Document& response)
            {
                launcher_status(response);
            });
            ui.add_command("check-launcher-update", [launcher_status](const auto&, rapidjson::Document& response)
            {
                launcher_update::check();
                launcher_status(response);
            });
            ui.add_command("start-launcher-update", [](const auto& value, rapidjson::Document& response)
            {
                auto files = downloaded_zip_commands::selection(value);
                response.SetBool((!downloaded_zip_commands::manual(value) || !files.empty()) &&
                    launcher_update::start_download({}, std::move(files), string(value, "version")));
            });
            ui.add_command("request-stable", [](const rapidjson::Value& value, rapidjson::Document& response)
            {
                const auto version = string(value, "version");
                auto files = downloaded_zip_commands::selection(value);
                response.SetBool(!version.empty() && (!downloaded_zip_commands::manual(value) || !files.empty()) &&
                    launcher_update::start_download(version, std::move(files), version));
            });
            ui.add_command("keep-beta", [](const auto&, rapidjson::Document& response)
            {
                response.SetBool(launcher_update::revoke_downgrade());
            });
            ui.add_command("retry-launcher-version", [](const auto& value, rapidjson::Document& response)
            {
                response.SetBool(launcher_update::retry(string(value, "folder")));
            });
            ui.add_command("restart-launcher-update", [&ui](const auto&, rapidjson::Document& response)
            {
                std::string error;
                const auto success = restart_launcher(error);
                response.SetObject();
                auto& a = response.GetAllocator();
                response.AddMember("success", success, a);
                response.AddMember("ok", success, a);
                response.AddMember("error", json(error, a), a);
                if (success) ui.close_browser();
            });
            ui.add_command("open-launcher-release", [](const auto&, rapidjson::Document& response)
            {
                if (utils::flags::has_flag("offline"))
                {
                    response.SetBool(false);
                    return;
                }
                const auto url = utils::string::convert(launcher_update::release_page());
                const auto opened = ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                response.SetBool(reinterpret_cast<INT_PTR>(opened) > 32);
            });
            ui.add_command("check-parts", [](const auto&, rapidjson::Document& response)
            {
                launcher_update::check();
                response.SetBool(!utils::flags::has_flag("offline"));
            });
            ui.add_command("get-parts", [](const auto&, rapidjson::Document& response)
            {
                const auto runtime = parts::installed();
                const auto bundle = parts::read_runtime(bundle_root());
                const auto source = game_channel::source_name(game_channel::source_of(game_channel::packages_root(),
                    games::show23.key, launcher_bundle(games::show23), show23::install_folder().value_or(show23::fs::path{}),
                    game_channel::channel_for(games::show23)));
                response.SetObject();
                auto& a = response.GetAllocator();
                rapidjson::Value rows(rapidjson::kArrayType);
                for (const auto part : parts::all)
                {
                    const auto index = parts::index(part);
                    const auto& installed = runtime.manifests[index];
                    const auto version = part == parts::id::launcher ? launcher_update::running_version() :
                        (installed ? installed->version : std::string{});
                    rapidjson::Value row(rapidjson::kObjectType);
                    row.AddMember("part", rapidjson::StringRef(parts::name(part)), a);
                    row.AddMember("version", json(version, a), a);
                    row.AddMember("prerelease", release_channel::is_prerelease(version), a);
                    if (part != parts::id::launcher)
                    {
                        const auto bundled = installed.has_value() || parts::has_bundled_part(bundle, part);
                        row.AddMember("bundled", bundled, a);
                        // Where the active runtime (or, before Setup, the one Setup would use) came from.
                        if (bundled && !source.empty()) row.AddMember("source", rapidjson::StringRef(source.data(), source.size()), a);
                    }
                    rows.PushBack(row, a);
                }
                response.AddMember("parts", rows, a);
            });
        }

        bool game_session::start_runtime_change(std::optional<parts::runtime_change> action, std::string target)
        {
            std::lock_guard lock(verify.mutex);
            const auto install = descriptor.install_folder();
            if (!install || runtime_target != install || !versioned_start::unlocked() || play_active() ||
                importing_cards || setup_busy || verify.busy || runtime_worker_busy ||
                game_channel_commands::busy(descriptor.key) || shared_install_block()) return false;
            // Restore selects the runtime the status offers; after an update whose new runtime fails its
            // check, also the one it replaced (runtimeUndoVersion), which undoes that update.
            const auto restorable = [&]
            {
                return target == runtime_status.rollback_version ||
                    (!runtime_status.ready && !runtime_status.undo_version.empty() && target == runtime_status.undo_version);
            };
            if (action ? (*action == parts::runtime_change::update ? target != runtime_status.update_version : !restorable()) :
                !runtime_status.repairable) return false;
            repair_busy = runtime_worker_busy = true;
            repair_success = false;
            repair_error.clear();
            try
            {
                runtime_worker = std::jthread([this, install = *install, action, target = std::move(target)]
                {
                    std::string error;
                    parts::runtime_check checked;
                    const auto left = game_channel::release_of(install);
                    try
                    {
                        const auto version = launcher_update::running_version();
                        const auto bundle = action ? bundle_root(descriptor) :
                            game_channel::repair_bundle(descriptor, launcher_bundle(descriptor), install);
                        error = action ? parts::change_runtime(bundle, install, version, descriptor, *action, target) :
                            parts::repair_bundled_runtime(bundle, install, version, descriptor);
                        checked = inspect_play_runtime(install, descriptor);
                        if (action && error.empty())
                        {
                            const bool restored = *action == parts::runtime_change::rollback;
                            if (!restored || !game_channel::active_kit(install, left, descriptor.key))
                                game_channel_commands::record_runtime_change(descriptor.key, restored, left);
                            game_channel::prune_kits(install, descriptor.key);
                        }
                    }
                    catch (...) { error = "Could not change the runtime."; }
                    std::lock_guard completed(verify.mutex);
                    runtime_status = std::move(checked);
                    repair_success = error.empty();
                    repair_error = std::move(error);
                    repair_busy = runtime_worker_busy = false;
                    if (repair_success && &descriptor == &games::show24intl)
                    {
                        const auto game = descriptor.inspect(install);
                        if (game.state == show23::record_state::ready && game.record)
                            start_originals(install, game.record->base.path, parts::read_runtime(install), false);
                    }
                });
                return true;
            }
            catch (...) { repair_busy = runtime_worker_busy = false; }
            return false;
        }

        void game_session::register_game(cef::cef_ui& ui)
        {
            play_ui = &ui;
            const auto& command = names();
            if (&descriptor == &games::show24intl)
            {
                ui.add_command("check-show24intl-originals", [this](const auto& value, rapidjson::Document& response)
                {
                    response.SetBool(false);
                    const auto install = descriptor.install_folder();
                    if (!install) return;
                    const auto game = descriptor.inspect(*install);
                    if (game.state != show23::record_state::ready || !game.record) return;
                    const auto source = string(value, "source");
                    if (source.find('\0') != source.npos) return;
                    std::lock_guard lock(verify.mutex);
                    response.SetBool(start_originals(*install, game.record->base.path, parts::read_runtime(*install),
                        true, utils::string::utf8_to_path(source)));
                });
                ui.add_command("cancel-show24intl-originals", [this](const auto&, rapidjson::Document& response)
                {
                    std::lock_guard lock(verify.mutex);
                    if (originals_busy) originals_cancel = true;
                    response.SetBool(originals_busy);
                });
            }
            if (&descriptor == &games::show24intl) ui.add_command("get-show24intl-base", [](const auto&, rapidjson::Document& response)
            {
                // Read only the saved 1.00 base. A missing update can put its path in source_path.
                // The edition's normal Set up checks the chosen folder and destination on Continue.
                response.SetObject();
                const auto install = games::show24.install_folder();
                if (!install) return;
                const auto game = games::show24.inspect(*install);
                if (game.state != show23::record_state::ready || !game.record ||
                    game.record->base.version != games::show24intl.base.version) return;
                auto& a = response.GetAllocator();
                const auto& base = game.record->base.path;
                response.AddMember("path", json(utils::string::path_to_utf8(base), a), a);
                response.AddMember("installedCopy", game.record->installed || show23::input_paths::contains(*install, base), a);
            });
            ui.add_command(command.status, [this](const auto&, rapidjson::Document& response)
            {
                const auto install = descriptor.install_folder();
                const auto game = install ? descriptor.inspect(*install) : show23::game_presence{};
                const auto set_up = game.state == show23::record_state::ready;
                game_runtime_status status;
                bool card_importing;
                bool reset_blocked{};
                {
                    std::lock_guard lock(verify.mutex);
                    if (set_up && !shutting_down && versioned_start::unlocked() && !setup_busy && !verify.busy &&
                        !play_active() && !importing_cards && !game_channel_commands::busy(descriptor.key))
                        verify_runtime_for(*install);
                    resume_cards_if_ready(install);
                    card_importing = importing_cards.load();
                    if (set_up && start_over::supports_game(descriptor.key)) reset_blocked = reset_busy();
                    if (set_up && runtime_target == install) status.current = runtime_status;
                    const auto in_use = set_up && (play_active() || importing_cards || parts::runtime_in_use(*install));
                    status.checking = set_up && runtime_worker_busy && !repair_busy;
                    status.in_use = in_use || repair_busy;
                }
                const auto first_start = set_up && !show23::input_paths::inspect(
                    *install / "data/profiles/default/engine/user", true).present;
                if (status.current && status.current->fresh)
                    status.fresh_source = game_channel::source_name(game_channel::source_of(game_channel::packages_root(),
                        descriptor.key, launcher_bundle(descriptor), *install, game_channel::channel_for(descriptor)));
                write_game_status(response, install, game, status, first_start);
                write_move_notice(response, descriptor);
                write_external_folder(response, descriptor, install, game.state);
                if (install && game.record && &descriptor == &games::show24intl)
                {
                    const auto runtime = parts::read_runtime(*install);
                    const auto& base = game.record->base.path;
                    std::lock_guard lock(verify.mutex);
                    if (set_up) start_originals(*install, base, runtime, false);
                    write_originals(response, base, runtime);
                }
                response.AddMember("cardImporting", card_importing, response.GetAllocator());
                if (set_up && start_over::supports_game(descriptor.key))
                {
                    auto& a = response.GetAllocator();
                    response.AddMember("startOver", parts::supports_start_over(parts::read_runtime(*install)), a);
                    response.AddMember("startOverBusy", reset_blocked || status.in_use, a);
                }
                // A set-up game with no engine and server and no launcher bundle to stage at Play: the page
                // offers the install from Home (downloading the set if needed) instead of a verification error.
                // A set downloaded from Settings > Updates keeps that offer; Play would also stage it (runtimeFresh).
                if (set_up && !status.current.value_or(parts::runtime_check{}).ready &&
                    game_channel::release_of(launcher_bundle(descriptor)).empty() && parts::runtime_selection_missing(*install))
                    response.AddMember("runtimeUnavailable", true, response.GetAllocator());
                if (const auto blocked = shared_install_block())
                    response.AddMember("sharedInstallBlock", rapidjson::StringRef(blocked), response.GetAllocator());
                if (&descriptor == &games::show23 || &descriptor == &games::show24)
                {
                    // The "Play online" switch: offered only for a set with pvp-online-v1.
                    auto& a = response.GetAllocator();
                    rapidjson::Value online(rapidjson::kObjectType);
                    const auto offered = set_up && parts::supports_pvp_online(parts::read_runtime(*install));
                    online.AddMember("offered", offered, a);
                    if (offered)
                    {
                        online.AddMember("enabled", show24::online::enabled(descriptor), a);
                        online.AddMember("connected", show24::online::connected(game_channel_commands::offline_mode()), a);
                    }
                    response.AddMember("online", online, a);
                }
            });

            ui.add_command(command.repair, [this](const auto&, rapidjson::Document& response)
            {
                response.SetBool(start_runtime_change(std::nullopt, {}));
            });
            ui.add_command(command.change_runtime, [this](const auto& value, rapidjson::Document& response)
            {
                const auto operation = string(value, "operation");
                const auto target = string(value, "version");
                if ((operation != "update" && operation != "rollback") || target.empty())
                {
                    response.SetBool(false);
                    return;
                }
                response.SetBool(start_runtime_change(operation == "update" ? parts::runtime_change::update :
                    parts::runtime_change::rollback, target));
            });
            ui.add_command(command.runtime_status, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                response.SetObject();
                auto& a = response.GetAllocator();
                response.AddMember("busy", repair_busy, a);
                response.AddMember("success", repair_success, a);
                response.AddMember("error", json(repair_error, a), a);
            });

            ui.add_command(command.setup, [this](const rapidjson::Value& value, rapidjson::Document& response)
            {
                const auto kind = string(value, "kind");
                if (kind != "package" && kind != "folder")
                {
                    write_setup(response, setup_failure("check.selection"));
                    return;
                }
                const auto update = string(value, "update");
                const show23::setup_request request{
                    kind == "package" ? show23::source_kind::package : show23::source_kind::folder,
                    utils::string::utf8_to_path(string(value, "base")),
                    update.empty() ? std::nullopt : std::optional(utils::string::utf8_to_path(update)),
                    utils::string::utf8_to_path(string(value, "install")),
                    utils::string::utf8_to_path(utils::properties::load(property_keys::UNPACKER).value_or("")),
                    string(value, "unpackerConsent"), string(value, "existingCopy"),
                    string(value, "displayedUnpacker")
                };
                std::lock_guard lock(verify.mutex);
                if (shutting_down || verify.busy || setup_busy || runtime_worker_busy || play_active() || importing_cards ||
                    game_channel_commands::busy(descriptor.key))
                {
                    write_setup(response, setup_failure("check.busy"));
                    return;
                }
                if (const auto blocked = shared_install_block())
                {
                    write_setup(response, setup_failure(std::string_view(blocked) == "importing" ? "check.busy" : "check.oldLauncher"));
                    return;
                }
                setup_result = {};
                setup_result.stages.front().state = show23::stage_state::running;
                setup_busy = true;
                setup_canceled = false;
                verify.message.clear();
                verify.findings.clear();
                try
                {
                    setup_worker = std::jthread([this, request]
                    {
                        show23::setup_report outcome;
                        try
                        {
                            auto options = show23::default_setup_options();
                            options.cancel = [this] { return setup_canceled.load(); };
                            options.require_preview = true;
                            outcome = descriptor.setup(request, options, [this](const auto& latest)
                            {
                                std::lock_guard update(verify.mutex);
                                setup_result = latest;
                            });
                        }
                        catch (...) { outcome = setup_failure("check.internal"); }

                        auto findings = outcome.stages.front().findings;
                        for (std::size_t i = 1; i < outcome.stages.size(); ++i)
                            for (const auto& row : outcome.stages[i].findings)
                                if (row.state == show23::finding_state::failed) findings.push_back(row);
                        if (!findings.empty())
                        {
                            const bool unsafe_install = std::ranges::any_of(findings, [](const auto& row)
                            {
                                return row.state == show23::finding_state::failed &&
                                    (row.id == "install.overlap" || row.id == "install.local");
                            });
                            support_commands::record_setup_checks(descriptor.key, findings,
                                unsafe_install ? std::filesystem::path{} : request.install);
                        }

                        parts::runtime_check checked;
                        if (outcome.finished() && !setup_canceled)
                        {
                            try
                            {
                                const auto install = descriptor.install_folder();
                                if (install)
                                {
                                    prepare_runtime(*install, descriptor);
                                    checked = inspect_play_runtime(*install, descriptor);
                                }
                            }
                            catch (...) { checked.message = "Could not verify the runtime files."; }
                        }
                        std::lock_guard completed(verify.mutex);
                        if (outcome.finished())
                        {
                            runtime_target = descriptor.install_folder();
                            runtime_status = std::move(checked);
                            sync_card_install(runtime_target);
                        }
                        const auto finished = outcome.finished();
                        setup_result = std::move(outcome);
                        setup_busy = false;
                        if (finished && runtime_target && &descriptor == &games::show24intl)
                        {
                            originals_marker.clear();
                            const auto recorded = descriptor.inspect(*runtime_target);
                            if (recorded.record)
                                start_originals(*runtime_target, recorded.record->base.path, parts::read_runtime(*runtime_target), false);
                        }
                    });
                    response.SetObject();
                    response.AddMember("busy", true, response.GetAllocator());
                }
                catch (const std::exception&)
                {
                    setup_busy = false;
                    write_setup(response, setup_failure("check.internal"));
                }
            });

            ui.add_command(command.setup_status, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                write_setup(response, setup_result, setup_busy);
            });

            ui.add_command(command.cancel_setup, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                const bool accepted = setup_busy && setup_result.can_cancel;
                if (accepted) setup_canceled = true;
                response.SetBool(accepted);
            });

            if (&descriptor == &games::show23) ui.add_command("remove-game-copy", [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                const auto install = descriptor.install_folder();
                const auto removed = !setup_busy && !verify.busy && !runtime_worker_busy && !play_active() && !importing_cards &&
                    !game_channel_commands::busy(descriptor.key) && !shared_install_block() && install &&
                    show23::remove_game_copy(*install);
                if (removed) sync_card_install(descriptor.install_folder());
                response.SetBool(removed);
            });

            if (&descriptor == &games::show23 || &descriptor == &games::show24)
                ui.add_command(&descriptor == &games::show23 ? "set-show23-online" : "set-show24-online",
                    [this](const rapidjson::Value& value, rapidjson::Document& response)
            {
                // The switch applies at the next Play: it does not change during Play.
                const auto valid = value.IsObject() && value.HasMember("enabled") && value["enabled"].IsBool();
                const auto wanted = valid && value["enabled"].GetBool();
                std::lock_guard lock(verify.mutex);
                if (!valid || shutting_down || play_active())
                {
                    response.SetBool(false);
                    return;
                }
                response.SetBool(show24::online::store_enabled(descriptor, wanted));
            });

            if (&descriptor == &games::show24) ui.add_command("get-show24-match", [this](const auto&, rapidjson::Document& response)
            {
                response.SetObject();
                auto& a = response.GetAllocator();
                const auto match = playing_online() ? online_match.cached() : std::nullopt;
                if (!match)
                {
                    response.AddMember("state", "none", a);
                    return;
                }
                response.AddMember("state", "abandoned", a);
                response.AddMember("mode", rapidjson::StringRef(match->mode.data(), match->mode.size()), a);
                response.AddMember("since", match->since, a);
            });

            ui.add_command(command.play, [this](const auto& value, rapidjson::Document& response)
            {
                const char* refused{};
                if (start_play(string(value, "playerName"), std::nullopt, &refused)) response.SetBool(true);
                else response.SetString(rapidjson::StringRef(refused ? refused : "busy"));
            });

            ui.add_command(command.play_status, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                response.SetObject();
                auto& a = response.GetAllocator();
                response.AddMember("phase", rapidjson::StringRef(show23::phase_name(play_status.load())), a);
                if (&descriptor == &games::show24) response.AddMember("online", playing_online(), a);
                if (last_play.message) response.AddMember("result", rapidjson::StringRef(last_play.message), a);
                response.AddMember("code", last_play.number, a);
                response.AddMember("log", json(last_play.log, a), a);
                if (server_stop_timed_out.load()) response.AddMember("serverStopTimedOut", true, a);
                // Internal (the rehearsal kit reads it): how the server ended, and the stop file of a pvp-online-v1 set.
                if (server_ended)
                {
                    if (server_exit_code) response.AddMember("serverExitCode", static_cast<unsigned>(*server_exit_code), a);
                    else response.AddMember("serverTerminated", true, a);
                }
                if (!server_stop_file.empty()) response.AddMember("serverStopFile", json(server_stop_file, a), a);
                if (!online_notice.empty()) response.AddMember("onlineNotice", json(online_notice, a), a);
                if (edition_menus_skipped)
                    response.AddMember("editionMenus", static_cast<unsigned>(edition_menus_skipped), a);
                if (!skipped_mods.empty())
                {
                    const auto& first = skipped_mods.front();
                    response.AddMember("modsSkipped", static_cast<unsigned>(skipped_mods.size()), a);
                    response.AddMember("modName", json(first.name, a), a);
                    response.AddMember("modReason", json(first.reason, a), a);
                    if (first.no_op) response.AddMember("modNoOp", true, a);
                    if (!first.code.empty()) response.AddMember("modCode", json(first.code, a), a);
                    if (!first.other.empty()) response.AddMember("modOther", json(first.other, a), a);
                    if (!first.detail.values.empty())
                    {
                        rapidjson::Value values(rapidjson::kObjectType);
                        for (const auto& [key, text] : first.detail.values)
                            values.AddMember(json(key, a), json(text, a), a);
                        response.AddMember("modValues", values, a);
                    }
                }
            });

            ui.add_command(command.stop_play, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                const auto active = play_active();
                if (active)
                {
                    play_stop = true;
                    play_status = show23::play_phase::stopping;
                }
                response.SetBool(active);
            });

            ui.add_command(command.verify, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                response.SetBool(false);
                if (shutting_down || verify.busy || setup_busy || runtime_worker_busy || play_active() || importing_cards ||
                    game_channel_commands::busy(descriptor.key)) return;
                verify.busy = true;
                verify.message.clear();
                verify.findings.clear();
                try
                {
                    verify_worker = std::jthread([this]
                    {
                        const auto canceled = [] { return shutting_down.load(); };
                        std::vector<show23::finding> findings;
                        try
                        {
                            const auto install = descriptor.install_folder();
                            const auto game = install ? descriptor.inspect(*install) : show23::game_presence{};
                            if (game.record) findings = descriptor.verify(*game.record, canceled);
                            else if (game.state == show23::record_state::invalid)
                                findings.push_back({"verify.record", show23::finding_state::failed, {}});
                        }
                        catch (...) { findings.push_back({"verify.record", show23::finding_state::failed, {}}); }
                        std::string outcome;
                        try
                        {
                            if (!canceled())
                            {
                                if (&descriptor == &games::show23)
                                    outcome = parts::verify_files(parts::installed(), descriptor, canceled);
                                else if (const auto install = descriptor.install_folder())
                                    outcome = parts::verify_files(parts::read_runtime(*install), descriptor, canceled);
                            }
                        }
                        catch (...) { outcome = "Could not verify the runtime files."; }
                        std::lock_guard finish(verify.mutex);
                        runtime_target.reset();
                        verify.message = std::move(outcome);
                        verify.findings = std::move(findings);
                        verify.busy = false;
                    });
                    response.SetBool(true);
                }
                catch (const std::exception&)
                {
                    verify.busy = false;
                    verify.message = "Could not start verification.";
                }
            });

            ui.add_command(command.verify_status, [this](const auto&, rapidjson::Document& response)
            {
                std::lock_guard lock(verify.mutex);
                result(response, verify.message);
                response.AddMember("busy", verify.busy, response.GetAllocator());
                response.AddMember("findings", write_findings(verify.findings, response.GetAllocator()), response.GetAllocator());
            });
        }

        // The server gets a stop file of its own for this Play. False when the folder for it is unusable.
        bool use_stop_file(const games::game_descriptor& game, show23::play_request& request)
        {
            const auto run = show23::input_paths::ensure_directory(utils::properties::get_appdata_path() / "data" / "run");
            if (run.error != show23::input_paths::path_error::none || !run.directory) return false;
            request.server_stop_file = run.path / std::format("{}-server-stop-{}-{}.txt", game.key, GetCurrentProcessId(), GetTickCount64());
            return true;
        }

        // A capable set always stops through a file. Show 23 uses the set's pairing configuration.
        // Show 24 also needs a service and a valid name, or Play continues with an offline notice.
        const char* choose_online(const games::game_descriptor& game, show23::play_request& request,
                                  const parts::installed_runtime& runtime,
                                  const show23::fs::path& engine_executable, std::string& notice)
        {
            const auto connected = [] { return show24::online::connected(game_channel_commands::offline_mode()); };
            const auto capable = parts::supports_pvp_online(runtime);
            const auto enabled = capable && show24::online::enabled(game);
            const auto pick = show24::online::choose(capable, enabled, enabled && connected());
            if (!pick.stop_file) return nullptr;
            if (!use_stop_file(game, request)) return "paths";
            if (!pick.online) return nullptr;
            if (&game == &games::show23)
            {
                request.online = show23::online_launch{{}, request.player_name};
                return nullptr;
            }
            // Online play is not refused: the caller shows the notice and Play continues offline.
            if (!show24::online::valid_name(request.player_name))
            {
                notice = "onlineName";
                return nullptr;
            }
            const auto pairing = show24::online::active_service();
            if (!pairing)
            {
                notice = "onlineService";
                return nullptr;
            }
            request.online = show23::online_launch{
                show24::online::server_variables(*pairing, engine_executable, request.player_name,
                                                 parts::supports_pvp_dd_modes(runtime)), request.player_name};
            return nullptr;
        }

        bool game_session::playing_online() const
        {
            return play_status == show23::play_phase::playing && !play_stop && !shutting_down && online_match.active();
        }

        bool game_session::start_play(const std::string& requested_name, std::optional<show23::versus_launch> versus,
                                      const char** refused)
        {
            using enum show23::play_phase;
            std::lock_guard lock(verify.mutex);
            const auto refuse = [&](const char* reason)
            {
                if (refused) *refused = reason;
                return false;
            };
            if (shutting_down || play_active() || (match_reserved && importing_cards)) return refuse("busyPlay");
            if (setup_busy) return refuse("busySetup");
            if (verify.busy) return refuse("busyVerify");
            if (runtime_worker_busy) return refuse("busyRuntime");
            if (game_channel_commands::busy(descriptor.key)) return refuse("busyChannel");
            if (const auto blocked = shared_install_block())
            {
                // Refused with a reason the page shows, as when Play ends.
                if (std::string_view(blocked) == "importing") return refuse("busyImport");
                skipped_mods.clear();
                edition_menus_skipped = 0;
                last_play = {"oldLauncher"};
                return true;
            }
            play_stop = false;
            cut_stops = false;
            server_stop_timed_out = false;
            server_ended = false;
            server_exit_code.reset();
            server_stop_file.clear();
            active_versus_result = versus ? versus->result : show23::fs::path{};
            last_play = {};
            skipped_mods.clear();
            edition_menus_skipped = 0;
            online_notice.clear();
            // Discord presence's elapsed timer starts when the player pressed Play.
            const auto play_start = presence::now_unix();
            const auto name = show23::normalize_player_name(requested_name).value_or(show23::load_player_name().name);
            const bool pause_import = importing_cards.load();
            play_status = checking;
            try
            {
                play_worker = std::jthread([this, name, pause_import, play_start, versus = std::move(versus)]
                {
                    show23::play_result outcome{"paths"};
                    bool verified{};
                    try
                    {
                        if (pause_import)
                        {
                            // The importer publishes progress under verify.mutex. Wait here, outside that
                            // lock, until the child job has exited and the runtime and activity leases are gone.
                            card_worker.join();
                            std::lock_guard lock(verify.mutex);
                            if (card_result.status && std::string_view(card_result.status) == "stopFailed")
                            {
                                outcome = {"busyCards"};
                                throw std::runtime_error("The card importer could not be stopped.");
                            }
                        }
                        if (play_stop || shutting_down) throw std::runtime_error("Play was stopped.");
                        const auto install = descriptor.install_folder();
                        const auto game = install ? descriptor.inspect(*install) : show23::game_presence{};
                        if (install && game.state == show23::record_state::ready)
                        {
                            outcome = {"runtime"};
                            if (!prepare_runtime(*install, descriptor))
                            {
                                if (parts::runtime_in_use(*install)) outcome = {"runtimeInUse"};
                                else outcome.log = inspect_play_runtime(*install, descriptor).message;
                            }
                            else
                            {
                                // Taken once, before anything starts; Stop or closing ends its short wait.
                                parts::runtime_lease lease(*install, false, "play",
                                    [this] { return play_stop.load() || shutting_down.load(); });
                                if (!lease)
                                {
                                    if (play_stop || shutting_down) throw std::runtime_error("Play was stopped.");
                                    outcome = {"runtimeInUse"};
                                    throw std::runtime_error("The runtime lease is unavailable.");
                                }
                                const auto runtime = parts::read_runtime(*install);
                                std::string details;
                                const auto* shape = parts::server_shape(runtime, descriptor);
                                verified = parts::verify_play_runtime(runtime, launcher_update::running_version(), details,
                                    descriptor) && shape;
                                if (verified && runtime.manifests[parts::index(parts::id::profile)]->international_classic !=
                                    descriptor.server_files.international_classic)
                                {
                                    verified = false;
                                    details = "The active runtime belongs to another edition.";
                                }
                                if (verified)
                                {
                                    const auto server_folder = parts::component_folder(runtime, parts::id::server);
                                    const auto server = show23::server_paths(server_folder, *shape);
                                    const auto engine = parts::component_folder(runtime, parts::id::emulator);
                                    show23::play_request request{*install, game.record->base.path,
                                        server.python, server.script, engine,
                                        utils::properties::load(property_keys::FULLSCREEN) == "true", name,
                                        show23::load_game_resolution(descriptor.key).value_or(show23::default_resolution),
                                        runtime.manifests[parts::index(parts::id::server)]->version};
                                    request.offline_only = parts::offline_only(runtime);
                                    request.versus = versus;
                                    if (&descriptor == &games::show20)
                                    {
                                        std::string skipped;
                                        request.art_overlay = show20::art_overlay_folder(
                                            parts::supports_art_overlay_108(runtime), *game.record, skipped);
                                        if (!skipped.empty()) utils::logger::write("Show 20 1.08 art not used: {}", skipped);
                                    }
                                    const char* online_refusal = nullptr;
                                    std::string online_code;
                                    if (!request.offline_only && (&descriptor == &games::show23 || &descriptor == &games::show24))
                                        online_refusal = choose_online(descriptor, request, runtime,
                                            engine / descriptor.engine_executable, online_code);
                                    // The other server of a two-shape game always stops through a file.
                                    if (shape == descriptor.service_shape && !use_stop_file(descriptor, request))
                                        online_refusal = "paths";
                                    if (!online_code.empty())
                                    {
                                        std::lock_guard lock(verify.mutex);
                                        online_notice = std::move(online_code);
                                    }
                                    const bool edition = &descriptor == &games::show24intl;
                                    const auto supports_mods = descriptor.mods && !edition && parts::supports_mod_overlay(runtime);
                                    show23::play_options options;
                                    options.ports = shape->ports;
                                    // Show 21's and 22's servers build their cards from the disc at their first start. One that ends is noticed at once.
                                    options.ready_timeout = show23::server_ready_timeout(utils::nt::is_wine_environment() ||
                                        shape == descriptor.service_shape);
                                    if (&descriptor == &games::show24) options.online_match = &online_match;
                                    options.server_stop_wait = show24::online::stop_wait;
                                    options.online_timeout = show24::online::runtime_env_timeout;
                                    options.stop = [this] { return play_stop.load(); };
                                    if (&descriptor == &games::show24intl)
                                    {
                                        std::lock_guard lock(verify.mutex);
                                        originals_runtime = runtime.root;
                                        originals_base = request.base;
                                        originals_marker = show24::originals::marker(runtime);
                                        originals_progress = {};
                                        options.originals_progress = [this](const auto& count)
                                        {
                                            std::lock_guard update(verify.mutex);
                                            originals_progress = count;
                                        };
                                        options.originals_status = [this, &runtime](const auto& result)
                                        {
                                            show24::originals::remember_status(runtime, result.status);
                                            std::lock_guard update(verify.mutex);
                                            originals_state = result.status;
                                            originals_report = result.details;
                                        };
                                    }
                                    options.stop_now = [] { return cut_stops.load(); };
                                    options.server_stop_timed_out = [this] { server_stop_timed_out = true; };
                                    options.server_ended = [this](std::optional<DWORD> code)
                                    {
                                        std::lock_guard lock(verify.mutex);
                                        server_ended = true;
                                        server_exit_code = code;
                                    };
                                    options.online_fallback = [this](const char* reason)
                                    {
                                        std::lock_guard lock(verify.mutex);
                                        online_notice = reason;
                                    };
                                    if (!request.server_stop_file.empty())
                                    {
                                        std::lock_guard lock(verify.mutex);
                                        server_stop_file = utils::string::path_to_utf8(request.server_stop_file);
                                    }
                                    options.engine_started = [this](const show23::child_process& engine)
                                    {
                                        if (play_ui && utils::properties::load(property_keys::MINIMIZE_ON_PLAY) == "true")
                                            play_ui->watch_game(engine.open_job_process(engine.id()));
                                    };
                                    options.phase = [this, play_start](const show23::play_phase next)
                                    {
                                        // The engine is up: show the game on Discord until Play ends.
                                        if (const auto which = presence::game_of(descriptor.key))
                                        {
                                            if (next == show23::play_phase::playing)
                                                presence::shared().started(*which, play_start);
                                            else if (next == show23::play_phase::stopping)
                                                presence::shared().stopped();
                                        }
                                        // A stop the player asked for still shows the server saving.
                                        if (!play_stop.load() || next == show23::play_phase::saving) play_status = next;
                                    };
                                    options.mod_status = [this](game_mods::overlay&& overlay)
                                    {
                                        for (const auto& pack : overlay.skipped)
                                            utils::logger::write("{}: skipped mod {}: {}", descriptor.key, pack.name, pack.reason);
                                        std::lock_guard lock(verify.mutex);
                                        skipped_mods = std::move(overlay.skipped);
                                        edition_menus_skipped = overlay.edition_menus;
                                    };
                                    // The checking phase prevents a new import from starting during selection.
                                    if (online_refusal) outcome = {online_refusal};
                                    else if ((supports_mods || edition || versus) && mod_commands::import_active(descriptor.key))
                                        outcome = {"busyMods"};
                                    else
                                    {
                                        std::optional<game_mods::overlay> overlay;
                                        // Show 24's built-in face pack: whole, current and intact, or skipped.
                                        game_mods::builtin_policy faces;
                                        if (&descriptor == &games::show24)
                                        {
                                            faces.folder_files = parts::supports_mod_folder_files(runtime);
                                            faces.check = [&record = *game.record, server_version = request.server_version,
                                                source = show24::faces::roster_source(*install)](const auto& pack)
                                            {
                                                return show24::faces::play_check(pack, record, server_version, source);
                                            };
                                        }
                                        if (supports_mods) overlay = game_mods::build_overlay(*install, request.base, details, &faces,
                                            descriptor.key);
                                        if (supports_mods && !overlay) outcome = {"modPack", 0, std::move(details)};
                                        else
                                        {
                                            if (overlay && !overlay->skipped.empty()) options.mod_status(std::move(*overlay));
                                            // Compare the same pack selection inside the runtime lease.
                                            if (versus && (&descriptor != &games::show23 ||
                                                show23::fingerprint::compute(*install, show23::fingerprint::query_capability,
                                                    overlay ? &*overlay : nullptr).digest != versus->expected_digest))
                                                outcome = {"versusChanged"};
                                            else
                                            {
                                                if (overlay) request.mod_manifest = std::move(overlay->manifest);
                                                outcome = descriptor.play(request, options);
                                            }
                                        }
                                    }
                                }
                                else outcome.log = std::move(details);
                            }
                        }
                    }
                    catch (...) {}
                    std::lock_guard completed(verify.mutex);
                    runtime_target.reset(); // Play may have advanced the server-state floor.
                    last_play = play_stop.load() ? show23::play_result{"stopped"} : std::move(outcome);
                    active_versus_result.clear();
                    play_status = idle;
                    if (presence::game_of(descriptor.key)) presence::shared().stopped();
                    resume_after_play_or_match();
                });
                if (pause_import)
                {
                    card_request.pause_for_play();
                    cancel_cards = true;
                }
                return true;
            }
            catch (...)
            {
                play_status = idle;
                active_versus_result.clear();
                last_play = {"paths"};
                return false;
            }
        }

        const char* game_session::pause_cards_for_match()
        {
            std::unique_lock lock(verify.mutex);
            if (shutting_down || play_active()) return "play";
            match_reserved = true;
            if (!importing_cards) return nullptr;
            card_request.pause_for_play();
            cancel_cards = true;
            lock.unlock();
            // The lobby reads the catalogue for its fingerprint. Stop the importer before the first
            // reading and keep imports blocked until the lobby and any Play session have finished.
            card_worker.join();
            lock.lock();
            return card_result.status && std::string_view(card_result.status) == "stopFailed" ? "cards" : nullptr;
        }

        void game_session::end_match()
        {
            std::lock_guard lock(verify.mutex);
            if (!match_reserved) return;
            match_reserved = false;
            resume_after_play_or_match();
        }

        // Caller holds verify.mutex. Either worker can be the last one to finish.
        void game_session::resume_after_play_or_match()
        {
            if (match_reserved || play_active()) return;
            card_request.play_ended();
            if (card_result.status && std::string_view(card_result.status) == "stopFailed")
                card_request.take_resume(false);
            if (shutting_down || !card_request.resume_pending()) return;
            const auto install = descriptor.install_folder();
            sync_card_install(install);
            if (install && card_request.resume_pending() && versioned_start::unlocked() && runtime_target != install &&
                !setup_busy && !verify.busy)
                verify_runtime_for(*install);
            else resume_cards_if_ready(install);
        }

        // Why a friend match cannot be hosted or joined now, or nullptr.
        const char* game_session::versus_block()
        {
            std::lock_guard lock(verify.mutex);
            if (play_active()) return "play";
            if (migration_commands::active()) return "setupBusy";
            if (setup_busy) return "setupBusy";
            if (verify.busy) return "verify";
            if (runtime_worker_busy || repair_busy) return "runtime";
            const auto install = descriptor.install_folder();
            if (!install || descriptor.inspect(*install).state != show23::record_state::ready) return "setup";
            // The runtime lease itself is not probed here (the page asks often); the match start reads
            // the match data inside the lease and refuses then.
            if (runtime_target == install && !runtime_status.ready) return "runtimeNotReady";
            return nullptr;
        }

        // One row of get-games: what the tile list and the generic game page need to know about a game.
        void game_session::write_tile(rapidjson::Value& tile, rapidjson::Document::AllocatorType& a)
        {
            const auto text = [&](const char* value) { return rapidjson::Value(rapidjson::StringRef(value ? value : "")); };
            tile.SetObject();
            tile.AddMember("key", text(descriptor.key), a);
            tile.AddMember("displayName", text(descriptor.display_name), a);
            support_commands::write_port(tile, a, descriptor.port);
            tile.AddMember("titleId", text(descriptor.title_id), a);
            // The version Play starts (Show 23 and Show 24 play the 1.00 base even with the 1.21 update).
            tile.AddMember("playableVersion", text(descriptor.playable_version), a);
            tile.AddMember("updateVersion", text(descriptor.update.version), a);
            rapidjson::Value art(rapidjson::kObjectType);
            art.AddMember("card", text(descriptor.card_art), a);
            art.AddMember("banner", text(descriptor.banner_art), a);
            art.AddMember("thumb", text(descriptor.thumb_art), a);
            tile.AddMember("art", art, a);
            const auto show23 = &descriptor == &games::show23;
            rapidjson::Value features(rapidjson::kObjectType);
            features.AddMember("cardImport", descriptor.card_import, a);
            // The importer downloads the card list alone: the page then never speaks of pictures.
            if (descriptor.card_import && !descriptor.card_pictures) features.AddMember("cardPictures", false, a);
            features.AddMember("mods", descriptor.mods, a);
            if (descriptor.roster_saves) features.AddMember("rosterSaves", true, a);
            features.AddMember("unlockAllCards", descriptor.unlock_all_cards, a);
            features.AddMember("removeCopy", show23, a);
            // Set up offers a game package (.pkg) besides an unpacked folder.
            features.AddMember("setupPackages", descriptor.setup_packages, a);
            // The versions panel shows the runtime bundled with the launcher, which today is Show 23's.
            features.AddMember("versions", show23, a);
            features.AddMember("matchData", show23, a);
            // A row in Settings > Updates for the game's engine and server channel (every real game; the
            // synthetic fixture's channel is driven by the update tests, not the page).
            features.AddMember("runtimeChannel", std::string_view(descriptor.key) != "fixture", a);
            features.AddMember("versus", descriptor.versus && pvp::friend_match::page_enabled(), a);
            tile.AddMember("features", features, a);

            const char* state = "notSetUp";
            bool busy;
            {
                std::lock_guard lock(verify.mutex);
                busy = setup_busy;
            }
            if (play_active()) state = "playing";
            else if (busy) state = "settingUp";
            else if (const auto install = descriptor.install_folder())
            {
                const auto presence = descriptor.inspect(*install).state;
                state = presence == show23::record_state::ready ? "setUp" :
                    presence == show23::record_state::invalid ? "missing" : "notSetUp";
            }
            tile.AddMember("state", rapidjson::StringRef(state), a);

            const auto& command = names();
            rapidjson::Value commands(rapidjson::kObjectType);
            for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
                {"status", command.status}, {"setup", command.setup}, {"setupStatus", command.setup_status},
                {"cancelSetup", command.cancel_setup}, {"play", command.play}, {"playStatus", command.play_status},
                {"stopPlay", command.stop_play}, {"verify", command.verify}, {"verifyStatus", command.verify_status},
                {"repair", command.repair}, {"changeRuntime", command.change_runtime},
                {"runtimeStatus", command.runtime_status}})
                commands.AddMember(rapidjson::StringRef(name), rapidjson::StringRef(value), a);
            tile.AddMember("commands", commands, a);
        }
    }

    std::string game_entry::get_game_key() const { return descriptor.key; }
    std::optional<std::filesystem::path> game_entry::get_install_path() const
    {
        const auto path = descriptor.install_folder();
        if (!path || !parts::ordinary_path(*path / "data" / "mods", true)) return std::nullopt;
        return path;
    }

    std::optional<game_entry> command_context::get_game_config_from_request(const rapidjson::Value& value) const
    {
        const auto it = sessions().find(string(value, "game"));
        if (it != sessions().end() && it->second.descriptor.mods) return game_entry{it->second.descriptor};
        return std::nullopt;
    }

    std::optional<game_entry> command_context::get_roster_game_from_request(const rapidjson::Value& value) const
    {
        const auto it = sessions().find(string(value, "game"));
        if (it != sessions().end() && it->second.descriptor.roster_saves) return game_entry{it->second.descriptor};
        return std::nullopt;
    }

    bool game_session::play_active() const
    {
        return play_status.load() != show23::play_phase::idle;
    }

    bool sessions_play_active()
    {
        return std::ranges::any_of(sessions(), [](const auto& entry) { return entry.second.play_active(); });
    }

    void cut_server_stops()
    {
        cut_stops = true;
    }

    bool play_active()
    {
        return show26_preview::playing() || std::ranges::any_of(sessions(), [](const auto& entry) { return entry.second.play_active(); });
    }

    bool play_active_for(const std::string& game)
    {
        const auto session = sessions().find(game);
        return session != sessions().end() && session->second.play_active();
    }
    bool card_import_active()
    {
        return std::ranges::any_of(sessions(), [](const auto& entry) { return entry.second.importing_cards.load(); });
    }

    void write_start_over(rapidjson::Document& response, const start_over::result& report)
    {
        response.SetObject();
        auto& a = response.GetAllocator();
        response.AddMember("status", rapidjson::StringRef(report.status), a);
        if (!report.error.empty()) response.AddMember("error", json(report.error, a), a);
        const std::string_view status = report.status;
        if (!report.folder.empty() && (status == "done" || status == "error" || status == "unconfirmed"))
            response.AddMember("folder", json(utils::string::path_to_utf8(report.folder), a), a);
    }

    std::filesystem::path start_over_folder(std::string_view game)
    {
        if (game == show26::key) return show26_preview::start_over_folder();
        const auto it = sessions().find(game);
        if (it == sessions().end()) return {};
        std::lock_guard lock(it->second.verify.mutex);
        return it->second.reset.folder;
    }

    bool game_session::reset_busy()
    {
        return shutting_down || !versioned_start::unlocked() || start_over::busy() ||
            setup_busy || verify.busy || runtime_worker_busy || play_active() || match_reserved ||
            importing_cards || shared_install_block() || game_channel_commands::busy(descriptor.key) ||
            launcher_update::downloading() || mod_commands::import_active(descriptor.key) ||
            roster_commands::active(descriptor.key);
    }

    void game_session::start_reset(rapidjson::Document& response)
    {
        std::lock_guard lock(verify.mutex);
        const auto install = descriptor.install_folder();
        if (!start_over::supports_game(descriptor.key) || !install ||
            descriptor.inspect(*install).state != show23::record_state::ready ||
            !parts::supports_start_over(parts::read_runtime(*install)))
            return write_start_over(response, {"unavailable"});
        if (reset_busy() || !start_over::begin(descriptor.key))
            return write_start_over(response, {"busy"});
        if (roster_commands::active(descriptor.key))
        {
            start_over::finish();
            return write_start_over(response, {"busy"});
        }
        reset = {"running"};
        runtime_worker_busy = true;
        try
        {
            reset_worker = std::jthread([this, path = *install](std::stop_token stop)
            {
                start_over::result completed;
                try { completed = start_over::run_ps4(descriptor, path, stop); }
                catch (const std::exception&) { completed.folder = start_over::progress_folder(descriptor.key, path); }
                std::lock_guard guard(verify.mutex);
                reset = std::move(completed);
                runtime_worker_busy = false;
                start_over::finish();
            });
        }
        catch (const std::exception&)
        {
            runtime_worker_busy = false;
            start_over::finish();
            reset = {"unconfirmed", {}, start_over::progress_folder(descriptor.key, *install)};
        }
        write_start_over(response, reset);
    }

    close_work active_close_work()
    {
        auto work = show26_preview::active_close_work();
        work.reset = start_over::busy();
        work.play |= outside_commands::playing();
        for (auto& [key, session] : sessions())
        {
            std::lock_guard lock(session.verify.mutex);
            work.play |= session.play_active();
            work.cards |= session.importing_cards.load() || session.card_request.paused();
            work.setup |= session.setup_busy;
            work.verify |= session.verify.busy;
        }
        return work;
    }

    void begin_shutdown()
    {
        shutting_down = true;
        outside_commands::begin_shutdown();
        for (auto& [key, session] : sessions())
        {
            session.setup_canceled = true;
            session.play_stop = true;
            session.cancel_cards = true;
        }
    }

    bool game_session::restart(std::string& error)
    {
        const auto install = descriptor.install_folder();
        std::lock_guard lock(verify.mutex);
        if (play_active() || importing_cards.load() || setup_busy || verify.busy ||
            runtime_worker_busy || (install && parts::runtime_in_use(*install)))
        {
            error = "busy";
            return false;
        }
        return launcher_update::restart(error);
    }

    void game_session::stop_workers()
    {
        setup_canceled = true;
        play_stop = true;
        cancel_cards = true;
        originals_cancel = true;
        // A Play worker may already be joining the importer. Let it do that first.
        if (play_worker.joinable()) play_worker.join();
        if (card_worker.joinable()) card_worker.join();
        if (setup_worker.joinable()) setup_worker.join();
        if (runtime_worker.joinable()) runtime_worker.join();
        if (originals_worker.joinable()) originals_worker.join();
        if (verify_worker.joinable()) verify_worker.join();
        if (reset_worker.joinable()) reset_worker.join();
        if (card_record_dirty) save_card_request(card_request);
    }

    bool restart_launcher(std::string& error)
    {
        if (show26_preview::busy() || outside_commands::busy())
        {
            error = "busy";
            return false;
        }
        // Another tile's Play keeps the launcher running; Show 23's own checks follow.
        for (auto& [key, session] : sessions())
        {
            if (&session.descriptor == &games::show23 || (!session.play_active() && !session.importing_cards)) continue;
            error = "busy";
            return false;
        }
        return sessions().at(games::show23.key).restart(error);
    }

    void stop_workers()
    {
        begin_shutdown();
        show26_preview::stop();
        outside_commands::stop_workers();
        pvp::friend_match::stop_workers();
        migration_commands::stop_workers();
        roster_commands::stop_worker();
        for (auto& [key, session] : sessions()) session.stop_workers();
        match_commands::stop_workers();
        game_channel_commands::stop_workers();
        // The launcher is going: take any activity off the player's Discord first.
        presence::shared().shutdown();
    }

    void register_all_commands(cef::cef_ui& ui)
    {
        static command_context context;
        ui_commands::register_commands(ui, context);
        mod_commands::register_commands(ui, context);
        roster_commands::register_commands(ui, context);
        support_commands::register_commands(ui, context);
        match_commands::register_commands(ui);
        register_settings(ui);
        register_updates(ui);
        remember_launcher_folder();
        ui.add_command("choose-install", choose_install);
        auto& session = sessions().at(games::show23.key);
        session.register_game(ui);
        ui.add_command("get-close-work", [](const auto&, rapidjson::Document& response)
        {
            const auto work = active_close_work();
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("play", work.play, a);
            response.AddMember("cards", work.cards, a);
            response.AddMember("setup", work.setup, a);
            response.AddMember("verify", work.verify, a);
            response.AddMember("previewCards", work.preview_cards, a);
            response.AddMember("startOver", work.reset, a);
        });
        ui.add_command("get-card-import", [](const auto& request, rapidjson::Document& response)
        {
            if (auto* tile = cards_session(request)) tile->get_cards(response);
        });
        ui.add_command("start-card-import", [](const auto& request, rapidjson::Document& response)
        {
            if (auto* tile = cards_session(request)) tile->start_cards(response);
            else response.SetString(rapidjson::StringRef("unsupported"));
        });
        ui.add_command("cancel-card-import", [](const auto& request, rapidjson::Document& response)
        {
            if (auto* tile = cards_session(request)) tile->cancel_card_import(response);
            else response.SetBool(false);
        });
        for (const bool start : {true, false})
        {
            ui.add_command(start ? "start-over" : "get-start-over", [start](const auto& request, auto& response)
            {
                const auto key = string(request, "game");
                if (key == show26::key) return show26_preview::start_over_command(start, response);
                const auto it = sessions().find(key);
                if (it == sessions().end() || !start_over::supports_game(key))
                    return write_start_over(response, {"unavailable"});
                auto& owner = it->second;
                if (start) return owner.start_reset(response);
                std::lock_guard lock(owner.verify.mutex);
                write_start_over(response, owner.reset);
            });
        }
        show26_preview::register_commands(ui);
        outside_commands::register_commands(ui);
        pvp::friend_match::register_commands(ui, {
            .game = &games::show23,
            .block = [&session] { return session.versus_block(); },
            .pause_cards = [&session] { return session.pause_cards_for_match(); },
            .end_match = [&session] { session.end_match(); },
            .start_play = [&session](show23::versus_launch launch) { return session.start_play({}, std::move(launch)); },
            .stop_play = [&session](const show23::fs::path& result)
            {
                std::lock_guard lock(session.verify.mutex);
                if (session.play_active() && session.active_versus_result == result)
                {
                    session.play_stop = true;
                    session.play_status = show23::play_phase::stopping;
                }
            },
            .play_phase = [&session] { return session.play_status.load(); },
            .play_result = [&session]
            {
                std::lock_guard lock(session.verify.mutex);
                return std::string(session.last_play.message ? session.last_play.message : "");
            },
        });
        if (utils::test_instance::active())
            ui.add_command("get-test-instance", [](const auto&, rapidjson::Document& response)
            {
                response.SetString(utils::test_instance::current().name, response.GetAllocator());
            });
        for (auto& [key, other] : sessions())
            if (&other.descriptor != &games::show23) other.register_game(ui);
        std::vector<game_channel_commands::game_hooks> channels;
        for (auto& [key, entry] : sessions())
        {
            auto* tile = &entry;
            channels.push_back({&tile->descriptor, [tile] { return launcher_bundle(tile->descriptor); },
                [tile]
                {
                    std::lock_guard lock(tile->verify.mutex);
                    return !shutting_down && versioned_start::unlocked() && !tile->shared_install_block() &&
                        !(tile->setup_busy || tile->verify.busy || tile->runtime_worker_busy || tile->play_active() ||
                          tile->importing_cards);
                },
                [tile]
                {
                    // The next status read inspects the runtime again and can offer the new set.
                    std::lock_guard lock(tile->verify.mutex);
                    if (!tile->runtime_worker_busy) tile->runtime_target.reset();
                    if (&tile->descriptor == &games::show24intl)
                    {
                        const auto install = tile->descriptor.install_folder();
                        const auto game = install ? tile->descriptor.inspect(*install) : show23::game_presence{};
                        if (install && game.state == show23::record_state::ready && game.record)
                            tile->start_originals(*install, game.record->base.path, parts::read_runtime(*install), false, {}, true);
                    }
                }});
        }
        game_channel_commands::register_commands(ui, std::move(channels));
        migration_commands::register_commands(ui, {
            .idle = [&session]
            {
                std::lock_guard lock(session.verify.mutex);
                return !(session.setup_busy || session.verify.busy || session.runtime_worker_busy || session.play_active() ||
                         session.importing_cards || game_channel_commands::busy(session.descriptor.key));
            },
            .changed = [&session]
            {
                std::lock_guard lock(session.verify.mutex);
                session.sync_card_install(session.descriptor.install_folder());
                if (!session.runtime_worker_busy) session.runtime_target.reset();
            },
        });
        ui.add_command("save-cover", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            const auto key = string(value, "game");
            const auto encoded = string(value, "jpeg");
            if (encoded.empty() || encoded.size() % 4 || encoded.size() > own_cover::max_bytes / 3 * 4) return;
            const auto bytes = utils::cryptography::base64::decode(encoded);
            if (bytes.empty() || utils::cryptography::base64::encode(bytes) != encoded) return;
            response.SetBool(own_cover::save(utils::properties::get_appdata_path(), key, bytes));
        });
        ui.add_command("remove-cover", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(own_cover::remove(utils::properties::get_appdata_path(), string(value, "game")));
        });
        ui.add_command("get-games", [](const auto&, rapidjson::Document& response)
        {
            write_game_tiles(response, sessions(), show26_preview::append_tile, outside_commands::append_tiles);
            const auto root = utils::properties::get_appdata_path();
            for (auto& tile : response.GetArray())
            {
                if (!tile.HasMember("outside") && own_cover::exists(root, string(tile, "key")))
                    tile.AddMember("ownCover", true, response.GetAllocator());
            }
        });
        ui.add_command("open-project", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            if (!value.IsObject() || (value.HasMember("base") && !value["base"].IsBool())) return;
            const auto key = string(value, "game");
            const bool base = value.HasMember("base") && value["base"].GetBool();
            const auto it = sessions().find(key);
            const auto* game = it == sessions().end() ? nullptr : &it->second.descriptor;
            open_project(response, project_address(key, game, base), utils::test_instance::active(),
                         [](const std::string& url)
            {
                if (utils::flags::has_flag("offline")) return false;
                const auto path = utils::string::utf8_to_path(url);
                const auto opened = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return reinterpret_cast<INT_PTR>(opened) > 32;
            });
        });
        ui.add_command("confirm-launcher-started", [&ui](const auto&, auto&)
        {
            if (versioned_start::layout() && IsWindowVisible(ui.get_window())) versioned_start::confirm();
        });
        ui.add_command("get-startup", [](const auto&, rapidjson::Document& response)
        {
            const auto startup = versioned_start::status();
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("waiting", startup == versioned_start::gate::waiting, a);
            response.AddMember("deferred", startup == versioned_start::gate::deferred, a);
            if (startup != versioned_start::gate::waiting) response.AddMember("notices", json(versioned_start::take_notices(), a), a);
            if (startup == versioned_start::gate::open)
            {
                static const auto started = []
                {
                    launcher_update::cleanup();
                    if (utils::flags::has_flag("-trial"))
                        try { show23::update_shortcuts(false); } catch (...) {}
                    return true;
                }();
                (void)started;
            }
        });
    }
}
