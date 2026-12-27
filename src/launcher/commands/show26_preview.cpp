#include "std_include.hpp"
#include "show26_preview.hpp"
#include "downloaded_zip_commands.hpp"
#include "game_channel_commands.hpp"
#include "support_commands.hpp"

#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "games/show26.hpp"
#include "games/start_over.hpp"
#include "games/show26_card_progress.hpp"
#include "games/show26_careers.hpp"
#include "games/show26_install.hpp"
#include "games/show26_prepare_progress.hpp"
#include "games/show26_progress.hpp"
#include "games/show26_cache.hpp"
#include "games/save_quiet.hpp"
#include "mod_commands.hpp"
#include "mods/game_mods.hpp"
#include "show23/child_process.hpp"
#include "show23/player_name.hpp"
#include "tools/checked_download.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/release_source.hpp"
#include "updater/show26_packages.hpp"
#include "updater/show26_sets.hpp"
#include "presence/presence.hpp"
#include "versioned_start.hpp"

#include <utils/flags.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <utils/logger.hpp>
#include <utils/named_mutex.hpp>
#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <versions/records.hpp>

#include <charconv>
#include <map>
#include <thread>

namespace commands::show26_preview
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        namespace packages = show26_packages;
        namespace sets = show26_sets;
        namespace persistent = show26_install;
        using show26::release_repo;
        using release_channel::channel;
        using utils::string::path_to_utf8;
        using utils::string::utf8_to_path;
        using namespace std::chrono_literals;

        // The play script supplies network and input settings to its children. Ignore the caller's
        // Python configuration here, including for the server Python that the script starts.
        constexpr std::array server_environment{
            games::server_variable{L"PYTHONUTF8", L"1"},
            games::server_variable{L"PYTHONNOUSERSITE", L"1"},
            games::server_variable{L"PYTHONDONTWRITEBYTECODE", L"1"}};
        constexpr auto server_ignored_prefix = L"PYTHON";

        enum class task { none, setup, verify, cards, play, download, update, restore, cleanup,
            render_probe, render, check_cards, verify_cards, repair_cards, reset, put_back, rebuild_cache, tokens, count };
        enum class step { check, download, verify, prepare, carry, finish };
        struct outcome
        {
            std::string message{}, log{}, confirm_fresh{}, previous_version{};
            bool cards_complete{};
            std::vector<std::string> metadata_acceptances{};
            std::string prepare_details{};
            downloaded_zip::result import_error{};
            std::optional<DWORD> exit_code{};
            // Play uses play.<code>. Setup and Update supply the full key and, if needed, the saved path.
            std::string code{}, path{};
            std::vector<game_mods::skipped_pack> skipped;
            show26::play_diagnostic play_diagnostic{};
            bool file_warning{};
            std::string card_report{}, card_install{};
            bool repair_cards{};
            start_over::result reset{};
        };
        struct selection
        {
            fs::path dump, runtime;
            std::string run_id, version, fingerprint;

            fs::path run() const { return runtime / "out" / ("launcher-" + run_id); }
        };
        using card_notice_install = std::pair<fs::path, fs::path>;
        struct online_card_log
        {
            fs::path run;
            card_notice_install install;
        };

        std::mutex mutex;
        task active{};
        std::array<outcome, static_cast<std::size_t>(task::count)> results;
        const char* phase = "idle";
        // What the page's bar shows once a download is there: unpacking it, then Prepare (Set up, Update, Restore).
        enum class work_stage { none, unpacking, preparing };
        struct work_state
        {
            work_stage stage{};
            std::string version;
            std::uint64_t done{}, total{}; // unpacked bytes
            std::optional<show26::prepare_position> prepared; // empty while Prepare says nothing
        };
        work_state work;
        step setup_step{};
        bool setup_done{}, setup_cancelled{}, setup_carry{};
        bool setup_offer{};
        const char* cards_result = "";
        std::map<card_notice_install, show26::card_use_notice> card_use_notices;
        std::optional<card_notice_install> play_notice_install;
        show23::card_progress cards_progress;
        std::optional<std::uint64_t> pictures_saved;
        std::chrono::steady_clock::time_point cards_started;
        std::string card_verify_progress;
        bool card_repair_verifying{};
        std::uint64_t bytes_done{}, bytes_total{};
        double bytes_per_second{};
        std::optional<std::uint64_t> kept_bytes;
        std::optional<channel> checked_channel;
        std::optional<packages::offer> offered_package;
        std::optional<sets::offer> offered_set;
        std::uint64_t missing_parts{};
        std::optional<unsigned> legacy_review;
        fs::path held_review;
        bool checked_cleanup{}, retry_cleanup{};
        std::optional<bool> archived_saves;
        constexpr auto cleanup_notice = "show26-cleanup-removed";
        constexpr auto progress_line = "show26-progress-line";
        constexpr auto tokens_notice = "show26-tokens-notice"; // what the page has to say after an interruption
        constexpr auto progress_stays = "show26-progress-stays";
        persistent::selection_error channel_error;
        // The newest release needs a newer launcher: its version and min_launcher.
        std::string needs_version, needs_launcher;
        // The version a running Restore leaves (recorded as declined when it succeeds).
        std::string restore_left;
        downloaded_zip::result channel_import_error{};
        bool unpublished{};
        std::string render_fingerprint;
        show26::render_support render_capabilities;
        bool render_requires_carry{};
        std::optional<show26::render_size> pending_render;
        bool render_waiting_for_play{};
        std::stop_source play_stop;
        // The last Play and everything it started are known to have ended.
        std::atomic_bool play_ended{};
        // The opposite: something of it may still run and write. Until a later Play ends properly, no copies.
        std::atomic_bool play_unsure{};
        cef::cef_ui* play_ui{};
        // Discord presence's elapsed timer starts when the player pressed Play.
        std::int64_t play_started_at{};
        presence::show26_mode::source play_presence;
        std::jthread worker;
        std::atomic_bool closing{};
        update_notice::check_window checks;
        bool checking_channel{}, check_failed{}, check_note{};
        std::jthread check_worker;
        std::string checked_render_fingerprint;
        // A probe without an answer is asked again a few times before the package counts as checked.
        std::string failed_render_fingerprint;
        unsigned failed_render_probes{};
        std::chrono::steady_clock::time_point next_render_probe{};
        std::string probing_render_fingerprint;
        std::jthread render_probe_worker;
        // The careers for Settings. They are read on their own thread, never while a task may use the run: an
        // operation waits for careers_reading, and a reader that comes later sees that one is active.
        struct careers_view
        {
            fs::path run;
            std::vector<show26_careers::career> list;
            bool read{}, reading{}, playing{};
            // How the last look at an interrupted change ended, and when.
            show26_careers::ended last{};
            std::chrono::steady_clock::time_point looked{};
        };
        careers_view careers;
        std::mutex careers_reading;
        std::jthread careers_worker;

        std::string field(const rapidjson::Value& object, const char* key)
        {
            if (!object.IsObject()) return {};
            const auto item = object.FindMember(key);
            if (item == object.MemberEnd() || !item->value.IsString()) return {};
            return {item->value.GetString(), item->value.GetStringLength()};
        }

        void add_text(rapidjson::Value& value, const char* key, std::string_view text,
            rapidjson::Document::AllocatorType& allocator)
        {
            value.AddMember(rapidjson::StringRef(key),
                rapidjson::Value(text.data() ? text.data() : "", static_cast<rapidjson::SizeType>(text.size()), allocator),
                allocator);
        }

        void add_work(rapidjson::Document& response)
        {
            if (work.stage == work_stage::none) return;
            auto& a = response.GetAllocator();
            const bool unpacking = work.stage == work_stage::unpacking;
            rapidjson::Value value(rapidjson::kObjectType);
            add_text(value, "stage", unpacking ? "unpacking" : "preparing", a);
            add_text(value, "version", work.version, a);
            if (unpacking)
            {
                value.AddMember("done", work.done, a);
                value.AddMember("total", work.total, a);
            }
            else if (work.prepared)
            {
                value.AddMember("percent", work.prepared->percent, a);
                value.AddMember("step", work.prepared->step, a);
            }
            response.AddMember("work", value, a);
        }

        void add_card_use_notice(rapidjson::Document& response, const card_notice_install& install)
        {
            auto& a = response.GetAllocator();
            rapidjson::Value notice;
            if (const auto found = card_use_notices.find(install); found != card_use_notices.end())
            {
                const auto& value = found->second;
                notice.SetObject();
                add_text(notice, "reason", value.reason, a);
                if (!value.first.empty()) add_text(notice, "first", value.first, a);
                if (!value.second.empty()) add_text(notice, "second", value.second, a);
            }
            response.AddMember("cardUseNotice", notice, a);
        }

        fs::path data_root() { return utils::properties::get_appdata_path(); }
        fs::path cache_root() { return game_channel::packages_root(); }
        fs::path install_root() { return persistent::root(data_root()); }
        std::string launcher_version() { return launcher_update::running_version(); }

        bool card_check_task(const task operation)
        {
            return operation == task::check_cards || operation == task::verify_cards || operation == task::repair_cards;
        }

        fs::path managed_card_state(const fs::path& root) { return root / "launcher-card-state.txt"; }
        std::string card_install_key(const fs::path& dump) { return versions::sha256(path_to_utf8(dump)); }

        bool reset_card_state(const fs::path& record, const fs::path& dump)
        {
            // Release the file pin before replacing the record.
            const bool present = paths::inspect(record, true).present;
            return !present || show26::write_card_state(record, card_install_key(dump), show26::card_state::unknown);
        }

        fs::path legacy_card_import_record(const selection& selected)
        {
            return data_root() / "user" / ("show26-card-import-" + selected.run_id + ".json");
        }

        fs::path legacy_card_state(const selection& selected)
        {
            auto record = legacy_card_import_record(selected);
            return record.replace_extension(".state");
        }

        // Compare the two live catalogue files. The publisher tool logs the last page
        // before publishing these, and publishes them before it starts on pictures.
        auto card_catalogue_revision(const fs::path& catalogue)
        {
            std::array<std::optional<std::array<DWORD, 4>>, 2> revision;
            const std::array names{"manifest.json", "items-mlb_card.json"};
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                const auto file = paths::inspect(catalogue / names[i], true, true, true);
                BY_HANDLE_FILE_INFORMATION info{};
                if (file.present && !file.pins.empty() && GetFileInformationByHandle(file.pins.back().get(), &info))
                    revision[i] = std::array{info.nFileIndexHigh, info.nFileIndexLow,
                        info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime};
            }
            return revision;
        }

        outcome card_fetch_finished(const fs::path& record, const show26::card_content& previous,
            const show26::card_content& current, const std::string& log, const card_notice_install& install)
        {
            if (current.imported && !show26::write_card_import(record, previous, current))
                return {"Show 26 finished downloading cards, but could not save the import status.", log};
            std::lock_guard lock(mutex);
            card_use_notices.erase(install);
            return {{}, {}, {}, {}, true};
        }

        show26::render_size saved_render_size()
        {
            return show26::parse_render_size(utils::properties::load(property_keys::SHOW26_RENDER_SIZE).value_or(""))
                .value_or(show26::render_size::full);
        }

        std::string_view render_name(show26::render_size size)
        {
            return show26::render_sizes[static_cast<unsigned>(size)];
        }

        // A render size the launcher picked for the card ("900p 6144"), and whether Settings showed the note.
        constexpr auto render_auto_property = "show26-render-size-auto";
        constexpr auto render_auto_seen_property = "show26-render-size-auto-seen";

        // Once, for a player who never chose a render size: save the card's size as if it was chosen.
        void choose_first_render_size(const show26::render_support& support, const bool requires_carry,
            const utils::gpu::detection& card)
        {
            const auto size = show26::first_render_size(utils::properties::load(property_keys::SHOW26_RENDER_SIZE),
                support, requires_carry, card);
            if (!size) return;
            const std::string name(render_name(*size));
            utils::properties::store(property_keys::SHOW26_RENDER_SIZE, name);
            utils::properties::store(render_auto_property, name + " " + std::to_string(card.dedicated_mib));
            utils::properties::store(render_auto_seen_property, "");
            utils::logger::write("Show 26 render size set automatically to {} for {}, {} MB", name, card.name,
                card.dedicated_mib);
        }

        show26::shadow_setting saved_shadow_setting()
        {
            return show26::parse_shadow_setting(utils::properties::load(show26::shadow_property).value_or(""))
                .value_or(show26::shadow_setting::automatic);
        }

        bool offline()
        {
            return utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true";
        }

        constexpr auto channel_property = "show26-runtime-channel";

        std::string channel_setting()
        {
            const auto value = utils::properties::load(channel_property).value_or("");
            return value == "stable" || value == "beta" ? value : std::string{};
        }

        channel selected_channel()
        {
            const auto setting = channel_setting();
            return setting.empty() ? release_source::current_channel() : release_channel::parse_channel(setting);
        }

        struct feed_result
        {
            std::optional<packages::offer> offer;
            std::string error;
            bool unpublished{};
            std::optional<sets::offer> multipart;
            std::string needs_version, needs_launcher;
        };

        feed_result check_feed(const channel selected, const std::stop_token stop)
        {
            if (offline() || stop.stop_requested()) return {};
            const std::string repo = release_repo;
            const bool supports_parts = release_channel::compare(launcher_version(), sets::minimum_launcher) >= 0;
            const auto release = release_source::resolve_show26(selected, supports_parts);
            if (!release.chosen) return {{}, release.error, release.unpublished};
            const auto& chosen = *release.chosen;
            const auto url_for = [&](const std::string& name, const std::uint64_t limit)
            {
                const auto* asset = chosen.find(name);
                if (!asset || !asset->size || asset->size > limit || !release_source::allowed_download_url(asset->url, repo))
                    return std::string{};
                return release_source::file_url(repo, chosen, name);
            };
            const std::string index(packages::index_for(chosen, supports_parts));
            const bool multipart = index != packages::set_file;
            const auto index_url = url_for(index, packages::manifest_limit);
            if (index_url.empty()) return {{}, std::string("The release has no usable ") + index + "."};
            std::string json;
            const auto response = utils::http::get_data_stream(index_url, {}, {}, {},
                [&](const char* bytes, std::size_t count)
                {
                    if (stop.stop_requested() || count > packages::manifest_limit - json.size()) return false;
                    json.append(bytes, count);
                    return true;
                }, [&] { return stop.stop_requested(); }, 20, 0);
            if (!response) return {{}, std::string("Could not reach the release for ") + index + "."};
            if (response->code != CURLE_OK || response->response_code != 200)
                return {{}, std::format("Could not download {} (HTTP {}, {}).", index,
                    response->response_code, curl_easy_strerror(response->code))};
            if (!release_channel::holds(*chosen.find(index), json))
                return {{}, std::string("Could not download ") + index + "."};
            if (multipart)
            {
                auto set = sets::parse(json, index);
                if (!set) return {{}, "Invalid Show 26 index: " + index + "."};
                std::string needs;
                if (auto error = sets::offer_error(*set, chosen, selected, launcher_version(), &needs); !error.empty())
                    return {{}, std::move(error), false, {}, needs.empty() ? std::string{} : set->version, needs};
                std::vector<std::string> urls;
                for (const auto& part : set->parts)
                {
                    auto url = url_for(part.name, part.size);
                    if (url.empty()) return {{}, "A Show 26 part URL does not match the release repository."};
                    urls.push_back(std::move(url));
                }
                return {{}, {}, false, sets::offer{std::move(*set), std::move(json), std::move(urls), chosen.tag}};
            }
            auto set = packages::parse(json);
            if (!set) return {{}, "Expected a schema 1 show26-set.json with unique, known fields."};
            std::string needs;
            if (auto error = packages::offer_error(*set, chosen, selected, launcher_version(), &needs); !error.empty())
                return {{}, std::move(error), false, {}, needs.empty() ? std::string{} : set->version, needs};
            auto zip = url_for(set->name, set->size);
            if (zip.empty()) return {{}, "The Show 26 ZIP URL does not match the release repository."};
            return {packages::offer{std::move(*set), std::move(json), std::move(zip), chosen.tag}};
        }

        void store_check(channel selected, feed_result result, const bool stopped, const bool show_failure = false)
        {
            const auto missing = result.multipart ? sets::missing_bytes(cache_root(), result.multipart->set) : 0;
            update_notice::entry notice{selected, {}, {}, 0, update_notice::now_ms()};
            if (result.multipart)
            {
                notice.version = result.multipart->set.version;
                notice.size = missing;
            }
            else if (result.offer)
            {
                notice.version = result.offer->set.version;
                notice.size = packages::missing_bytes(cache_root(), result.offer->set);
            }
            else
            {
                notice.version = result.needs_version;
                notice.needs_launcher = result.needs_launcher;
            }
            std::lock_guard lock(mutex);
            check_failed = stopped || offline() || !game_channel_commands::store_notice(show26::key, notice,
                result.multipart.has_value() || result.offer.has_value(), result.unpublished);
            check_note = check_failed && show_failure;
            if (check_failed)
            {
                utils::logger::write("Show 26 update check: {}", result.error);
                return;
            }
            checked_channel = selected;
            offered_package = std::move(result.offer);
            offered_set = std::move(result.multipart);
            missing_parts = missing;
            channel_error = {std::move(result.error), {}, {}};
            needs_version = std::move(result.needs_version);
            needs_launcher = std::move(result.needs_launcher);
            channel_import_error = {};
            unpublished = result.unpublished;
        }

        // Feed checks can outlive Play's short wait. Only Play may start while a check is in flight.
        // Called with the state locked.
        void start_check(const channel selected, const bool show_failure, const std::int64_t now)
        {
            if (check_worker.joinable()) check_worker.join();
            check_worker = std::jthread([selected, show_failure](const std::stop_token stop)
            {
                try { store_check(selected, check_feed(selected, stop), stop.stop_requested(), show_failure); }
                catch (const std::exception& error)
                {
                    std::lock_guard lock(mutex);
                    check_failed = true;
                    check_note = show_failure;
                    utils::logger::write("Show 26 update check: {}", error.what());
                }
                std::lock_guard lock(mutex);
                checking_channel = false;
            });
            checks.last_attempt = now;
            checking_channel = true;
        }

        void advance(step next)
        {
            std::lock_guard lock(mutex);
            setup_step = next;
        }

        packages::result fetch_package(const packages::offer& offer, const fs::path& current, const std::stop_token stop,
                                       const bool setup, const std::span<const fs::path> files = {})
        {
            if (setup) advance(step::download);
            if (!files.empty())
            {
                const std::array assets{downloaded_zip::asset{offer.set.name, offer.set.sha256, offer.set.size}};
                const auto imported = downloaded_zip::import(packages::download_folder(cache_root()), assets,
                    files, [&] { return stop.stop_requested(); });
                if (imported != downloaded_zip::result::ok) return {{}, {}, imported};
            }
            const auto result = packages::fetch(cache_root(), offer, offline(), current, {
                [setup](const auto done, const auto total, const double speed)
                {
                    std::lock_guard lock(mutex);
                    if (setup && !done) setup_step = step::download;
                    bytes_done = done;
                    bytes_total = total;
                    bytes_per_second = speed;
                }, [&] { return stop.stop_requested() || offline(); },
                [setup] { if (setup) advance(step::verify); }
            }, files.empty() ? checked_download::download_file : nullptr);
            std::lock_guard lock(mutex);
            kept_bytes.reset();
            return result;
        }

        packages::result fetch_set(const sets::offer& offer, const std::stop_token stop, const bool setup,
                                   const std::span<const fs::path> files = {})
        {
            if (setup) advance(step::download);
            if (!files.empty())
            {
                const auto imported = downloaded_zip::import(sets::download_folder(cache_root()),
                    downloaded_zip::assets(offer.set.parts), files, [&] { return stop.stop_requested(); });
                if (imported != downloaded_zip::result::ok)
                {
                    const auto missing = sets::missing_bytes(cache_root(), offer.set);
                    std::lock_guard lock(mutex);
                    kept_bytes.reset();
                    missing_parts = missing;
                    return {{}, {}, imported};
                }
            }
            const auto result = sets::fetch(cache_root(), offer, {
                [&](std::uint64_t done, std::uint64_t total, double speed)
                {
                    std::lock_guard lock(mutex);
                    bytes_done = done;
                    bytes_total = total;
                    bytes_per_second = speed;
                }, [&] { return stop.stop_requested(); },
                [&]
                {
                    if (setup) advance(step::verify);
                    std::lock_guard lock(mutex);
                    work = {work_stage::unpacking, offer.set.version};
                },
                [](const std::uint64_t done, const std::uint64_t total)
                {
                    std::lock_guard lock(mutex);
                    work.done = done;
                    work.total = total;
                }
            }, files.empty() ? checked_download::download_file : nullptr);
            const auto missing = result.error.empty() ? 0 : sets::missing_bytes(cache_root(), offer.set);
            std::lock_guard lock(mutex);
            // A download is over with its task, so that the page doesn't read "downloading" once more in between.
            if (setup) work = {};
            kept_bytes.reset();
            missing_parts = missing;
            return result;
        }

        rapidjson::Document selection_record()
        {
            const auto bytes = versions::read_record(data_root() / "user" / "show26.json", 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            return doc;
        }

        selection selection_from(const rapidjson::Value& value)
        {
            const auto id = field(value, "run");
            if (id.size() != 16 || id.find_first_not_of("0123456789abcdef") != id.npos) return {};
            return {utf8_to_path(field(value, "dump")), utf8_to_path(field(value, "runtime")), id,
                field(value, "version"), field(value, "fingerprint")};
        }

        selection read_selection() { return selection_from(selection_record()); }

        selection read_previous(const std::string& version)
        {
            const auto doc = selection_record();
            if (!doc.IsObject() || !doc.HasMember("history") || !doc["history"].IsObject()) return {};
            const auto entry = doc["history"].FindMember(version.c_str());
            return entry == doc["history"].MemberEnd() ? selection{} : selection_from(entry->value);
        }

        bool save_selection(const selection& value)
        {
            const auto parent = paths::ensure_directory(data_root() / "user");
            rapidjson::Document doc(rapidjson::kObjectType);
            auto& a = doc.GetAllocator();
            const auto write = [&](rapidjson::Value& object, const selection& selected)
            {
                add_text(object, "dump", path_to_utf8(selected.dump), a);
                add_text(object, "runtime", path_to_utf8(selected.runtime), a);
                add_text(object, "run", selected.run_id, a);
                add_text(object, "version", selected.version, a);
                add_text(object, "fingerprint", selected.fingerprint, a);
            };
            auto previous = selection_record();
            rapidjson::Value history(rapidjson::kObjectType);
            if (previous.IsObject() && previous.HasMember("history") && previous["history"].IsObject())
                history.CopyFrom(previous["history"], a);
            const auto prior = selection_from(previous);
            if (!prior.run_id.empty() && versions::valid_version(prior.version) && prior.version != value.version)
            {
                history.RemoveMember(prior.version.c_str());
                rapidjson::Value item(rapidjson::kObjectType);
                write(item, prior);
                rapidjson::Value key(prior.version.c_str(), a);
                history.AddMember(key, item, a);
            }
            history.RemoveMember(value.version.c_str());
            doc.AddMember("history", history, a);
            if (prior.version == value.version && !prior.run_id.empty() && prior.run_id != value.run_id)
            {
                rapidjson::Value rollback(rapidjson::kObjectType);
                write(rollback, prior);
                doc.AddMember("previousRender", rollback, a);
            }
            else if (prior.version == value.version && previous.HasMember("previousRender"))
                doc.AddMember("previousRender", rapidjson::Value(previous["previousRender"], a), a);
            write(doc, value);
            rapidjson::StringBuffer output;
            rapidjson::Writer<rapidjson::StringBuffer> writer(output);
            doc.Accept(writer);
            return paths::atomically_write(parent, "show26.json", {output.GetString(), output.GetSize()});
        }

        bool overlaps(const fs::path& a, const fs::path& b)
        {
            return paths::contains(a, b) || paths::contains(b, a);
        }

        bool same_path(const fs::path& a, const fs::path& b)
        {
            return paths::contains(a, b) && paths::contains(b, a);
        }

        bool managed_package(const fs::path& root, std::string_view version)
        {
            return !root.empty() && ((same_path(root, packages::folder(cache_root(), version)) &&
                packages::cached(cache_root(), version).has_value()) ||
                (same_path(root, sets::folder(cache_root(), version)) && sets::cached(cache_root(), version).has_value()));
        }

        std::string check_dump(const fs::path& dump, std::vector<show23::finding>& findings)
        {
            auto metadata = versions::read_record(dump / "sce_sys" / "param.json", 1024 * 1024);
            if (metadata.starts_with("\xef\xbb\xbf")) metadata.erase(0, 3);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(metadata.data(), metadata.size());
            const bool metadata_ok = field(doc, "titleId") == show26::title_id &&
                field(doc, "contentVersion") == show26::game_version;
            findings.push_back({"show26.dump.metadata", metadata_ok ? show23::finding_state::passed : show23::finding_state::failed,
                {{"reason", std::string(metadata_ok ? "" : "metadataMismatch")},
                 {"titleId", std::string(show26::title_id)}, {"version", std::string(show26::game_version)}}});
            if (!metadata_ok)
                return "Choose the PS5 app0 folder for PPSA30630, version 01.018.000 (see sce_sys/param.json).";
            const auto executable = paths::inspect(dump / "eboot.bin");
            const bool executable_ok = executable.error == paths::path_error::none && executable.present && !executable.directory;
            findings.push_back({"show26.dump.executable", executable_ok ? show23::finding_state::passed : show23::finding_state::failed,
                {{"reason", std::string(executable_ok ? "" : "executableUnavailable")}}});
            if (!executable_ok)
                return "The PS5 app0 folder is missing eboot.bin.";
            return {};
        }

        packages::result setup_package(const selection& current, const fs::path& requested, const std::string& version,
            const std::stop_token stop, std::string_view download_version, const std::span<const fs::path> files)
        {
            if (!files.empty())
            {
                std::optional<sets::offer> multipart;
                std::optional<packages::offer> legacy;
                {
                    std::lock_guard lock(mutex);
                    if (checked_channel != selected_channel() || offline())
                        return {{}, "The Show 26 release offer changed. Check for updates again."};
                    if (offered_set && offered_set->set.version == download_version) multipart = offered_set;
                    if (offered_package && offered_package->set.version == download_version) legacy = offered_package;
                    setup_offer = multipart || legacy;
                }
                if (multipart) return fetch_set(*multipart, stop, true, files);
                if (legacy) return fetch_package(*legacy, current.runtime, stop, true, files);
                return {{}, "The Show 26 release offer changed. Check for updates again."};
            }
            if (!requested.empty()) return {requested, {}};
            const auto root = cache_root();
            const auto channel = selected_channel();
            const auto launcher = launcher_version();
            if (!version.empty())
            {
                const auto set = sets::cached(root, version);
                if (set && (channel == release_channel::channel::beta || set->channel == channel) &&
                    release_channel::compare(launcher, set->min_launcher) >= 0)
                    return {sets::folder(root, version), {}};
                const auto cached = packages::cached(root, version);
                if (!cached || (channel == release_channel::channel::stable && cached->set.channel != channel) ||
                    release_channel::compare(launcher, cached->set.min_launcher) < 0)
                    return {{}, "The selected Show 26 package is no longer available on this channel."};
                return {packages::folder(root, version), {}};
            }
            if (!current.runtime.empty() && show26::read_package(current.runtime).error.empty())
                return {current.runtime, {}};
            const auto cached = packages::newest(root, channel, launcher);
            if (const auto set = sets::newest(root, channel, launcher);
                set && (!cached || release_channel::compare(set->version, cached->set.version) >= 0))
                return {sets::folder(root, set->version), {}};
            if (cached) return {packages::folder(root, cached->set.version), {}};
            if (offline())
                return {{}, "No Show 26 package is available offline. Choose an extracted package folder."};
            advance(step::download);
            auto checked = check_feed(channel, stop);
            auto offer = checked.offer;
            auto multipart = checked.multipart;
            auto error = checked.error;
            store_check(channel, std::move(checked), stop.stop_requested());
            if (stop.stop_requested()) return {{}, "cancelled"};
            {
                std::lock_guard lock(mutex);
                setup_offer = offer || multipart;
            }
            if (multipart) return fetch_set(*multipart, stop, true);
            if (!offer)
                return {{}, error.empty() ? "No Show 26 package is published for this channel." : std::move(error)};
            return fetch_package(*offer, current.runtime, stop, true);
        }

        bool prepared(const selection& selected)
        {
            if (selected.run_id.empty()) return false;
            const auto stamp = versions::read_record(selected.run() / "preview26.json", 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag>(stamp.data(), stamp.size());
            if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return false;
            const auto& inputs = doc["inputs"];
            const auto h2h = inputs.FindMember("h2h");
            return field(inputs, "title") == show26::title_id && field(inputs, "version") == show26::game_version &&
                h2h != inputs.MemberEnd() && h2h->value.IsFalse() &&
                same_path(utf8_to_path(field(inputs, "dump")), selected.dump);
        }

        bool regular(const fs::path& path)
        {
            const auto entry = paths::inspect(path);
            return entry.error == paths::path_error::none && entry.present && !entry.directory && entry.links == 1;
        }

        bool prepared_images(const selection& selected)
        {
            return regular(selected.run() / "app.exe") && regular(selected.run() / "app-online.exe");
        }

        bool carried(const fs::path& run, const selection* legacy = nullptr, const std::string_view current = {})
        {
            const auto bytes = versions::read_record(run / "carry-over.json", 1024 * 1024);
            rapidjson::Document receipt;
            receipt.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            const auto accepted = receipt.IsObject() && !receipt.HasParseError() && field(receipt, "result") == "ok" &&
                std::count_if(receipt.MemberBegin(), receipt.MemberEnd(), [](const auto& member)
                {
                    return std::string_view(member.name.GetString(), member.name.GetStringLength()) == "result";
                }) == 1;
            if (!accepted || !legacy) return accepted;
            return receipt.HasMember("schema") && receipt["schema"].IsUint() && receipt["schema"].GetUint() == 1 &&
                receipt.HasMember("files") && receipt["files"].IsArray() &&
                field(receipt, "from_package_version") == legacy->version && field(receipt, "to_package_version") == current &&
                same_path(utf8_to_path(field(receipt, "from_run")), legacy->run());
        }

        outcome setup_success(const fs::path& run)
        {
            auto metadata = show26::read_metadata_acceptances(run);
            if (!metadata)
                utils::logger::write("Show 26 Prepare: could not read metadata acceptances from preview26.json.");
            else if (metadata->empty())
                utils::logger::write("Show 26 Prepare: preview26.json has no metadata acceptances.");
            outcome result;
            if (metadata) result.metadata_acceptances = std::move(*metadata);
            return result;
        }

        std::string prepare_log_tail(const fs::path& run)
        {
            const auto file = paths::inspect(run / "prepare.log", false, true);
            if (file.error != paths::path_error::none || !file.present || file.directory || file.links != 1) return {};
            constexpr std::uint64_t limit = 8192;
            const auto count = std::min(file.length, limit);
            std::string tail(static_cast<std::size_t>(count), '\0');
            if (tail.empty() || !paths::read_at(file.pins.back().get(), file.length - count, tail)) return {};
            if (count != file.length)
            {
                const auto newline = tail.find('\n');
                if (newline == tail.npos) return {};
                tail.erase(0, newline + 1);
            }
            while (!tail.empty() && (tail.back() == '\r' || tail.back() == '\n')) tail.pop_back();
            std::replace(tail.begin(), tail.end(), '\0', '?');
            return utils::string::convert(utils::string::convert(tail));
        }

        outcome diagnostic(const fs::path& log, bool preparing, const fs::path& prepare_run)
        {
            outcome result{"The Show 26 preview command failed. See its log.", path_to_utf8(log)};
            std::ifstream file(log, std::ios::binary | std::ios::ate);
            const auto size = file.tellg();
            if (size >= 0)
            {
                // DumpMismatch writes its per-file rows immediately before the Prepare failure summary.
                const std::streamoff limit = prepare_run.empty() ? 8192 : 48 * 1024;
                file.seekg(std::max<std::streamoff>(0, static_cast<std::streamoff>(size) - limit));
                std::string tail(static_cast<std::size_t>(std::min<std::streamoff>(static_cast<std::streamoff>(size), limit)), '\0');
                file.read(tail.data(), static_cast<std::streamsize>(tail.size()));
                tail.resize(static_cast<std::size_t>(file.gcount()));
                auto parsed = show26::read_wrapper_diagnostic(tail, preparing, !prepare_run.empty());
                if (!parsed.message.empty()) result.message = std::move(parsed.message);
                result.metadata_acceptances = std::move(parsed.metadata_acceptances);
                result.prepare_details = std::move(parsed.prepare_details);
            }
            if (!prepare_run.empty() && result.prepare_details.empty()) result.prepare_details = prepare_log_tail(prepare_run);
            return result;
        }

        outcome play_failure(const paths::handle& reader, std::string log, const show26::play_file_check& files)
        {
            outcome result{"The Show 26 preview command failed. See its log.", std::move(log)};
            result.file_warning = files.warning();
            if (!files.private_failure().empty()) result.message = files.private_failure();

            LARGE_INTEGER size{};
            if (!reader || !GetFileSizeEx(reader.get(), &size) || size.QuadPart <= 0) return result;
            // Read one byte before the usual tail to distinguish a complete first line.
            constexpr std::uint64_t limit = 8192;
            const auto length = static_cast<std::uint64_t>(size.QuadPart);
            const auto count = std::min(length, limit + 1);
            std::string tail(static_cast<std::size_t>(count), '\0');
            if (!paths::read_at(reader.get(), length - count, tail)) return result;
            std::string_view remaining = tail;
            if (count > limit)
            {
                const auto first = remaining.find('\n');
                if (first == remaining.npos) return result;
                remaining.remove_prefix(first + 1);
            }
            while (!remaining.empty())
            {
                const auto end = remaining.find('\n');
                auto line = remaining.substr(0, end);
                remaining = end == remaining.npos ? std::string_view{} : remaining.substr(end + 1);
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (!line.starts_with("Play failed:")) continue;
                auto failure = show26::describe_play_file_failure(line, end != line.npos);
                result.message = failure.message.empty() ? std::string(line) : std::move(failure.message);
                result.file_warning |= failure.warning;
            }
            return result;
        }

        std::string last_card_line(HANDLE file, std::size_t limit)
        {
            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) return {};
            const auto length = static_cast<std::uint64_t>(size.QuadPart);
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(
                length, limit + show26::task_log_footer_limit + 3));
            std::string tail(count, '\0');
            if (!paths::read_at(file, length - count, tail)) return {};
            const auto line = show26::last_task_log_line(tail, length == count);
            return line.size() <= limit ? std::string(line) : std::string{};
        }

        std::string_view log_task(task operation, bool preparing)
        {
            switch (operation)
            {
            case task::setup: return "Set up";
            case task::verify: return "Verify Files";
            case task::cards: return "Download cards";
            case task::play: return "Play";
            case task::update: return "Update";
            case task::restore: return "Restore";
            case task::render: return "Change render size";
            case task::check_cards: return "Check cards";
            case task::verify_cards: return "Verify cards";
            case task::repair_cards: return "Repair cards";
            default: return preparing ? "Prepare" : "Check Play";
            }
        }

        outcome invoke(const show26::package& runtime, const fs::path& script,
            std::span<const std::wstring> args, std::stop_token stop_token, task operation = task::none,
            bool keep_log = false, const std::function<void()>& started = {}, bool confirming = false,
            const fs::path& mod_manifest = {}, const fs::path& managed_run = {},
            const std::optional<online_card_log>& card_log = std::nullopt, bool spread_lighting_offered = false,
            const fs::path& save_run = {})
        {
            if (stop_token.stop_requested()) return {};
            const auto logs = paths::ensure_directory(data_root() / "logs" / "show26");
            if (logs.error != paths::path_error::none || !logs.directory) return {"Could not create the Show 26 log folder."};
            const auto log = logs.path / (versions::request_id() + ".log");
            const auto output_path = paths::extended(log);
            const bool diagnose = operation == task::play && script == runtime.play && !managed_run.empty() &&
                !args.empty() && !utils::nt::is_wine_environment();
            // Legacy Play also calls the wrapper with --dry-run, which runs the same start check.
            const bool check_files = script == runtime.play && (operation == task::play ||
                (operation == task::none && !args.empty() && args.front() == L"--dry-run"));
            const bool card_check = operation == task::check_cards || operation == task::verify_cards;
            SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
            const paths::handle output(CreateFileW(output_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &inherited, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            std::optional<show26::card_download_progress> progress;
            paths::handle reader;
            if (operation == task::cards && output)
                progress.emplace(runtime.root, show26::card_download_progress::clock::now(),
                    runtime.multipart ? install_root() / "import-cache" : fs::path{});
            const auto open_reader = [&]
            {
                return paths::handle(CreateFileW(output_path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            };
            if ((progress || check_files || card_check) && output) reader = open_reader();
            std::optional<show26::prepare_log> prepare_output;
            if (script == runtime.prepare && (operation == task::setup || operation == task::update || operation == task::restore))
            {
                // The check before a carry-over is a run of its own: its percent isn't the whole way.
                if (std::find(args.begin(), args.end(), L"--carry-check") == args.end()) prepare_output.emplace(log);
                std::lock_guard lock(mutex);
                work = {work_stage::preparing, runtime.version};
            }
            const auto follow_prepare = [&](const bool succeeded)
            {
                if (!prepare_output) return;
                prepare_output->poll();
                if (succeeded) prepare_output->succeeded();
                std::lock_guard lock(mutex);
                work.prepared = prepare_output->position();
            };
            std::vector<std::wstring> command{L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", script.native()};
            command.insert(command.end(), args.begin(), args.end());
            std::vector<show23::environment_entry> environment;
            for (const auto& [name, value] : server_environment) environment.emplace_back(name, value);
            if (operation == task::play)
            {
                environment.push_back(show26::player_name_environment(show23::load_player_name().name));
                // An override, so it wins over an ANYPS5_FULLSCREEN the launcher inherited.
                environment.push_back(show26::fullscreen_environment(
                    utils::properties::load(property_keys::FULLSCREEN) == "true"));
                // Packages that list shadow_scale always get an explicit value, replacing inherited ones.
                bool shadows{};
                {
                    std::lock_guard lock(mutex);
                    shadows = render_fingerprint == runtime.fingerprint && render_capabilities.shadow_scale;
                }
                if (shadows)
                {
                    const auto setting = saved_shadow_setting();
                    const auto choice = show26::resolve_shadows(setting,
                        setting == show26::shadow_setting::automatic ? utils::gpu::detect() : utils::gpu::detection{});
                    utils::logger::write("Show 26 lighter shadows: {} ({})", choice.on ? "on" : "off", choice.reason);
                    for (auto& entry : show26::shadow_environment(choice)) environment.push_back(std::move(entry));
                }
                if (spread_lighting_offered)
                {
                    const bool spread_lighting = show26::saved_spread_lighting();
                    environment.emplace_back(show26::spread_lighting_variable,
                        show26::spread_lighting_environment(true, spread_lighting));
                    utils::logger::write("Show 26 spread lighting: {}", spread_lighting ? "on" : "off");
                }
                // The pinned overlay manifest, or unset when no enabled pack applies.
                if (!mod_manifest.empty())
                    environment.emplace_back(L"BB_MODS_MANIFEST", mod_manifest.native());
            }
            // Keep script scratch files on the validated launcher side of the dump boundary.
            environment.emplace_back(L"TEMP", logs.path.native());
            environment.emplace_back(L"TMP", logs.path.native());
            show23::child_process child;
            const auto log_path = path_to_utf8(log);
            std::optional<bool> child_stopped;
            unsigned footer_code = 1;
            bool cancelled = false;
            const auto finish_log = utils::finally([&]() noexcept
            {
                // This log is the package's answer, read whole by capabilities(). It must stay as written.
                if (operation == task::render_probe) return;
                try
                {
                    // The original output handle still identifies the same file. Wait for every child writer.
                    const bool ended = child_stopped ? *child_stopped : child.stop();
                    if (operation == task::play)
                    {
                        play_ended = ended;
                        play_unsure = !ended;
                    }
                    if (!output || !ended) return;
                    LARGE_INTEGER size{};
                    if (!SetFilePointerEx(output.get(), {}, &size, FILE_END)) return;
                    auto footer = show26::task_log_footer(log_task(operation, script == runtime.prepare),
                        footer_code, cancelled, closing.load());
                    if (size.QuadPart > 0)
                    {
                        if (!reader) reader = open_reader();
                        char last{};
                        if (!reader || !paths::read_at(reader.get(), size.QuadPart - 1, {&last, 1}) || last != '\n')
                            footer.insert(footer.begin(), '\n');
                    }
                    DWORD written{};
                    WriteFile(output.get(), footer.data(), static_cast<DWORD>(footer.size()), &written, nullptr);
                }
                catch (...) {} // Log output is best effort and cannot change the task result.
            });
            FILETIME launched{};
            if (diagnose) GetSystemTimeAsFileTime(&launched);
            if (!input || !output || !child.start(runtime.python, runtime.root, command, input.get(), output.get(),
                true, environment, server_ignored_prefix, show26::spread_lighting_variable))
                return {"Could not start the Show 26 package's bundled Python.", log_path};

            if (operation == task::play)
            {
                std::lock_guard lock(mutex);
                if (!stop_token.stop_requested())
                {
                    phase = confirming ? "confirming" : "playing";
                    if (!confirming && script == runtime.play)
                        presence::shared().started_show26(play_started_at, play_presence);
                }
            }
            const auto follow_cards = [&](bool finished)
            {
                if (!progress) return;
                if (reader)
                {
                    // Read new bytes only. Keep each poll bounded even if a package logs verbosely.
                    std::array<char, 4096> bytes{};
                    DWORD count{};
                    for (unsigned block = 0; block < 32 &&
                        ReadFile(reader.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count; ++block)
                        progress->append({bytes.data(), count});
                }
                if (finished) progress->finish();
                else progress->sample();
                std::lock_guard lock(mutex);
                cards_progress = progress->contract();
                pictures_saved = progress->pictures_saved();
            };
            show26::play_file_check files;
            bool watch_game = operation == task::play && script == runtime.play && play_ui &&
                utils::properties::load(property_keys::MINIMIZE_ON_PLAY) == "true";
            const auto follow_files = [&](unsigned blocks)
            {
                if (!check_files || !reader) return;
                const bool warned = files.warning();
                std::array<char, 8192> bytes{};
                DWORD count{};
                for (unsigned block = 0; block < blocks &&
                    ReadFile(reader.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count; ++block)
                    files.append({bytes.data(), count});
                if (!warned && files.warning())
                {
                    std::lock_guard lock(mutex);
                    if (!stop_token.stop_requested()) results[static_cast<std::size_t>(task::play)].file_warning = true;
                }
            };
            bool card_log_checked{};
            paths::handle card_log_reader;
            std::chrono::steady_clock::time_point next_card_check{};
            const auto follow_card_notice = [&](bool finished)
            {
                if (!card_log || card_log_checked) return;
                const auto now = std::chrono::steady_clock::now();
                if (!finished && now < next_card_check) return;
                next_card_check = now + 1s;
                if (!card_log_reader) card_log_reader = open_reader();
                if (!card_log_reader) return;
                auto notice = show26::read_play_card_notice(card_log->run, args.back(), card_log_reader.get());
                if (!notice) return;
                card_log_checked = true;
                std::lock_guard lock(mutex);
                if (notice->reason.empty()) card_use_notices.erase(card_log->install);
                else card_use_notices.insert_or_assign(card_log->install, std::move(*notice));
                play_notice_install = card_log->install;
            };
            const auto deadline = std::chrono::steady_clock::now() + (operation == task::check_cards ? 60s : 10s);
            while (child.running() && !stop_token.stop_requested())
            {
                if ((operation == task::render_probe || operation == task::check_cards) &&
                    std::chrono::steady_clock::now() >= deadline)
                {
                    child_stopped = child.stop();
                    return {operation == task::render_probe ? "Show 26 render size capability check timed out." :
                        "The Show 26 card site check timed out.", log_path};
                }
                if (operation == task::verify_cards && reader)
                {
                    constexpr std::string_view prefix = "verify: pictures ";
                    const auto line = last_card_line(reader.get(), 64);
                    if (line.starts_with(prefix))
                    {
                        std::lock_guard lock(mutex);
                        card_verify_progress = line.substr(prefix.size());
                    }
                }
                if (started) started();
                follow_cards(false);
                follow_prepare(false);
                follow_files(16);
                // The wrapper runs preflight before starting the engine. Follow only the live engine
                // reported in this invocation's log and contained in this invocation's process job.
                if (watch_game && files.game_pid())
                {
                    watch_game = false;
                    if (files.game_pid() != child.id())
                        play_ui->watch_game(child.open_job_process(files.game_pid()));
                }
                follow_card_notice(false);
                std::this_thread::sleep_for(100ms);
            }
            if (stop_token.stop_requested())
            {
                cancelled = true;
                if (operation == task::play && !save_run.empty())
                    if (const auto waited = saves::wait_until_quiet({save_run / "_sd", save_run / "_sd_mem", save_run / "download0"},
                        [&] { return !child.running(); }); waited >= 500ms)
                        utils::logger::write("Show 26: Stop waited {} ms for a save", waited.count());
                child_stopped = child.stop();
                if (progress) follow_cards(true);
                follow_card_notice(true);
                return {{}, card_check || progress ? log_path : ""};
            }
            if (started) started();
            follow_cards(true);
            // A transient failure opening the live reader must not lose the final Play error.
            // The original output handle still pins this request's log against replacement.
            if (check_files && !reader) reader = open_reader();
            follow_files(128);
            follow_card_notice(true);
            const auto code = child.exit_code();
            footer_code = code.value_or(1);
            follow_prepare(code == 0);
            if (card_check)
            {
                if (!reader) reader = open_reader();
                const auto report = show26::read_card_check(reader ? last_card_line(reader.get(), show26::card_result_limit) : "",
                    code.value_or(1), operation == task::verify_cards ? show26::card_check::verify : show26::card_check::new_cards);
                outcome result{{}, log_path};
                if (report.IsNull()) result.message = "The Show 26 card check did not finish.";
                else
                {
                    rapidjson::StringBuffer json;
                    rapidjson::Writer<rapidjson::StringBuffer> writer(json);
                    report.Accept(writer);
                    result.card_report.assign(json.GetString(), json.GetSize());
                    result.repair_cards = operation == task::verify_cards && show26::card_check_can_repair(report);
                    result.exit_code = code;
                }
                return result;
            }
            if (code == 0)
            {
                outcome result{{}, keep_log ? log_path : ""};
                result.file_warning = files.warning();
                return result;
            }
            const bool preparing = script == runtime.prepare;
            const auto prepare_run = preparing && operation == task::setup && args.size() >= 2 ? fs::path(args[1]) : fs::path{};
            auto result = check_files ? play_failure(reader, log_path, files) : diagnostic(log, preparing, prepare_run);
            result.exit_code = code;
            if (diagnose && code == 1 && !stop_token.stop_requested())
            {
                FILETIME finished{};
                GetSystemTimeAsFileTime(&finished);
                if (reader)
                    result.play_diagnostic = show26::diagnose_managed_play(managed_run, args.back(), reader.get(),
                        launched, finished);
            }
            return result;
        }

        // One Play's Show 26 mod overlay. The manifest lives in the 26 mods folder, pinned read-only
        // (no other program can change or replace it) until play26 and everything it starts have
        // stopped; then it is deleted. A Play with no enabled pack has an empty path and no manifest.
        struct mod_session
        {
            fs::path manifest;
            std::optional<paths::location> pin;
            std::vector<game_mods::skipped_pack> skipped;

            void close()
            {
                pin.reset();
                if (manifest.empty()) return;
                DeleteFileW(paths::extended(manifest).c_str());
                manifest.clear();
            }

            ~mod_session() { close(); }
        };

        // Revalidates the enabled packs in load order and writes BBMODS1. `busy` reports a pack import
        // still running (Play then refuses); a false return without busy is a whole-overlay refusal.
        bool start_mods(const fs::path& dump, mod_session& session, std::string& error, bool& busy)
        {
            busy = mod_commands::import_active(show26::key);
            if (busy) return false;
            auto overlay = game_mods::build_overlay(install_root(), dump, error, nullptr, show26::key);
            if (!overlay) return false;
            for (const auto& pack : overlay->skipped)
                utils::logger::write("show26: skipped mod {}: {}", pack.name, pack.reason);
            session.skipped = std::move(overlay->skipped);
            if (overlay->manifest.empty()) return true;
            const auto folder = paths::inspect(game_mods::mods_folder(install_root()));
            if (folder.error != paths::path_error::none || !folder.directory)
            {
                error = "The Show 26 mods folder is unsafe.";
                return false;
            }
            const auto name = fs::path(".overlay-" + versions::request_id() + ".txt");
            if (!paths::atomically_write(folder, name, overlay->manifest))
            {
                error = "Could not write the Show 26 mod manifest.";
                return false;
            }
            session.manifest = folder.path / name;
            auto checked = paths::inspect(session.manifest, false, true);
            if (checked.error != paths::path_error::none || !checked.present || checked.directory || checked.links != 1)
            {
                session.close();
                error = "Could not open the Show 26 mod manifest.";
                return false;
            }
            session.pin = std::move(checked);
            return true;
        }

        show26::render_support capabilities(const show26::package& runtime, const std::stop_token stop,
                                            const bool refresh = false)
        {
            {
                std::lock_guard lock(mutex);
                if (!refresh && render_fingerprint == runtime.fingerprint) return render_capabilities;
            }
            const std::array args{std::wstring(L"--capabilities")};
            const auto result = invoke(runtime, runtime.play, args, stop, task::render_probe, true);
            const auto log = utf8_to_path(result.log);
            const auto output = log.empty() ? std::string{} : versions::read_record(log, 4096);
            const bool rejected = result.exit_code == 2 &&
                (output.find("unrecognized arguments: --capabilities") != output.npos ||
                 output.find("the following arguments are required: mode") != output.npos);
            const auto support = show26::read_render_support(runtime.version, result.message.empty() ? output : "", rejected);
            const bool answered = support.recognized() || support.card_checks || support.start_over || support.save_keeper;
            if (!log.empty() && answered)
            {
                std::error_code ignored;
                fs::remove(log, ignored);
            }
            if (!stop.stop_requested())
            {
                std::lock_guard lock(mutex);
                if (answered)
                {
                    render_fingerprint = runtime.fingerprint;
                    render_capabilities = support;
                    render_requires_carry = !runtime.multipart && !runtime.carry_over;
                }
                // The same package cannot change what it offers: an earlier answer stays when one query fails.
            }
            return support;
        }

        void append_render_flags(std::vector<std::wstring>& args, const show26::render_support& support,
                                 show26::render_size size, bool prepare, bool clear_inherited = false)
        {
            auto flags = show26::render_flags(support, size, prepare, clear_inherited);
            args.insert(args.end(), std::make_move_iterator(flags.begin()), std::make_move_iterator(flags.end()));
        }

        outcome prepare_render(const show26::package& runtime, const std::vector<std::wstring>& args,
                               const std::stop_token stop)
        {
            // The package owns the lock, including the interval between validation and committing the run.
            // If a stand-alone Play holds it, retry only the package's explicit lock-conflict result.
            while (!stop.stop_requested())
            {
                {
                    std::lock_guard lock(mutex);
                    render_waiting_for_play = false;
                }
                auto result = invoke(runtime, runtime.prepare, args, stop, task::render);
                if (!result.message.starts_with("Prepare failed: already playing in ")) return result;
                if (!result.log.empty())
                {
                    std::error_code ignored;
                    fs::remove(utf8_to_path(result.log), ignored);
                }
                {
                    std::lock_guard lock(mutex);
                    render_waiting_for_play = true;
                }
                std::this_thread::sleep_for(500ms);
            }
            return {};
        }

        show26::package managed_runtime(const persistent::slot& value)
        {
            auto package = show26::read_package(sets::folder(cache_root(), value.version));
            if (!sets::cached(cache_root(), value.version) || !package.multipart || package.fingerprint != value.fingerprint)
                package.error = "The selected Show 26 set is missing or its package identity changed.";
            return package;
        }

        std::string runtime_verification(const show26::package& runtime, const task operation)
        {
            if (operation == task::cards)
                return show26::verify_package(runtime, {runtime.root / "server/card_import26.py",
                    runtime.root / "server/card_art26.py", runtime.root / "server/card_art_runtime.py"});
            if (runtime.multipart)
                return show26::verify_package(runtime, {runtime.root / "runtime/relinker.exe",
                    runtime.root / "runtime/tools/cert_write.exe", runtime.root / "runtime/tools/gen_key.exe",
                    runtime.root / "server/olserver.py"});
            return show26::verify_package(runtime);
        }

        std::vector<std::wstring> prepare_args(const fs::path& dump, const fs::path& root, const wchar_t* action)
        {
            return {dump.native(), (root / "run").native(), action, L"--import-cache", (root / "import-cache").native()};
        }

        outcome run_card_check(const show26::package& runtime, const fs::path& dump, const fs::path& run,
            const fs::path& cache, const fs::path& record, const task operation, const std::stop_token stop)
        {
            const auto install = card_install_key(dump);
            const auto identity = path_to_utf8(record) + '\n' + install + '\n' + runtime.fingerprint;
            if (operation == task::repair_cards)
            {
                {
                    std::lock_guard lock(mutex);
                    const auto& verify = results[static_cast<std::size_t>(task::verify_cards)];
                    if (cache.empty() || !verify.repair_cards || verify.card_install != identity)
                        return {"Verify the Show 26 card files before repairing them."};
                }
                // Use the prepared render size and the package's normal offline preparation.
                auto args = prepare_args(dump, run.parent_path(), L"--update-in-place");
                const auto height = show26::prepared_render_size(run);
                append_render_flags(args, capabilities(runtime, stop), height, true, height != show26::render_size::full);
                const auto repair = invoke(runtime, runtime.prepare, args, stop, operation, true);
                if (!repair.message.empty() || stop.stop_requested()) return repair;
                std::lock_guard lock(mutex);
                card_repair_verifying = true;
            }
            const bool verify = operation != task::check_cards;
            std::vector<std::wstring> args{dump.native(), run.native()};
            if (!cache.empty()) args.insert(args.end(), {L"--import-cache", cache.native()});
            args.emplace_back(verify ? L"--verify-cards" : L"--check-new-cards");
            auto result = invoke(runtime, runtime.prepare, args, stop, verify ? task::verify_cards : task::check_cards, true);
            if (verify && result.exit_code && !stop.stop_requested())
            {
                const auto state = *result.exit_code == 0 ? show26::card_state::complete : show26::card_state::incomplete;
                if (!show26::write_card_state(record, install, state))
                    return {"Could not save the Show 26 card status.", result.log};
                result.card_install = identity;
                result.repair_cards &= !cache.empty();
            }
            return result;
        }

        outcome fetch_cards_with_state(const show26::package& runtime, const std::vector<std::wstring>& args,
            const fs::path& dump, const fs::path& record, const fs::path& catalogue, const std::stop_token stop)
        {
            const auto install = card_install_key(dump);
            const auto earlier = show26::read_card_state(record, install);
            const auto revision = card_catalogue_revision(catalogue);
            if (!show26::write_card_state(record, install, show26::card_state::incomplete))
                return {"Could not save the Show 26 card status."};
            auto result = invoke(runtime, runtime.prepare, args, stop, task::cards, true);
            if (result.message.empty() && !stop.stop_requested())
            {
                if (!show26::write_card_state(record, install, show26::card_state::complete))
                    return {"Could not save the Show 26 card status.", result.log};
            }
            else if (revision == card_catalogue_revision(catalogue))
            {
                if (!show26::write_card_state(record, install, earlier))
                    return {"Could not restore the Show 26 card status.", result.log};
                if (!stop.stop_requested() && result.exit_code) result.code = "listFailed";
            }
            return result;
        }

        void managed_render_flags(std::vector<std::wstring>& args, const show26::render_support& support,
                                  show26::render_size size, const fs::path& root)
        {
            const auto inherited = show26::prepared_render_size(root / "run") != show26::render_size::full;
            append_render_flags(args, support, size, true, inherited);
        }

        void clean_managed(const fs::path& root, const bool keep_newer)
        {
            const auto result = persistent::cleanup(root, cache_root(), keep_newer);
            std::lock_guard lock(mutex);
            retry_cleanup = result.retry;
            checked_cleanup = true;
            if (!result.kept) return;
            kept_bytes = result.kept;
            archived_saves = persistent::has_archives(root);
            legacy_review = result.review;
            held_review = result.held;
            utils::properties::store("show26-legacy-review", std::to_string(result.review));
            if (result.removed)
            {
                const auto prior = utils::properties::load(cleanup_notice).value_or("");
                std::uint64_t total{};
                if (std::from_chars(prior.data(), prior.data() + prior.size(), total).ec != std::errc{}) total = 0;
                utils::properties::store(cleanup_notice, std::to_string(total + result.removed));
            }
        }

        outcome stage_managed(const fs::path& root, persistent::selection state, const selection& legacy,
                              const fs::path& dump, const show26::package& runtime, const task operation,
                              const bool fresh, const std::stop_token stop)
        {
            if (const auto error = persistent::check_selection(state, &dump); !error.code.empty())
                return {.message = error.message, .code = error.code, .path = error.path};
            if (state.selected() && state.selected().version != runtime.version &&
                release_channel::compare(runtime.version, state.selected().version) <= 0)
                return {"Use Restore previous to switch to an earlier Show 26 set."};
            if (operation == task::setup) advance(step::prepare);
            const auto run = root / "run";
            bool migrate{};
            {
                const auto selection_path = paths::inspect(root / "selection.json", true);
                if (selection_path.error != paths::path_error::none)
                    return {"The Show 26 install selection path is unsafe."};
                migrate = !fresh && !legacy.run_id.empty() && !selection_path.present;
            }
            const auto support = capabilities(runtime, stop);
            const auto render = saved_render_size();
            auto args = prepare_args(dump, root, L"--update-in-place");
            if (migrate)
            {
                if (!prepared(legacy) || !prepared_images(legacy) || !same_path(dump, legacy.dump))
                    return {"The previous Show 26 run or its PS5 app0 folder could not be validated for migration."};
                const auto source = show26::read_package(legacy.runtime);
                if (source.fingerprint != legacy.fingerprint)
                    return {"The previous Show 26 package changed before migration."};
                if (auto error = show26::verify_package(source); !error.empty()) return {std::move(error)};
                args = prepare_args(dump, root, L"--carry-check");
                args.insert(args.end(), {L"--carry-from", legacy.run().native(), L"--legacy-package", source.root.native()});
                managed_render_flags(args, support, render, root);
                const auto preflight = invoke(runtime, runtime.prepare, args, stop, operation, true);
                if (!preflight.message.empty() || stop.stop_requested()) return preflight;
                if (operation == task::setup)
                {
                    std::lock_guard lock(mutex);
                    setup_step = step::carry;
                    setup_carry = true;
                }
                args.erase(args.begin() + 2);
            }
            else managed_render_flags(args, support, render, root);
            const auto result = invoke(runtime, runtime.prepare, args, stop, operation, migrate);
            if (!result.message.empty() || stop.stop_requested()) return result;
            const auto input = persistent::prepared_key(root, runtime);
            if (!state.stage({runtime.version, runtime.fingerprint, input}, !legacy.run_id.empty()) ||
                (migrate && !carried(run, &legacy, runtime.version)))
                return {"Preparation did not publish a verified Show 26 selection or carry-over receipt.", result.log};

            state.dump = dump;
            if (operation == task::setup) advance(step::finish);
            if (operation == task::setup && !reset_card_state(managed_card_state(root), dump))
                return {"Could not reset the Show 26 card status."};
            if (!persistent::write(root, state)) return {"Could not save the pending Show 26 package selection."};
            {
                std::lock_guard lock(mutex);
                kept_bytes.reset();
            }
            return operation == task::setup ? setup_success(run) : outcome{};
        }

        outcome restore_managed(const fs::path& root, persistent::selection state, const selection& legacy,
                                const std::string& expected, const std::stop_token stop)
        {
            const auto rollback = state.rollback();
            if (rollback)
            {
                if (rollback.version != expected) return {"The Show 26 restore target has changed."};
                const auto package = managed_runtime(rollback);
                if (auto error = runtime_verification(package, task::restore); !error.empty()) return {std::move(error)};
                auto args = prepare_args(state.dump, root, L"--update-in-place");
                managed_render_flags(args, capabilities(package, stop), saved_render_size(), root);
                const auto result = invoke(package, package.prepare, args, stop, task::restore);
                if (!result.message.empty() || stop.stop_requested()) return result;
                const auto key = persistent::prepared_key(root, package);
                if (key.empty()) return {"The previous Show 26 set did not publish a prepared selection."};
                state.restore({package.version, package.fingerprint, key});
            }
            else
            {
                if (!state.previous_legacy || expected != legacy.version || !prepared(legacy) || !prepared_images(legacy))
                    return {"The previous legacy Show 26 run is unavailable."};
                const auto package = show26::read_package(legacy.runtime);
                if (package.fingerprint != legacy.fingerprint)
                    return {"The previous legacy Show 26 package identity changed."};
                if (auto error = show26::verify_package(package); !error.empty()) return {std::move(error)};
                if (state.current) state.previous = std::exchange(state.current, {});
                state.previous_legacy = false;
                state.trial = {};
            }
            if (!persistent::write(root, state)) return {"Could not save the restored Show 26 selection."};
            return {};
        }

        std::string server_digest(const persistent::slot& selected)
        {
            const auto set = sets::cached(cache_root(), selected.version);
            return set ? set->parts[static_cast<unsigned>(sets::role::server)].sha256 : std::string{};
        }

        outcome refresh_managed_render(const fs::path& root, persistent::selection& state,
            const show26::package& runtime, const fs::path& dump, const show26::render_support& support,
            const show26::render_size desired, const bool wait, const std::stop_token stop)
        {
            auto args = prepare_args(dump, root, L"--update-in-place");
            managed_render_flags(args, support, desired, root);
            const auto result = wait ? prepare_render(runtime, args, stop) : invoke(runtime, runtime.prepare, args, stop, task::render);
            if (!result.message.empty() || stop.stop_requested()) return result;
            const auto key = persistent::prepared_key(root, runtime);
            if (key.empty() || show26::prepared_render_size(root / "run") != desired)
                return {"Preparation did not publish the requested Show 26 render size.", result.log};
            (state.trial ? state.trial : state.current).input_key = key;
            if (!persistent::write(root, state)) return {"Could not save the prepared Show 26 selection."};
            return {};
        }

        outcome operate_managed(const fs::path& root, persistent::selection state, const task operation,
                                const std::wstring& mode, const std::stop_token stop,
                                std::optional<show26::render_size> requested)
        {
            const auto runtime = managed_runtime(state.selected());
            if (auto error = runtime_verification(runtime, operation); !error.empty()) return {std::move(error)};
            const auto support = capabilities(runtime, stop, operation == task::render_probe);
            if (operation == task::render_probe || stop.stop_requested()) return {};
            if (operation == task::play)
                choose_first_render_size(support, !runtime.multipart && !runtime.carry_over, utils::gpu::detect());
            const auto wanted = requested.value_or(saved_render_size());
            if (requested && !support.supports(wanted)) return {"This Show 26 package does not support that render size."};
            const auto render = support.supports(wanted) ? wanted : show26::render_size::full;
            const auto dump = paths::inspect(state.dump);
            if (dump.error != paths::path_error::none || !dump.directory || overlaps(dump.path, data_root()))
                return {"The Show 26 PS5 app0 folder is missing or unsafe."};
            const auto run = root / "run";
            if (card_check_task(operation))
            {
                if (!support.card_checks || !regular(run / "preview26.json"))
                    return {"This Show 26 install does not support card checks."};
                return run_card_check(runtime, dump.path, run, root / "import-cache", managed_card_state(root), operation, stop);
            }
            const bool tracked_download = operation == task::cards && support.card_checks;
            const auto prepared = persistent::prepared_key(root, runtime);
            if (operation == task::render || (operation != task::verify && !tracked_download && !prepared.empty() &&
                show26::prepared_render_size(run) != render))
            {
                const auto result = refresh_managed_render(root, state, runtime, dump.path, support, render,
                    operation == task::render, stop);
                if (!result.message.empty() || stop.stop_requested() || operation == task::render) return result;
            }
            if (operation == task::verify)
            {
                auto args = prepare_args(dump.path, root, L"--verify-only");
                managed_render_flags(args, support, render, root);
                const auto result = invoke(runtime, runtime.prepare, args, stop, operation);
                if (!result.message.empty() || stop.stop_requested()) return result;
                return {"The Show 26 package and prepared files verified."};
            }
            const auto current = persistent::prepared_key(root, runtime);
            if (current.empty() || current != state.selected().input_key)
            {
                auto args = prepare_args(dump.path, root, L"--update-in-place");
                managed_render_flags(args, support, render, root);
                const auto result = invoke(runtime, runtime.prepare, args, stop);
                if (!result.message.empty() || stop.stop_requested()) return result;
                if (persistent::prepared_key(root, runtime) != state.selected().input_key)
                    return {"The prepared Show 26 selection differs from the recorded package inputs."};
            }
            if (operation == task::cards)
            {
                const auto previous = show26::read_managed_card_content(root);
                auto args = prepare_args(dump.path, root, L"--fetch-card-art");
                managed_render_flags(args, support, tracked_download ? show26::prepared_render_size(run) : render, root);
                const auto result = tracked_download ? fetch_cards_with_state(runtime, args, dump.path, managed_card_state(root),
                    root / "import-cache" / "cards", stop) : invoke(runtime, runtime.prepare, args, stop, operation, true);
                if (!result.message.empty() || stop.stop_requested()) return result;
                return card_fetch_finished(show26::managed_card_import_record(root), previous,
                    show26::read_managed_card_content(root), result.log, {root, state.dump});
            }
            std::vector<std::wstring> args{L"--run", run.native(), L"--import-cache", (root / "import-cache").native()};
            fs::path receipt;
            if (state.trial)
            {
                const auto logs = paths::ensure_directory(data_root() / "logs" / "show26");
                if (!logs.directory || logs.error != paths::path_error::none) return {"Could not create the Show 26 trial receipt folder."};
                receipt = logs.path / ("ready-" + versions::request_id() + ".json");
                const auto unused = paths::inspect(receipt, true);
                if (unused.present || unused.error != paths::path_error::none)
                    return {"Could not allocate a fresh Show 26 trial receipt path."};
                args.insert(args.end(), {L"--ready-receipt", receipt.native()});
            }
            append_render_flags(args, support, render, false);
            args.push_back(mode);
            // Removed when this call returns: after play26 and everything it started have stopped.
            mod_session mods;
            if (operation == task::play && support.mod_overlay)
            {
                std::string reason;
                bool busy{};
                if (!start_mods(dump.path, mods, reason, busy))
                {
                    if (busy)
                    {
                        outcome refused;
                        refused.code = "busyMods";
                        return refused;
                    }
                    return {reason};
                }
            }
            auto clean = utils::finally([&]
            {
                if (receipt.empty()) return;
                std::error_code ignored;
                fs::remove(receipt, ignored);
            });
            const bool eligible = mode == L"online" || persistent::offline_can_confirm(
                server_digest(state.current), server_digest(state.trial));
            bool confirmation_failed{};
            const auto confirm = [&]
            {
                if (!state.trial || !eligible || confirmation_failed ||
                    !persistent::valid_receipt(receipt, state.trial, run, utils::string::convert(mode))) return;
                auto confirmed = state;
                confirmed.confirm();
                if (!persistent::write(root, confirmed))
                {
                    confirmation_failed = true;
                    return;
                }
                state = std::move(confirmed);
                std::lock_guard lock(mutex);
                if (!stop.stop_requested())
                {
                    phase = "playing";
                    presence::shared().started_show26(play_started_at, play_presence);
                }
            };
            const auto result = invoke(runtime, runtime.play, args, stop, operation, false, confirm,
                state.trial && eligible, mods.manifest, run,
                mode == L"online" ? std::optional{online_card_log{run, {root, state.dump}}} : std::nullopt,
                support.spread_lighting, run);
            // Play has released the install lock. Retry any earlier incomplete cleanup after an ordinary game.
            if (state.current && !state.trial)
            {
                const auto confirmed = !receipt.empty();
                bool retry{};
                {
                    std::lock_guard lock(mutex);
                    retry = retry_cleanup || !checked_cleanup;
                }
                if (confirmed || (retry && persistent::can_clean(state))) clean_managed(root, true);
            }
            if (confirmation_failed)
            {
                outcome failed{"Show 26 started, but the trial could not be confirmed."};
                failed.file_warning = result.file_warning;
                return failed;
            }
            return result;
        }

        // Outside the launcher's folder and its data folder, so that deleting either leaves the copies.
        fs::path progress_store()
        {
            const auto base = utils::test_instance::active() ? data_root().parent_path().parent_path() :
                utils::properties::get_local_root().parent_path();
            return base / (std::string(brand::appdata_folder) + "-progress" + utils::test_instance::suffix()) / "show26";
        }

        // The run with the player's progress, its package version, and this install's own line of copies.
        struct progress_place
        {
            fs::path run;
            std::string version, line;
        };

        progress_place progress_at(const persistent::selection& state, const selection& selected)
        {
            progress_place place;
            if (!state.valid || (!state.selected() && selected.run_id.empty())) return place;
            place.run = state.selected() ? install_root() / "run" : selected.run();
            place.version = state.selected() ? state.selected().version : selected.version;
            auto id = utils::properties::load(progress_line).value_or("");
            if (id.empty())
            {
                id = versions::request_id();
                utils::properties::store(progress_line, id);
            }
            place.line = show26_progress::line_of(id, place.run);
            return place;
        }

        // Whether the installed package brings saves back by itself; empty as long as its answer isn't there.
        std::optional<bool> save_keeper(const persistent::selection& state, const selection& selected)
        {
            const auto fingerprint = state.selected() ? state.selected().fingerprint : selected.fingerprint;
            std::lock_guard lock(mutex);
            if (fingerprint.empty() || fingerprint != render_fingerprint) return std::nullopt;
            return render_capabilities.save_keeper;
        }

        std::int64_t unix_now()
        {
            return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        }

        // `end` is empty before an operation: what is there then was left by a session whose end this launcher
        // didn't see, unless it has no copies yet. A copy that can't be made never stops the player.
        void keep_progress(const progress_place& place, std::optional<show26_progress::ending> end)
        {
            if (place.run.empty() || play_unsure) return;
            try
            {
                const auto store = progress_store();
                if (!end) end = show26_progress::unseen(store, place.line);
                const auto result = show26_progress::keep(store, place.run, place.line, place.version, *end, unix_now());
                using enum show26_progress::kept;
                if (result == made) utils::logger::write("Show 26 progress: copied after the session");
                else if (result == busy || result == space || result == failed)
                    utils::logger::write("Show 26 progress: not copied ({})", result == busy ? "in use or half written" : "could not write the copy");
            }
            catch (const std::exception&) { utils::logger::write("Show 26 progress: not copied (error)"); }
        }

        // The game version whose careers the launcher knows. Only the feature checks have another one.
        show26_careers::format known_careers()
        {
            show26_careers::format known;
#ifdef LAUNCHER_UPDATE_FIXTURE
            char text[256]{};
            const auto length = GetEnvironmentVariableA("LAUNCHER_FIXTURE_SHOW26_CAREERS", text, sizeof(text));
            if (utils::test_instance::active() && length && length < sizeof(text))
            {
                std::istringstream values(text);
                values >> known.size >> known.players >> known.layout;
            }
#endif
            return known;
        }

        // Ends a change of a career that was cut off, and notes what the page has to say. False: no career is in its
        // place, so nothing may use the run yet.
        bool careers_whole(const fs::path& run)
        {
            using enum show26_careers::ended;
            std::int64_t kept{};
            const auto result = show26_careers::bring_back(run, known_careers(), {}, &kept);
            {
                std::lock_guard lock(mutex);
                careers.last = result;
                careers.looked = std::chrono::steady_clock::now();
            }
            if (result == nothing) return true;
            constexpr std::array words{"", "the career is as before", "an older career is there, ours is kept", "another career is there, ours is kept",
                "the game brings a later one back itself", "the career there can't be read, nothing was moved", "no whole career is there, nothing was moved"};
            utils::logger::write("Show 26 careers: a change was cut off, {}", words[static_cast<std::size_t>(result)]);
            if (result == taken_back) utils::properties::store(tokens_notice, "back");
            if (result == another) utils::properties::store(tokens_notice, "another");
            if (result == older) utils::properties::store(tokens_notice, "older " + std::to_string(kept));
            return result != blocked;
        }

        // `action`: the number of tokens, or "undo <copy> <state>" as the page showed them.
        outcome change_tokens(const persistent::selection& state, const selection& selected, const progress_place& place,
            const std::string& career, const std::string& action)
        {
            outcome result;
            unsigned tokens{};
            const auto last = action.data() + action.size();
            const bool undo = action.starts_with("undo ");
            show26_careers::request wish{career};
            if (undo) std::istringstream(action.substr(5)) >> wish.copy >> wish.state;
            if (place.run.empty() || !state.selected() || !save_keeper(state, selected).value_or(false)) result.code = "failed";
            else if (play_unsure) result.code = "playing";
            else if (!undo && (action.empty() || action.size() > 6 || std::from_chars(action.data(), last, tokens).ptr != last))
                result.code = "number";
            else
            {
                if (!undo) wish.tokens = tokens;
                result.code = show26_careers::change({place.run, progress_store(), place.line, place.version}, wish, unix_now(), known_careers());
            }
            utils::logger::write("Show 26 careers: {}, {}", undo ? "undo" : "set tokens", result.code.empty() ? "done" : result.code);
            return result;
        }

        outcome perform(task operation, const fs::path& requested_dump, const fs::path& requested_runtime,
            const std::wstring& mode, bool fresh_run, const std::string& version, const std::string& consent,
            std::stop_token stop_token, const std::string& download_version, const std::vector<fs::path>& files,
            std::vector<show23::finding>* setup_checks = nullptr)
        {
            // A preview package can be shared by launcher installs. Serialize operations that use
            // its cache, prepared runs or the preview server's fixed loopback ports.
            static utils::named_mutex lease("show26-preview-activity");
            std::unique_lock activity(lease, std::defer_lock);
            if (operation != task::render_probe) (void)activity.try_lock();
            if (operation == task::render)
            {
                while (!activity && !stop_token.stop_requested())
                {
                    std::this_thread::sleep_for(500ms);
                    (void)activity.try_lock();
                }
                if (stop_token.stop_requested()) return {};
            }
            if (!activity && operation != task::render_probe)
            {
                if (operation == task::cleanup)
                {
                    std::lock_guard lock(mutex);
                    retry_cleanup = true;
                }
                if (operation == task::reset) return {.reset = {"busy"}};
                if (operation == task::tokens) return {.code = "playing"}; // from another launcher
                return {"Show 26 is already in use."};
            }

            auto selected = read_selection();
            const auto install = install_root();
            const auto state = persistent::read(install);
            // Prepare and Play of the published packages can clear these folders. Verify Files only reads.
            constexpr std::array harmless{task::verify, task::render_probe, task::download, task::cleanup, task::put_back,
                task::rebuild_cache, task::tokens};
            if (std::ranges::find(harmless, operation) == harmless.end())
            {
                auto held = persistent::held_game_files(install);
                if (held.empty() && !state.selected() && !selected.run_id.empty()) held = persistent::holds_game_files(selected.run());
                if (!held.empty())
                {
                    const auto path = path_to_utf8(held);
                    utils::logger::write("show26: nothing was started: {} should be a link to the game but has files in it", path);
                    if (operation == task::reset) return {.reset = {"unavailable"}};
                    return {.message = "This folder should only be a link to your game, but it has files in it: " + path,
                        .code = "show26.gameFilesInside", .path = path};
                }
            }
            // Everything that uses the run or carries it over finds it whole.
            std::unique_lock reading(careers_reading, std::defer_lock);
            if (operation != task::render_probe && operation != task::download && operation != task::cleanup)
            {
                reading.lock();
                const auto place = progress_at(state, selected);
                const bool whole = place.run.empty() || careers_whole(place.run);
                if (operation == task::put_back)
                {
                    outcome result;
                    if (place.run.empty()) result.code = "missing";
                    else if (play_unsure) result.code = "playing";
                    else if (!whole) result.code = "failed";
                    else result.code = show26_progress::put_back(progress_store(), place.run, version, place.version, save_keeper(state, selected).value_or(true));
                    utils::logger::write("Show 26 progress: put back, {}", result.code.empty() ? "done" : result.code);
                    return result;
                }
                bool played{};
                const bool undone = whole && (place.run.empty() || show26_progress::recover(progress_store(), place.run, &played));
                if (played)
                {
                    utils::logger::write("Show 26 progress: made after a cut-off put-back, it stays");
                    utils::properties::store(progress_stays, "true");
                }
                if (!undone)
                {
                    if (operation == task::reset) return {.reset = {"busy"}};
                    return {"Putting the Show 26 progress back was cut off and can't be undone yet. Close other programs that use its folder and try again. If this stays, save the logs for support. The copies of your progress are safe."};
                }
                if (operation == task::tokens) return change_tokens(state, selected, place, version, consent);
                if (operation == task::play || operation == task::setup || operation == task::update ||
                    operation == task::restore || operation == task::reset) keep_progress(place, {});
            }
            if (operation == task::rebuild_cache)
            {
                const auto place = progress_at(state, selected);
                outcome result;
                result.code = place.run.empty() ? "none" : play_unsure ? "playing" : show26_cache::set_aside(place.run);
                utils::logger::write("Show 26 graphics cache: {}", result.code.empty() ? "moved aside" : result.code);
                return result;
            }
            if (operation == task::reset)
            {
                const auto run = state.selected() ? install / "run" : selected.run();
                const auto runtime = state.selected() ? managed_runtime(state.selected()) : show26::read_package(selected.runtime);
                if (!state.valid || !(state.selected() ? regular(run / "preview26.json") : prepared(selected)))
                    return {.reset = {"unavailable"}};
                {
                    std::lock_guard lock(mutex);
                    if (runtime.fingerprint.empty() || runtime.fingerprint != render_fingerprint ||
                        !render_capabilities.start_over) return {.reset = {"unavailable"}};
                }
                if (!runtime.error.empty() || !runtime_verification(runtime, operation).empty())
                    return {.reset = {"unconfirmed", {}, run}};
                return {.reset = start_over::run_show26(runtime.python, runtime.play, runtime.root, run, stop_token)};
            }
            if (operation == task::download)
            {
                std::optional<packages::offer> offer;
                std::optional<sets::offer> multipart;
                {
                    std::lock_guard lock(mutex);
                    offer = offered_package;
                    multipart = offered_set;
                }
                const auto result = multipart ? fetch_set(*multipart, stop_token, false, files) :
                    offer ? fetch_package(*offer, selected.runtime, stop_token, false, files) :
                    packages::result{{}, "The Show 26 release offer changed."};
                outcome completed{result.error};
                completed.import_error = result.import_error;
                return completed;
            }
            if (operation == task::cleanup)
            {
                clean_managed(install, version == "background");
                return {};
            }
            if (const auto error = persistent::check_selection(state); !error.code.empty())
            {
                if (operation != task::setup && operation != task::update) return {error.message};
                return {.message = error.message, .code = error.code};
            }
            if (operation == task::restore) return restore_managed(install, state, selected, version, stop_token);
            const auto requested = operation == task::render ? show26::parse_render_size(version) : std::nullopt;
            if (state.selected() && operation != task::setup && operation != task::update)
                return operate_managed(install, state, operation, mode, stop_token, requested);
            const auto dump = paths::inspect(operation == task::setup ? requested_dump :
                state.dump.empty() ? selected.dump : state.dump);
            const bool dump_ok = dump.directory && dump.error == paths::path_error::none;
            if (setup_checks)
                setup_checks->push_back({"show26.dump.folder", dump_ok ? show23::finding_state::passed : show23::finding_state::failed,
                    {{"reason", std::string(dump_ok ? "" : dump.error == paths::path_error::missing ? "missing" : "invalidFolder")}}});
            if (!dump_ok) return {"Choose the PS5 app0 folder."};
            const auto data = paths::inspect(data_root());
            const bool separate = data.error == paths::path_error::none && !overlaps(dump.path, data.path);
            if (setup_checks)
                setup_checks->push_back({"show26.dump.location", separate ? show23::finding_state::passed : show23::finding_state::failed,
                    {{"reason", std::string(separate ? "" : "unsafeLocation")}}});
            if (!separate)
                return {"Choose a PS5 app0 folder outside the launcher data folder."};
            auto runtime_path = selected.runtime;
            if (operation == task::setup || operation == task::update)
            {
                std::vector<show23::finding> update_checks;
                if (auto error = check_dump(dump.path, setup_checks ? *setup_checks : update_checks); !error.empty())
                    return {std::move(error)};
                const auto source = operation == task::setup && files.empty() && requested_runtime.empty() && version.empty() && state.selected()
                    ? packages::result{sets::folder(cache_root(), state.selected().version), {}}
                    : setup_package(selected, requested_runtime, version, stop_token, download_version, files);
                if (source.import_error != downloaded_zip::result::ok)
                {
                    outcome completed;
                    completed.import_error = source.import_error;
                    return completed;
                }
                if (!source.error.empty()) return {source.error};
                runtime_path = source.package;
                if (operation == task::setup) advance(step::verify);
            }
            const auto runtime = show26::read_package(runtime_path);
            if (!runtime.error.empty()) return {runtime.error};
            const auto root = paths::inspect(runtime.root);
            if (root.error != paths::path_error::none || overlaps(dump.path, root.path) ||
                (overlaps(data.path, root.path) && !managed_package(root.path, runtime.version)))
                return {"Choose a Show 26 package folder outside the PS5 app0 and launcher data folders."};
            if (operation != task::setup && operation != task::update && runtime.fingerprint != selected.fingerprint)
                return {"The Show 26 package changed. Run Set up again to use it."};

            const auto error = runtime_verification(runtime, operation);
            if (!error.empty()) return {error};
            if (stop_token.stop_requested()) return {};
            if (runtime.multipart && (operation == task::setup || operation == task::update))
            {
                const auto set = sets::cached(cache_root(), runtime.version);
                if (!set || !same_path(runtime.root, sets::folder(cache_root(), runtime.version)))
                    return {"Use the Show 26 channel to select an assembled multipart set."};
                const auto& slot = state.selected();
                const auto already_active = slot && slot.fingerprint == runtime.fingerprint ? slot.version : "";
                if (auto failure = sets::activation_error(*set, launcher_version(), already_active); !failure.empty())
                    return {std::move(failure)};
                return stage_managed(install, state, selected, dump.path, runtime, operation, fresh_run, stop_token);
            }
            if (operation == task::update || (operation == task::setup && state.selected()))
                return {"Use Restore previous before reopening a legacy Show 26 run."};
            const auto support = capabilities(runtime, stop_token, operation == task::render_probe);
            if (operation == task::render_probe || stop_token.stop_requested()) return {};
            if (card_check_task(operation) || (operation == task::cards && support.card_checks))
            {
                if (!support.card_checks || selected.run_id.empty() || !prepared(selected))
                    return {"This Show 26 install does not support card checks."};
                const auto record = legacy_card_state(selected);
                if (card_check_task(operation))
                    return run_card_check(runtime, dump.path, selected.run(), {}, record, operation, stop_token);
                auto args = std::vector<std::wstring>{dump.path.native(), selected.run().native(), L"--fetch-card-art"};
                append_render_flags(args, support, show26::prepared_render_size(selected.run()), true);
                const auto stamp = legacy_card_import_record(selected);
                const auto previous = show26::read_card_content(runtime.root, selected.run(), stamp);
                const auto result = fetch_cards_with_state(runtime, args, dump.path, record,
                    runtime.root / "server/content" / show26::title_id / "cards", stop_token);
                if (!result.message.empty() || stop_token.stop_requested()) return result;
                return card_fetch_finished(stamp, previous, show26::read_card_content(runtime.root, selected.run(), stamp),
                    result.log, {selected.runtime, selected.dump});
            }
            if (operation == task::play)
                choose_first_render_size(support, !runtime.multipart && !runtime.carry_over, utils::gpu::detect());
            const auto wanted = requested.value_or(saved_render_size());
            if (requested && !support.supports(wanted)) return {"This Show 26 package does not support that render size."};
            auto render = support.supports(wanted) ? wanted : show26::render_size::full;
            fs::path carry_from;
            if (operation == task::setup)
            {
                advance(step::prepare);
                const auto matches = [&](const selection& previous)
                {
                    return !previous.run_id.empty() && same_path(previous.runtime, runtime.root) &&
                        previous.fingerprint == runtime.fingerprint;
                };
                if (fresh_run || !matches(selected) || !same_path(selected.dump, dump.path))
                {
                    const auto previous = read_previous(runtime.version);
                    const bool changing_version = !selected.run_id.empty() && runtime.version != selected.version;
                    if (!fresh_run && changing_version && matches(previous))
                    {
                        if (!same_path(previous.dump, dump.path))
                            return {"Choose the PS5 app0 folder previously used with this package: " + path_to_utf8(previous.dump)};
                        if (!prepared(previous) || !prepared_images(previous))
                            return {"This version's previous run is unavailable. Use Start a fresh run to prepare a new one."};
                        selected = previous;
                    }
                    else
                    {
                        if (!fresh_run && changing_version)
                        {
                            const bool forward = release_channel::compare(runtime.version, selected.version) > 0;
                            if (forward && runtime.carry_over)
                            {
                                if (!prepared(selected) || !prepared_images(selected))
                                    return {"The previous run could not be validated for save carry-over."};
                                carry_from = selected.run();
                                std::lock_guard lock(mutex);
                                setup_carry = true;
                            }
                            else
                            {
                                const auto token = versions::sha256(selected.run_id + "\n" + selected.fingerprint + "\n" +
                                    runtime.fingerprint + "\n" + path_to_utf8(runtime.root) + "\n" + path_to_utf8(dump.path));
                                if (consent != token)
                                    return {{}, {}, token, selected.version};
                            }
                        }
                        selected = {dump.path, runtime.root, versions::request_id(), runtime.version, runtime.fingerprint};
                    }
                }
            }

            const bool reopen = !selected.run_id.empty() && prepared(selected);
            if (reopen && !runtime.carry_over)
            {
                if (requested) return {"Update MLB The Show 26 to change the render size."};
                const auto installed = show26::prepared_render_size(selected.run());
                if (support.supports(installed)) render = installed;
            }
            const bool refresh_render = reopen && show26::prepared_render_size(selected.run()) != render &&
                (operation == task::render || operation == task::play || operation == task::setup || operation == task::cards);
            const auto previous_cards = operation == task::cards && reopen ?
                show26::read_card_content(runtime.root, selected.run(), legacy_card_import_record(selected)) :
                show26::card_content{};
            if (refresh_render)
            {
                if (!runtime.carry_over)
                    return {"This Show 26 package needs a newer version to change render size while keeping existing saves."};
                carry_from = selected.run();
                selected.run_id = versions::request_id();
            }

            if (selected.run_id.empty()) return {"Could not allocate a new Show 26 run folder."};
            const auto run = selected.run();
            {
                const auto output = paths::inspect(run, true);
                if (output.error != paths::path_error::none || (output.present && !output.directory))
                    return {"The preview run folder has an unexpected link or is unavailable."};
                // Preparation can replace an empty directory. Release the leaf pin before calling it.
            }
            if (operation != task::setup && !refresh_render && !prepared(selected))
                return {"The prepared preview is missing or has changed. Run Set up again."};
            if (operation == task::render && !refresh_render) return {};

            if (operation != task::play || refresh_render)
            {
                std::vector<std::wstring> args{dump.path.native(), run.native()};
                append_render_flags(args, support, render, true);
                if (operation == task::cards && !refresh_render) args.emplace_back(L"--fetch-card-art");
                if (!carry_from.empty())
                {
                    args.emplace_back(L"--carry-from");
                    args.push_back(carry_from.native());
                    if (operation == task::setup) advance(step::carry);
                }
                const auto result = operation == task::render && refresh_render ? prepare_render(runtime, args, stop_token) :
                    invoke(runtime, runtime.prepare, args, stop_token, operation, operation == task::cards || !carry_from.empty());
                if (!result.message.empty() || stop_token.stop_requested()) return result;
                if (!prepared(selected) || !prepared_images(selected))
                    return {"Preparation did not produce a valid Show 26 run.", result.log};
                if (!carry_from.empty() && !carried(run))
                    return {"The prepared Show 26 run has no successful carry-over.json receipt.", result.log};
                if (operation == task::setup || refresh_render)
                {
                    if (show26::prepared_render_size(run) != render)
                        return {"Preparation did not publish the requested Show 26 render size.", result.log};
                    if (operation == task::setup) advance(step::finish);
                    if (operation == task::setup && !reset_card_state(legacy_card_state(selected), dump.path))
                        return {"Could not reset the Show 26 card status."};
                    if (!save_selection(selected)) return {"The preview was prepared, but its location could not be saved."};
                    {
                        std::lock_guard lock(mutex);
                        kept_bytes.reset();
                    }
                    if (operation == task::setup) return setup_success(run);
                }
                if (operation == task::render) return {};
                if (operation == task::cards)
                {
                    auto log = result.log;
                    if (refresh_render)
                    {
                        args = {dump.path.native(), run.native(), L"--fetch-card-art"};
                        append_render_flags(args, support, render, true);
                        const auto fetched = invoke(runtime, runtime.prepare, args, stop_token, operation, true);
                        if (!fetched.message.empty() || stop_token.stop_requested()) return fetched;
                        log = fetched.log;
                    }
                    const auto record = legacy_card_import_record(selected);
                    return card_fetch_finished(record, previous_cards, show26::read_card_content(runtime.root, run, record),
                        log, {selected.runtime, selected.dump});
                }
                if (operation == task::verify) return {"The Show 26 package and prepared files verified."};
            }

            std::vector<std::wstring> args{L"--run", run.native()};
            append_render_flags(args, support, render, false);
            args.push_back(mode);
            auto check = args;
            check.insert(check.begin(), L"--dry-run");
            const auto checked = invoke(runtime, runtime.play, check, stop_token);
            if (!checked.message.empty() || stop_token.stop_requested()) return checked;
            mod_session mods;
            if (support.mod_overlay)
            {
                std::string reason;
                bool importing{};
                if (!start_mods(dump.path, mods, reason, importing))
                {
                    if (importing)
                    {
                        outcome refused;
                        refused.code = "busyMods";
                        return refused;
                    }
                    return {reason};
                }
            }
            return invoke(runtime, runtime.play, args, stop_token, task::play, false, {}, false, mods.manifest, {},
                mode == L"online" ? std::optional{online_card_log{run, {selected.runtime, selected.dump}}} : std::nullopt,
                support.spread_lighting, run);
        }

        outcome apply_render_size(const std::string& size, const std::stop_token stop)
        {
            auto result = perform(task::render, {}, {}, {}, false, size, {}, stop, {}, {});
            if (!result.message.empty() || stop.stop_requested()) return result;
            if (!utils::properties::store(property_keys::SHOW26_RENDER_SIZE, size))
                return {"Could not save the Show 26 render size."};
            // The player's own choice: the automatic note no longer applies.
            utils::properties::store(render_auto_property, "");
            return {};
        }

        // `automatic`: the tile and the Mods page asking early. Those never start a probe while another Show 26
        // task runs or when the answer is already known; Settings asks as before.
        void probe_render_size(const std::string& fingerprint, const bool refresh, const bool automatic = false)
        {
            if (refresh)
            {
                checked_render_fingerprint.clear();
                failed_render_fingerprint.clear();
            }
            else if (automatic && (active != task::none || fingerprint == render_fingerprint)) return;
            if (fingerprint == failed_render_fingerprint && std::chrono::steady_clock::now() < next_render_probe) return;
            if (fingerprint.empty() || fingerprint == checked_render_fingerprint ||
                !probing_render_fingerprint.empty() || !versioned_start::unlocked()) return;
            probing_render_fingerprint = fingerprint;
            // This check verifies and reads the selected package. Downloads and other tasks can proceed.
            render_probe_worker = std::jthread([fingerprint](std::stop_token stop)
            {
                try { (void)perform(task::render_probe, {}, {}, {}, false, {}, {}, stop, {}, {}); }
                catch (const std::exception&) {}
#ifdef LAUNCHER_UPDATE_FIXTURE
                char flag[2]{};
                const bool close_check = utils::test_instance::active() &&
                    GetEnvironmentVariableA("LAUNCHER_FIXTURE_SHOW26_CLOSE_CHECK", flag, sizeof(flag)) == 1 && flag[0] == '1';
                bool close_stopped{};
                const auto report_close_check = utils::finally([&]
                {
                    if (close_check) utils::logger::write("Show 26 close check: {}", close_stopped ? "finished after stop" : "timed out");
                });
                if (close_check)
                {
                    utils::logger::write("Show 26 close check: verification returned");
                    const auto start = std::chrono::steady_clock::now();
                    while (std::chrono::steady_clock::now() < start + 15s &&
                        (!stop.stop_requested() || std::chrono::steady_clock::now() < start + 3s)) Sleep(10);
                    close_stopped = stop.stop_requested() && std::chrono::steady_clock::now() < start + 15s;
                }
#endif
                std::lock_guard lock(mutex);
                if (!stop.stop_requested())
                {
                    if (failed_render_fingerprint != fingerprint) failed_render_probes = 0;
                    failed_render_fingerprint = fingerprint;
                    if (fingerprint == render_fingerprint || ++failed_render_probes >= 3)
                    {
                        checked_render_fingerprint = fingerprint;
                        failed_render_fingerprint.clear();
                    }
                    else next_render_probe = std::chrono::steady_clock::now() + 5s;
                }
                probing_render_fingerprint.clear();
            });
        }

        bool begin(task operation, fs::path dump = {}, fs::path runtime = {}, std::wstring mode = {},
            bool fresh_run = false, std::string version = {}, std::string consent = {},
            std::string download_version = {}, std::vector<fs::path> files = {})
        {
            if (active != task::none || (checking_channel && operation != task::play) || !versioned_start::unlocked())
                return false;
            if (worker.joinable()) worker.join();
            play_notice_install.reset();
            work = {};
            if (operation == task::update || operation == task::restore) work = {work_stage::preparing, version};
            if (operation == task::play)
            {
                play_stop = std::stop_source{};
                play_started_at = presence::now_unix();
                play_presence = {};
                if (mode == L"online")
                {
                    GetSystemTimeAsFileTime(&play_presence.started);
                    play_presence.file = install_root() / "run" / "presence.json";
                }
            }
            worker = std::jthread([operation, dump = std::move(dump), runtime = std::move(runtime),
                mode = std::move(mode), fresh_run, version = std::move(version), consent = std::move(consent),
                download_version = std::move(download_version), files = std::move(files)]
                (const std::stop_token stop_token)
            {
                outcome completed;
                std::vector<show23::finding> setup_checks;
                try
                {
                    if (operation == task::play)
                    {
                        const std::stop_callback stop_play(stop_token, [] { play_stop.request_stop(); });
                        completed = perform(operation, dump, runtime, mode, fresh_run, version, consent,
                            play_stop.get_token(), download_version, files);
                    }
                    else if (operation == task::render) completed = apply_render_size(version, stop_token);
                    else completed = perform(operation, dump, runtime, mode, fresh_run, version, consent,
                        stop_token, download_version, files, operation == task::setup ? &setup_checks : nullptr);
                }
                catch (const std::exception&) { completed.message = "Could not complete the Show 26 preview operation."; }
                const bool whole = operation != task::play || careers_whole(install_root() / "run"); // the game can have brought a career back
                if (operation == task::play && play_ended.exchange(false) && whole)
                    keep_progress(progress_at(persistent::read(install_root()), read_selection()),
                        play_stop.stop_requested() ? show26_progress::ending::stopped :
                        completed.message.empty() && completed.code.empty() ? show26_progress::ending::closed :
                        show26_progress::ending::crashed);

                std::unique_lock lock(mutex);
                if (operation == task::play && play_stop.stop_requested())
                {
                    completed.play_diagnostic = show26::play_diagnostic::none;
                    completed.file_warning = false;
                }
                if (operation == task::setup)
                {
                    setup_done = setup_step == step::finish && completed.message.empty();
                    setup_cancelled = !setup_done && (stop_token.stop_requested() || completed.message == "cancelled");
                    if (!setup_cancelled && completed.confirm_fresh.empty() && !setup_done &&
                        std::ranges::none_of(setup_checks, [](const auto& row) { return row.state == show23::finding_state::failed; }))
                    {
                        constexpr std::array ids{"show26.check", "show26.download", "show26.verify",
                            "show26.prepare", "show26.carry", "show26.finish"};
                        setup_checks.push_back({ids[static_cast<std::size_t>(setup_step)], show23::finding_state::failed,
                            {{"reason", completed.code.empty() ? std::string("failed") : completed.code}}});
                        if (!completed.path.empty()) setup_checks.back().values.emplace("path", completed.path);
                    }
                    if (!setup_checks.empty()) support_commands::record_setup_checks(show26::key, setup_checks);
                }
                if (operation == task::download || operation == task::update || operation == task::restore)
                {
                    channel_error = {completed.message == "cancelled" ? "" : completed.message, completed.code, completed.path};
                    channel_import_error = completed.import_error;
                }
                // The update notice leaves alone a version the player went back from (docs/game-channel.md#update-notice).
                if ((operation == task::update || operation == task::restore) && completed.message.empty() &&
                    !stop_token.stop_requested())
                    game_channel_commands::record_runtime_change(show26::key, operation == task::restore, restore_left);
                if (operation == task::cards)
                    cards_result = completed.cards_complete ? "complete" : stop_token.stop_requested() ? "canceled" : "failed";
                if (card_check_task(operation) && stop_token.stop_requested())
                {
                    completed.card_report.clear();
                    completed.repair_cards = false;
                    completed.code = "canceled";
                }
                if (operation == task::reset && !completed.message.empty())
                    completed.reset.folder = results[static_cast<std::size_t>(operation)].reset.folder;
                results[static_cast<std::size_t>(operation)] = std::move(completed);
                phase = "idle";
                // Only the end of a Show 26 Play takes its activity off Discord, not other Show 26 tasks.
                if (operation == task::play) presence::shared().stopped();
                if (operation != task::render && pending_render && stop_token.stop_requested())
                    results[static_cast<std::size_t>(task::render)] = {"The Show 26 operation was cancelled."};
                if (operation != task::render && pending_render && !stop_token.stop_requested())
                {
                    active = task::render;
                    const auto size = std::string(render_name(*pending_render));
                    lock.unlock();
                    outcome applied;
                    try { applied = apply_render_size(size, stop_token); }
                    catch (const std::exception&) { applied.message = "Could not prepare the Show 26 render size."; }
                    lock.lock();
                    results[static_cast<std::size_t>(task::render)] = std::move(applied);
                }
                pending_render.reset();
                render_waiting_for_play = false;
                active = task::none;
                work = {};
                if (operation == task::reset) start_over::finish();
            });
            active = operation;
            results[static_cast<std::size_t>(operation)] = {};
            if (operation == task::cards || operation == task::setup || operation == task::update ||
                operation == task::restore || operation == task::render)
                results[static_cast<std::size_t>(task::verify_cards)] = {};
            if (card_check_task(operation))
            {
                card_verify_progress.clear();
                card_repair_verifying = false;
            }
            if (operation == task::setup)
            {
                setup_step = step::check;
                setup_done = setup_cancelled = setup_carry = setup_offer = false;
            }
            if (operation == task::cards)
            {
                cards_started = std::chrono::steady_clock::now();
                cards_progress = {};
                pictures_saved.reset();
                cards_result = "";
            }
            if (operation == task::setup || operation == task::download)
            {
                bytes_done = 0;
                bytes_per_second = 0;
                bytes_total = operation == task::download
                    ? (offered_set ? missing_parts : offered_package ? offered_package->set.size : 0) : 0;
            }
            if (operation == task::download)
            {
                channel_error = {};
                channel_import_error = {};
            }
            if (operation == task::play)
            {
                phase = "preparing";
            }
            return true;
        }

        void add_setup_error(rapidjson::Document& response, const std::string& code, const std::string& path)
        {
            if (!code.empty()) add_text(response, "code", code, response.GetAllocator());
            if (!path.empty()) add_text(response, "path", path, response.GetAllocator());
        }

        void reply(task operation, rapidjson::Document& response, std::string_view refusal = {})
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto& report = results[static_cast<std::size_t>(operation)];
            response.AddMember("busy", refusal.empty() && active == operation, a);
            add_text(response, "message", refusal.empty() ? report.message : refusal, a);
            add_text(response, "log", refusal.empty() ? report.log : "", a);
            if (refusal.empty()) add_setup_error(response, report.code, report.path);
            if (operation == task::play && refusal.empty())
            {
                // A diagnostic or refusal the page translates (play.<code>), and the packs Play skipped whole.
                add_text(response, "result", report.play_diagnostic == show26::play_diagnostic::local_pipeline_manifest_unreadable
                    ? "localPipelineManifestUnreadable" : report.code, a);
                if (report.file_warning && !play_stop.stop_requested())
                    add_text(response, "warning", "show26GameFiles", a);
                if (!report.skipped.empty())
                {
                    const auto& first = report.skipped.front();
                    response.AddMember("modsSkipped", static_cast<unsigned>(report.skipped.size()), a);
                    add_text(response, "modName", first.name, a);
                    add_text(response, "modReason", first.reason, a);
                    if (first.no_op) response.AddMember("modNoOp", true, a);
                    if (!first.code.empty()) add_text(response, "modCode", first.code, a);
                    if (!first.other.empty()) add_text(response, "modOther", first.other, a);
                    if (!first.detail.values.empty())
                    {
                        rapidjson::Value values(rapidjson::kObjectType);
                        for (const auto& [key, text] : first.detail.values) add_text(values, key.c_str(), text, a);
                        response.AddMember("modValues", values, a);
                    }
                }
            }
            if (operation == task::cards)
            {
                const bool running = refusal.empty() && active == task::cards;
                add_text(response, "result", refusal.empty() ? cards_result : "failed", a);
                if (running)
                {
                    response.AddMember("canceling", worker.get_stop_token().stop_requested(), a);
                    response.AddMember("page", cards_progress.page, a);
                    response.AddMember("total", cards_progress.total, a);
                    if (cards_progress.counted)
                    {
                        response.AddMember("pictures", cards_progress.pictures, a);
                        response.AddMember("pictureTotal", cards_progress.picture_total, a);
                    }
                    if (cards_progress.page >= cards_progress.total && !cards_progress.counted && !cards_progress.done)
                    {
                        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - cards_started).count();
                        response.AddMember("elapsedSeconds", static_cast<std::uint64_t>(elapsed), a);
                        if (pictures_saved) response.AddMember("picturesSaved", *pictures_saved, a);
                    }
                }
                if (refusal.empty() && report.cards_complete && cards_progress.done)
                    response.AddMember("cards", cards_progress.cards, a);
            }
            if (card_check_task(operation))
            {
                const bool running = refusal.empty() && active == operation;
                add_text(response, "result", refusal.empty() && report.code == "canceled" ? "canceled" :
                    !report.card_report.empty() && refusal.empty() ? "checked" : "failed", a);
                if (running)
                {
                    response.AddMember("canceling", worker.get_stop_token().stop_requested(), a);
                    add_text(response, "progress", card_verify_progress, a);
                    response.AddMember("verifying", operation == task::verify_cards || card_repair_verifying, a);
                }
                if (!report.card_report.empty() && refusal.empty())
                {
                    rapidjson::Document doc;
                    doc.Parse<rapidjson::kParseIterativeFlag>(report.card_report.data(), report.card_report.size());
                    response.AddMember("check", rapidjson::Value(doc, a), a);
                    response.AddMember("canRepair", report.repair_cards, a);
                }
            }
            if (operation == task::setup)
            {
                if (refusal.empty() && !report.prepare_details.empty())
                    add_text(response, "prepareDetails", report.prepare_details, a);
                if (refusal.empty() && !report.metadata_acceptances.empty())
                {
                    rapidjson::Value lines(rapidjson::kArrayType);
                    for (const auto& line : report.metadata_acceptances)
                        lines.PushBack(rapidjson::Value(line.data(), static_cast<rapidjson::SizeType>(line.size()), a), a);
                    response.AddMember("metadataAcceptances", lines, a);
                }
                response.AddMember("step", refusal.empty() ? static_cast<unsigned>(setup_step) : 0, a);
                response.AddMember("succeeded", refusal.empty() && setup_done, a);
                response.AddMember("canceled", refusal.empty() && setup_cancelled, a);
                response.AddMember("carrying", refusal.empty() && setup_carry, a);
                add_text(response, "confirmFresh", refusal.empty() ? report.confirm_fresh : "", a);
                add_text(response, "previousVersion", refusal.empty() ? report.previous_version : "", a);
                response.AddMember("canCancel", refusal.empty() && active == task::setup && setup_step < step::finish, a);
                response.AddMember("done", bytes_done, a);
                response.AddMember("total", bytes_total, a);
                response.AddMember("speed", bytes_per_second, a);
                if (refusal.empty() && active == task::setup) add_work(response);
                if (refusal.empty() && setup_offer && !setup_done && offered_set)
                {
                    downloaded_zip_commands::status(response, a, downloaded_zip::assets(offered_set->set.parts), report.import_error);
                    add_text(response, "downloadVersion", offered_set->set.version, a);
                }
                else if (refusal.empty() && setup_offer && !setup_done && offered_package)
                {
                    const auto& set = offered_package->set;
                    downloaded_zip_commands::status(response, a,
                        std::array{downloaded_zip::asset{set.name, set.sha256, set.size}}, report.import_error);
                    add_text(response, "downloadVersion", set.version, a);
                }
            }
        }

        bool reset_busy()
        {
            return active != task::none || checking_channel || !versioned_start::unlocked() ||
                start_over::busy() || launcher_update::downloading();
        }

        void status(rapidjson::Document& response)
        {
            const auto selected = read_selection();
            const auto install = install_root();
            const auto state = persistent::read(install);
            const auto& managed = state.selected();
            const bool ready_marker = state.valid && (managed ? regular(install / "run" / "preview26.json") : prepared(selected));
            const auto runtime = ready_marker ? (managed ? managed_runtime(managed) : show26::read_package(selected.runtime)) :
                show26::package{};
            const bool ready = ready_marker && runtime.error.empty() &&
                (managed || (runtime.fingerprint == selected.fingerprint && prepared_images(selected)));
            const bool card_checks = ready && (show26::read_render_support(runtime.version, {}, false).card_checks ||
                (runtime.fingerprint == render_fingerprint && render_capabilities.card_checks));
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("ready", ready, a);
            response.AddMember("setUp", ready_marker, a);
            response.AddMember("gameMissing", (managed || !selected.run_id.empty()) && !ready_marker, a);
            response.AddMember("manualPackage", !managed && !selected.runtime.empty() &&
                !paths::contains(cache_root(), selected.runtime), a);
            response.AddMember("busy", active != task::none, a);
            response.AddMember("cardChecks", card_checks, a);
            add_card_use_notice(response, managed ? card_notice_install{install, state.dump} :
                card_notice_install{selected.runtime, selected.dump});
            add_text(response, "version", show26::game_version, a);
            add_text(response, "runtimeVersion", managed ? managed.version : selected.version, a);
            add_text(response, "runtimePath", path_to_utf8(managed ? sets::folder(cache_root(), managed.version) : selected.runtime), a);
            add_text(response, "sourcePath", path_to_utf8(managed ? state.dump : selected.dump), a);
            if (const auto length = show26_install::path_too_long(data_root()))
            {
                // Portable data lives beside show-pc.exe, so the player moves that folder; an install
                // keeps its data under %LOCALAPPDATA%, which is the folder to move.
                const auto folder = utils::properties::is_portable() ? data_root().parent_path() : data_root();
                rapidjson::Value deep(rapidjson::kObjectType);
                add_text(deep, "path", path_to_utf8(folder), a);
                deep.AddMember("length", static_cast<std::uint64_t>(*length), a);
                deep.AddMember("limit", static_cast<unsigned>(show26_install::path_warning_length), a);
                response.AddMember("deepFolder", deep, a);
            }
            if (ready && active != task::cards)
            {
                const auto content = managed ? show26::read_managed_card_content(install) :
                    show26::read_card_content(runtime.root, selected.run(), legacy_card_import_record(selected));
                rapidjson::Value cards(rapidjson::kObjectType);
                cards.AddMember("catalogue", content.catalogue, a);
                cards.AddMember("pictures", content.pictures, a);
                if (card_checks)
                    add_text(cards, "state", show26::card_state_name(show26::read_card_state(
                        managed ? managed_card_state(install) : legacy_card_state(selected),
                        card_install_key(managed ? state.dump : selected.dump))), a);
                if (content.imported)
                {
                    const auto& stamp = *content.imported;
                    rapidjson::Value imported(rapidjson::kObjectType);
                    imported.AddMember("cards", stamp.cards, a);
                    add_text(imported, "date", std::string_view(stamp.finished).substr(0, 10), a);
                    add_text(imported, "finished", stamp.finished, a);
                    if (stamp.changed.has_value()) imported.AddMember("changed", *stamp.changed, a);
                    cards.AddMember("import", imported, a);
                }
                response.AddMember("cardContent", cards, a);
            }
            // The Mods page appears only for a package that declares "mod-overlay-v1"; probe the
            // package in the background so the page can decide without waiting for Settings.
            const auto fingerprint = ready_marker ? (managed ? managed.fingerprint : selected.fingerprint) : std::string{};
            if (ready_marker) probe_render_size(fingerprint, false, true);
            const bool mods_known = !fingerprint.empty() && fingerprint == render_fingerprint;
            response.AddMember("modsKnown", mods_known, a);
            response.AddMember("mods", mods_known && render_capabilities.mod_overlay, a);
            response.AddMember("startOver", ready && mods_known && render_capabilities.start_over, a);
            response.AddMember("startOverBusy", reset_busy(), a);
            if (ready_marker && !ready)
                add_text(response, "runtimeError", runtime.error.empty() ? "Run Verify Files or Set up again." : runtime.error, a);
        }

        // Reads the careers again, after ending a change that was cut off. Not while anything may use the run.
        void read_careers(fs::path run, const bool list)
        {
            careers.reading = true;
            careers_worker = std::jthread([run = std::move(run), list]
            {
                std::optional<std::vector<show26_careers::career>> found;
                bool looked{};
                try
                {
                    std::lock_guard reading(careers_reading);
                    bool idle{};
                    {
                        std::lock_guard lock(mutex);
                        idle = active == task::none && !closing;
                    }
                    if (idle && !play_unsure)
                    {
                        looked = list;
                        if (careers_whole(run) && list) found = show26_careers::list(run, known_careers());
                    }
                }
                catch (const std::exception&) { utils::logger::write("Show 26 careers: could not be read (error)"); }
                std::lock_guard lock(mutex);
                careers.playing = looked && !found;
                if (found)
                {
                    careers.run = run;
                    careers.list = std::move(*found);
                    careers.read = true;
                }
                careers.reading = false;
            });
        }

        // Settings, Road to the Show tokens. Only for a package that brings missing saves back by itself.
        void careers_status(rapidjson::Document& response, const bool refresh)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto state = persistent::read(install_root());
            const auto selected = read_selection();
            const auto run = install_root() / "run";
            const bool set_up = state.valid && state.selected() && regular(run / "preview26.json");
            const auto keeper = set_up ? save_keeper(state, selected) : std::optional(false);
            std::lock_guard lock(mutex);
            const auto& report = results[static_cast<std::size_t>(task::tokens)];
            const bool offered = keeper.value_or(false), playing = active == task::play || play_unsure;
            if (refresh && offered && active == task::none && !playing && !careers.reading && !closing) read_careers(run, true);
            const bool known = careers.read && same_path(careers.run, run);
            response.AddMember("offered", offered, a);
            response.AddMember("asking", !keeper, a);
            response.AddMember("busy", active == task::tokens, a);
            response.AddMember("blocked", active != task::none, a);
            response.AddMember("reading", careers.reading, a);
            response.AddMember("playing", playing || careers.playing, a);
            response.AddMember("read", known, a);
            add_text(response, "result", report.message.empty() ? std::string_view(report.code) : "failed", a);
            rapidjson::Value list(rapidjson::kArrayType);
            if (known) for (const auto& value : careers.list)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                add_text(item, "id", value.id, a);
                add_text(item, "title", value.title, a);
                item.AddMember("saved", value.saved, a);
                if (value.tokens) item.AddMember("tokens", *value.tokens, a);
                else add_text(item, "problem", value.problem, a);
                if (value.undo)
                {
                    item.AddMember("undo", *value.undo, a);
                    add_text(item, "copy", value.copy, a);
                    add_text(item, "state", value.state, a);
                    if (value.older) item.AddMember("older", true, a);
                }
                list.PushBack(item, a);
            }
            response.AddMember("careers", list, a);
            response.AddMember("gameFirst", careers.last == show26_careers::ended::game_first, a);
            // Said once, when the interrupted change is over.
            const auto notice = utils::properties::load(tokens_notice).value_or("");
            if (set_up && !careers.reading && active != task::tokens && !notice.empty())
            {
                const auto space = notice.find(' ');
                add_text(response, "notice", std::string_view(notice).substr(0, space), a);
                if (space != notice.npos) response.AddMember("noticeSaved", static_cast<std::int64_t>(std::strtoll(notice.c_str() + space, nullptr, 10)), a);
                utils::properties::store(tokens_notice, "");
            }
        }

        // The copies of the player's progress, and the one to offer: only while the game is set up and has none.
        // Reads files, so it doesn't hold the mutex for that.
        void progress_status(rapidjson::Document& response)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            bool idle{};
            {
                std::lock_guard lock(mutex);
                idle = active == task::none;
                const auto& report = results[static_cast<std::size_t>(task::put_back)];
                response.AddMember("busy", active == task::put_back, a);
                response.AddMember("blocked", !idle, a);
                add_text(response, "result", report.code, a);
                add_text(response, "message", report.message, a);
                if (active == task::put_back) return;
            }
            const auto store = progress_store();
            const auto state = persistent::read(install_root());
            const auto selected = read_selection();
            const auto place = progress_at(state, selected);
            const bool set_up = !place.run.empty() && regular(place.run / "preview26.json");
            const auto keeper = save_keeper(state, selected);
            const bool own = set_up && show26_progress::has_progress(place.run);
            // No old copy gets in before a save that the game brings back itself, nor while nobody knows whether it does.
            const bool waits = set_up && !own && keeper.value_or(true) && show26_progress::keeper_brings_back(place.run);
            // A change of a career was cut off and isn't over. Until it is, the career can be missing: no copy is offered.
            // The game may have a later one than ours and brings it back itself.
            const bool changing = set_up && show26_careers::under_way(place.run);
            bool game_first{};
            if (changing)
            {
                std::lock_guard lock(mutex);
                game_first = careers.last == show26_careers::ended::game_first;
                if (active == task::none && !careers.reading && !closing && std::chrono::steady_clock::now() - careers.looked > 10s) read_careers(place.run, false);
            }
            const bool progress = own || waits || changing;
            if (changing && !own) add_text(response, "keeper", game_first ? "waits" : "asking", a);
            else if (waits) add_text(response, "keeper", keeper ? "waits" : "asking", a);
            const auto all = show26_progress::copies(store);
            // The page asks often, and this reads the copies: only when they are other ones than last time, or after
            // a minute, in case one couldn't be read just then.
            static std::mutex lost_mutex;
            static std::pair<std::string, show26_progress::page_info> last_page;
            static std::chrono::steady_clock::time_point lost_read;
            show26_progress::page_info page;
            {
                auto which = place.line + " " + (set_up ? place.version : "");
                for (const auto& value : all) which += ' ' + value.id;
                std::lock_guard lock(lost_mutex);
                const auto now = std::chrono::steady_clock::now();
                if (last_page.first != which || now - lost_read > std::chrono::minutes(1))
                {
                    last_page = {which, show26_progress::for_page(store, all, place.line, set_up ? place.version : "")};
                    lost_read = now;
                }
                page = last_page.second;
            }
            rapidjson::Value list(rapidjson::kArrayType);
            for (const auto& value : all)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                add_text(item, "id", value.id, a);
                if (page.empty.contains(value.id)) item.AddMember("empty", true, a);
                if (page.lost.contains(value.id)) item.AddMember("lostSave", true, a);
                item.AddMember("made", value.made, a);
                add_text(item, "version", value.version, a);
                add_text(item, "kind", value.end == show26_progress::ending::crashed ? "crashed" : value.sound ? "" : "incomplete", a);
                list.PushBack(item, a);
            }
            response.AddMember("copies", list, a);
            response.AddMember("setUp", set_up, a);
            response.AddMember("progress", progress, a);
            add_text(response, "folder", path_to_utf8(store), a);
            const auto program = versioned_start::host_for(install_root());
            if (!program.empty()) add_text(response, "program", program, a);
            // Said once: a put-back that was cut off didn't replace what was played after it.
            if (utils::properties::load(progress_stays) == "true")
            {
                response.AddMember("stays", true, a);
                utils::properties::store(progress_stays, "");
            }
            add_text(response, "preferred", page.preferred, a);
            if (set_up && !progress && idle && !page.preferred.empty()) add_text(response, "offer", page.preferred, a);
        }

        std::string selected_render_fingerprint()
        {
            const auto state = persistent::read(install_root());
            if (!state.valid) return {};
            return state.selected() ? state.selected().fingerprint : read_selection().fingerprint;
        }

        bool render_selection_changing()
        {
            return active == task::setup || active == task::update || active == task::restore;
        }

        std::string_view render_block_reason(const std::string& fingerprint)
        {
            if (!versioned_start::unlocked()) return "launcherStarting";
            if (active == task::play) return std::string_view(phase) == "preparing" ? "preparing" : "running";
            if (pending_render) return render_waiting_for_play ? "running" : "preparing";
            if (render_selection_changing()) return "preparing";
            if (fingerprint.empty()) return "setupRequired";
            if (fingerprint == probing_render_fingerprint) return "checking";
            if (fingerprint != render_fingerprint)
                return fingerprint == checked_render_fingerprint ? "unavailable" : "checking";
            if (render_requires_carry) return "needsCarry";
            if (std::ranges::count(render_capabilities.sizes, true) == 1) return "noSizes";
            return {};
        }

        void render_status(rapidjson::Document& response, const std::string& fingerprint, bool refused = false)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto known = !fingerprint.empty() && fingerprint == render_fingerprint;
            const auto support = known ? render_capabilities : show26::render_support{};
            add_text(response, "value", render_name(saved_render_size()), a);
            add_text(response, "pending", pending_render ? render_name(*pending_render) : "", a);
            const auto reason = render_block_reason(fingerprint);
            add_text(response, "phase", reason == "checking" || reason == "preparing" || reason == "running" ? reason : "", a);
            add_text(response, "reason", reason, a);
            response.AddMember("blocked", !reason.empty(), a);
            response.AddMember("needsCarryUpdate", known && render_requires_carry, a);
            for (const auto experimental : {false, true})
            {
                rapidjson::Value sizes(rapidjson::kArrayType);
                for (unsigned index = 0; index < show26::render_sizes.size(); ++index)
                {
                    if (!support.sizes[index] || (experimental && !support.experimental[index])) continue;
                    const auto name = show26::render_sizes[index];
                    sizes.PushBack(rapidjson::Value(name.data(), static_cast<rapidjson::SizeType>(name.size()), a), a);
                }
                response.AddMember(rapidjson::StringRef(experimental ? "experimental" : "sizes"), sizes, a);
            }
            add_text(response, "message", refused ? "Show 26 is busy or the render size is unavailable." :
                results[static_cast<std::size_t>(task::render)].message, a);
            if (!refused) add_setup_error(response, results[static_cast<std::size_t>(task::render)].code,
                results[static_cast<std::size_t>(task::render)].path);

            // The one-time note for a size the launcher picked, until Settings has shown it.
            const auto note = utils::properties::load(render_auto_property).value_or("");
            const auto space = note.find(' ');
            const auto noted = space == note.npos ? std::nullopt : show26::parse_render_size(note.substr(0, space));
            std::uint64_t noted_mib{};
            const bool number = space != note.npos && std::from_chars(note.data() + space + 1,
                note.data() + note.size(), noted_mib).ptr == note.data() + note.size() && space + 1 < note.size();
            if (noted && number && *noted != show26::render_size::full && saved_render_size() == *noted &&
                utils::properties::load(render_auto_seen_property).value_or("") != "true")
            {
                rapidjson::Value automatic(rapidjson::kObjectType);
                add_text(automatic, "size", render_name(*noted), a);
                automatic.AddMember("mib", noted_mib, a);
                response.AddMember("autoSize", automatic, a);
            }

            const auto card = utils::gpu::ready();
            rapidjson::Value shadows(rapidjson::kObjectType);
            shadows.AddMember("offered", known && support.shadow_scale, a);
            add_text(shadows, "value", show26::shadow_settings[static_cast<unsigned>(saved_shadow_setting())], a);
            rapidjson::Value automatic(rapidjson::kObjectType);
            automatic.AddMember("checking", !card, a);
            if (card)
            {
                automatic.AddMember("on", show26::resolve_shadows(show26::shadow_setting::automatic, *card).on, a);
                automatic.AddMember("detected", card->found, a);
                add_text(automatic, "name", card->found ? card->name : "", a);
                automatic.AddMember("mib", card->dedicated_mib, a);
            }
            shadows.AddMember("auto", automatic, a);
            response.AddMember("shadows", shadows, a);

            rapidjson::Value spread_lighting(rapidjson::kObjectType);
            spread_lighting.AddMember("offered", support.spread_lighting, a);
            add_text(spread_lighting, "value", show26::saved_spread_lighting() ? "on" : "off", a);
            response.AddMember("spreadLighting", spread_lighting, a);
        }
    }

    mods_location mods_place()
    {
        std::lock_guard lock(mutex);
        mods_location location;
        location.install = install_root();
        const auto state = persistent::read(location.install);
        const auto selected = read_selection();
        // The app0 folder recorded at Set up: the managed selection's dump, or the legacy run's
        // preview26.json inputs (show26.json) when the managed selection has none.
        location.base = !state.dump.empty() ? state.dump : selected.dump;
        if (!state.valid) return location;
        const auto& managed = state.selected();
        location.installed = managed ? regular(location.install / "run" / "preview26.json") : prepared(selected);
        const auto fingerprint = managed ? managed.fingerprint : selected.fingerprint;
        location.overlay = !fingerprint.empty() && fingerprint == render_fingerprint &&
            render_capabilities.mod_overlay;
        if (location.installed) probe_render_size(fingerprint, false, true);
        return location;
    }

    mods_package mods_tools()
    {
        const auto state = persistent::read(install_root());
        if (!state.valid) return {};
        const auto package = state.selected() ? managed_runtime(state.selected()) : show26::read_package(read_selection().runtime);
        if (!package.error.empty()) return {};
        return {package.root, package.python};
    }

    void start_over_command(bool start, rapidjson::Document& response)
    {
        std::lock_guard lock(mutex);
        if (!start)
        {
            const auto& report = results[static_cast<std::size_t>(task::reset)].reset;
            return write_start_over(response, active == task::reset ? start_over::result{"running"} : report);
        }
        const auto install = install_root();
        const auto state = persistent::read(install);
        const auto selected = read_selection();
        const auto fingerprint = state.selected() ? state.selected().fingerprint : selected.fingerprint;
        if (!state.valid || !(state.selected() ? regular(install / "run" / "preview26.json") : prepared(selected)) ||
            fingerprint.empty() || fingerprint != render_fingerprint || !render_capabilities.start_over)
            return write_start_over(response, {"unavailable"});
        auto run = state.selected() ? install / "run" : selected.run();
        if (reset_busy() || !start_over::begin(show26::key)) return write_start_over(response, {"busy"});
        bool started{};
        auto& report = results[static_cast<std::size_t>(task::reset)].reset;
        try { started = begin(task::reset); }
        catch (const std::exception&)
        {
            start_over::finish();
            report = {"unconfirmed", {}, std::move(run)};
            return write_start_over(response, report);
        }
        if (started)
        {
            report.folder = std::move(run);
            return write_start_over(response, {"running"});
        }
        start_over::finish();
        write_start_over(response, {"busy"});
    }

    std::filesystem::path start_over_folder()
    {
        std::lock_guard lock(mutex);
        return results[static_cast<std::size_t>(task::reset)].reset.folder;
    }

    bool busy() { std::lock_guard lock(mutex); return active != task::none || checking_channel; }
    bool playing() { std::lock_guard lock(mutex); return active == task::play; }
    close_work active_close_work()
    {
        std::lock_guard lock(mutex);
        return {.play = active == task::play, .setup = active == task::setup, .verify = active == task::verify,
            .preview_cards = active == task::cards || card_check_task(active)};
    }

    void channel_command(const char* command, const rapidjson::Value& request, rapidjson::Document& response)
    {
        const std::string_view action(command);
        std::lock_guard lock(mutex);
        const auto selected = selected_channel();
        if (active == task::none && !checking_channel && checked_channel && *checked_channel != selected)
        {
            checked_channel.reset();
            offered_package.reset();
            offered_set.reset();
            channel_error = {};
            check_failed = check_note = false;
            needs_version.clear();
            needs_launcher.clear();
            channel_import_error = {};
            unpublished = false;
        }
        const auto is_offline = offline();
        if (action == "release")
        {
            const auto version = field(request, "version");
            const auto tag = offered_set && offered_set->set.version == version ? offered_set->tag :
                offered_package && offered_package->set.version == version ? offered_package->tag : std::string{};
            response.SetBool(!is_offline && downloaded_zip_commands::open_release(release_repo, tag));
            return;
        }
        if (action == "set")
        {
            const auto value = field(request, "channel");
            const bool valid = value.empty() || value == "stable" || value == "beta";
            response.SetBool(valid && active == task::none && !checking_channel &&
                utils::properties::store(channel_property, value));
            return;
        }
        if (action == "check")
        {
            response.SetBool(false);
            if (is_offline || active != task::none || !versioned_start::unlocked()) return;
            const auto reason = field(request, "reason");
            const bool play = reason == "play";
            const bool home = reason == "home";
            const bool background = request.IsObject() && request.HasMember("background") && request["background"].IsTrue();
            if (play && !game_channel_commands::background_checks_allowed()) return;
            const auto cached = game_channel_commands::load_notice(show26::key);
            if (background && (!persistent::read(install_root()).selected() ||
                !game_channel_commands::notice_due(cached, selected))) return;
            if (checking_channel)
            {
                response.SetBool(true);
                return;
            }
            const auto now = update_notice::now_ms();
            if ((play && checks.play_after(now, cached && cached->channel == selected ? cached : std::nullopt)) ||
                (home && !checks.home_due(now))) return;
            start_check(selected, !play && !home && !background, now);
            response.SetBool(true);
            return;
        }
        if (action == "cancel")
        {
            response.SetBool(active == task::download);
            if (active == task::download) worker.request_stop();
            return;
        }
        const auto launcher = launcher_version();
        const auto root = cache_root();
        const auto installed = read_selection();
        const auto state = persistent::read(install_root());
        const auto cleanable = persistent::can_clean(state);
        if (action == "cleanup")
        {
            response.SetBool(cleanable && begin(task::cleanup));
            return;
        }
        if (action == "get" && cleanable && !checked_cleanup && begin(task::cleanup, {}, {}, {}, false, "background"))
            checked_cleanup = true;
        const auto installed_version = state.current ? state.current.version : installed.version;
        const auto newer = [&](std::string_view version)
        {
            return installed_version.empty() || release_channel::compare(version, installed_version) > 0;
        };
        const auto cached = packages::newest(root, selected, launcher);
        const auto cached_set = sets::newest(root, selected, launcher);
        const bool uses_sets = offered_set || state.selected() || (cached_set &&
            (!cached || release_channel::compare(cached_set->version, cached->set.version) >= 0) &&
            (!offered_package || release_channel::compare(cached_set->version, offered_package->set.version) >= 0));
        const auto cached_notice = game_channel_commands::load_notice(show26::key);
        const auto usable = cached_notice && cached_notice->channel == selected ? cached_notice : std::nullopt;
        const auto refused = game_channel_commands::declined_version(show26::key);
        const auto sets_status = persistent::set_channel(state,
            {installed_version, cached_set ? cached_set->version : "", launcher, refused},
            offered_set ? offered_set->set.version : "", offered_package ? std::nullopt : usable, is_offline);
        const auto available = !uses_sets && offered_package && newer(offered_package->set.version) &&
            (!cached || release_channel::compare(offered_package->set.version, cached->set.version) > 0);
        const auto rollback = state.rollback();
        const auto restore = rollback ? rollback.version :
            state.previous_legacy && prepared(installed) && prepared_images(installed) ? installed.version : std::string{};
        const bool has_run = state.selected() || !installed.run_id.empty();
        const auto version = field(request, "version");
        if (action == "update")
        {
            response.SetBool(uses_sets && sets_status.ready && has_run &&
                version == cached_set->version && begin(task::update, {}, {}, {}, false, version));
            return;
        }
        if (action == "restore")
        {
            if (state.valid && !restore.empty() && version == restore) restore_left = state.trial ? state.trial.version : installed_version;
            response.SetBool(state.valid && !restore.empty() && version == restore &&
                begin(task::restore, {}, {}, {}, false, version));
            return;
        }
        if (action == "download")
        {
            const bool matches = uses_sets ? sets_status.available && version == offered_set->set.version :
                available && version == offered_package->set.version;
            auto files = downloaded_zip_commands::selection(request);
            response.SetBool(!is_offline && matches &&
                (!downloaded_zip_commands::manual(request) || !files.empty()) &&
                begin(task::download, {}, {}, {}, false, {}, {}, {}, std::move(files)));
            return;
        }
        const auto previous = cached && installed.version != cached->set.version
            ? read_previous(cached->set.version) : selection{};
        const auto reopen = cached && !previous.run_id.empty() && previous.fingerprint == cached->fingerprint &&
            same_path(previous.runtime, packages::folder(root, cached->set.version));
        const auto downloaded = cached && (newer(cached->set.version) || reopen);
        const bool transferring = active == task::download || (active == task::setup && (offered_package || offered_set) &&
            setup_step >= step::download && setup_step < step::prepare);
        const bool checking = checking_channel;
        const bool changing = active == task::update || active == task::restore;
        const bool cleaning = active == task::cleanup;
        const bool confirming = active == task::play && std::string_view(phase) == "confirming";
        const auto channel_phase = transferring && work.stage == work_stage::unpacking ? "unpacking" :
            transferring ? "downloading" : checking ? "checking" : changing ? "preparing" : cleaning ? "cleaning" :
            confirming ? "confirming" : sets_status.phase == "pending" ? "pending" : !channel_error.message.empty() ? "error" :
            uses_sets && !sets_status.phase.empty() ? sets_status.phase.c_str() : !is_offline && available ? "available" :
            !uses_sets && downloaded ? "ready" : is_offline ? "offline" : unpublished ? "unpublished" :
            (offered_package || offered_set) ? "up-to-date" : "idle";
        const auto latest = uses_sets ?
            (transferring && offered_set ? offered_set->set.version : sets_status.latest) :
            ((available || transferring) && offered_package ? offered_package->set.version :
             cached ? cached->set.version : installed_version);
        if (!kept_bytes && !cleaning)
            kept_bytes = persistent::kept_bytes(install_root(), root);
        response.SetObject();
        auto& a = response.GetAllocator();
        add_text(response, "game", show26::key, a);
        add_text(response, "setting", channel_setting(), a);
        add_text(response, "channel", release_channel::channel_name(selected), a);
        add_text(response, "installed", installed_version, a);
        add_text(response, "trialVersion", state.trial.version, a);
        add_text(response, "bundled", uses_sets ? (cached_set ? cached_set->version : "") :
            (cached ? cached->set.version : ""), a);
        add_text(response, "latest", latest, a);
        add_text(response, "phase", channel_phase, a);
        add_text(response, "error", channel_error.message, a);
        add_setup_error(response, channel_error.code, channel_error.path);
        response.AddMember("checkFailed", check_failed, a);
        response.AddMember("checkNote", check_note, a);
        if (sets_status.available)
            downloaded_zip_commands::status(response, a, downloaded_zip::assets(offered_set->set.parts), channel_import_error);
        if (!is_offline && available)
        {
            const auto& set = offered_package->set;
            downloaded_zip_commands::status(response, a,
                std::array{downloaded_zip::asset{set.name, set.sha256, set.size}}, channel_import_error);
        }
        response.AddMember("busy", checking || transferring || changing || cleaning, a);
        response.AddMember("blocked", active != task::none || checking, a);
        response.AddMember("downloadCancelable", active == task::download, a);
        response.AddMember("hasRun", has_run, a);
        response.AddMember("multipart", uses_sets, a);
        add_text(response, "restore", restore, a);
        response.AddMember("requiresOnline", state.trial && !persistent::offline_can_confirm(
            server_digest(state.current), server_digest(state.trial)), a);
        if (!legacy_review)
        {
            const auto stored = utils::properties::load("show26-legacy-review").value_or("");
            if (!stored.empty() && stored.size() <= 8 && stored.find_first_not_of("0123456789") == stored.npos)
                legacy_review = static_cast<unsigned>(std::stoul(stored));
        }
        if (legacy_review)
        {
            response.AddMember("legacyReview", *legacy_review, a);
            if (*legacy_review) add_text(response, "legacyReviewPath", path_to_utf8(held_review.empty() ? root : held_review), a);
        }
        response.AddMember("reopen", reopen, a);
        response.AddMember("carryOver", downloaded && cached->carry_over && !reopen, a);
        response.AddMember("missing", uses_sets ? (sets_status.available ? missing_parts : 0) :
            (available ? packages::missing_bytes(root, offered_package->set) : 0), a);
        response.AddMember("done", transferring ? bytes_done : 0, a);
        response.AddMember("total", transferring ? bytes_total : 0, a);
        response.AddMember("speed", transferring ? bytes_per_second : 0, a);
        if (transferring || changing) add_work(response);
        response.AddMember("keptBytes", kept_bytes.value_or(0), a);
        response.AddMember("canClean", cleanable, a);
        response.AddMember("cleanupRetry", retry_cleanup, a);
        if (!archived_saves) archived_saves = persistent::has_archives(install_root());
        response.AddMember("archivedSaves", *archived_saves, a);
        add_text(response, "cleanupNotice", utils::properties::load(cleanup_notice).value_or(""), a);
        add_text(response, "needsLauncher", needs_launcher, a);
        add_text(response, "needsVersion", needs_version, a);

        auto update = active == task::none && !checking ? sets_status.notice : update_notice::notice{};
        if (update.kind == "available" && offered_set && offered_set->set.version == update.version)
            update.size = missing_parts;
        rapidjson::Value notice(rapidjson::kObjectType);
        add_text(notice, "kind", update.kind, a);
        add_text(notice, "declined", refused, a);
        add_text(notice, "version", update.version, a);
        notice.AddMember("size", update.size, a);
        add_text(notice, "minLauncher", update.min_launcher, a);
        notice.AddMember("due", state.valid && state.selected() && game_channel_commands::notice_due(cached_notice, selected), a);
        notice.AddMember("checkedAt", usable ? usable->checked_at : 0, a);
        notice.AddMember("playAfter", checks.play_after(update_notice::now_ms(), usable), a);
        response.AddMember("update", notice, a);
    }

    std::string download_stable_set(std::string& version)
    {
        version.clear();
        if (offline()) return "Offline mode.";
        auto checked = check_feed(release_channel::channel::stable, std::stop_token{});
        const auto launcher = launcher_version();
        const auto root = cache_root();
        const show26_packages::progress report{};
        if (checked.multipart)
        {
            version = checked.multipart->set.version;
            const auto result = sets::fetch(root, *checked.multipart, report, checked_download::download_file);
            if (!result.error.empty()) return result.error;
            if (result.package != sets::folder(root, version))
                return "The Show 26 set was not assembled in the package cache.";
            const auto newest = sets::newest(root, release_channel::channel::stable, launcher);
            if (!newest || newest->version != version)
                return "The assembled Show 26 set is not the newest stable one.";
            return {};
        }
        if (checked.offer)
        {
            version = checked.offer->set.version;
            const auto result = packages::fetch(root, *checked.offer, false, {}, report, checked_download::download_file);
            if (!result.error.empty()) return result.error;
            if (result.package != packages::folder(root, version))
                return "The Show 26 package was not assembled in the package cache.";
            const auto newest = packages::newest(root, release_channel::channel::stable, launcher);
            if (!newest || newest->set.version != version)
                return "The assembled Show 26 package is not the newest stable one.";
            return {};
        }
        version = checked.needs_version;
        return checked.error.empty() ? "No Show 26 package is available on Stable." : checked.error;
    }

    void stop()
    {
        {
            std::lock_guard lock(mutex);
            closing = true;
            worker.request_stop();
            check_worker.request_stop();
            render_probe_worker.request_stop();
        }
        if (careers_worker.joinable()) careers_worker.join();
        if (worker.joinable()) worker.join();
        if (check_worker.joinable()) check_worker.join();
        // It reads settings and package files, so it has to end before static objects are destroyed.
        if (render_probe_worker.joinable()) render_probe_worker.join();
    }

    diagnostics_selection read_diagnostics_selection()
    {
        // Read only bounded metadata from the selected package and run. Status can
        // read the checksum inventory and start a render probe.
        const auto package_manifest = [](const fs::path& package, std::string_view version)
        {
            if (!versions::valid_version(version) || !regular(package / "show26-package.json")) return false;
            const auto bytes = versions::read_record(package / "show26-package.json");
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            if (!doc.IsObject()) return false;
            const auto format = doc.FindMember("format");
            return format != doc.MemberEnd() && format->value.IsInt() && format->value.GetInt() == 1 &&
                field(doc, "version") == version;
        };
        const auto setting = channel_setting();
        const auto root = install_root();
        const auto state = persistent::read(root);
        if (!state.valid) return {"missing", {}, setting};
        if (const auto& selected = state.selected(); selected)
            return {regular(root / "run" / "preview26.json") ? "setUp" : "missing",
                selected.version, setting, static_cast<bool>(state.trial),
                package_manifest(sets::folder(cache_root(), selected.version), selected.version), root / "run", state.dump};

        const auto legacy = read_selection();
        if (legacy.run_id.empty())
        {
            const auto record = paths::inspect(data_root() / "user" / "show26.json", true);
            return {record.present || record.error != paths::path_error::none ? "missing" : "notSetUp", {}, setting};
        }
        if (!versions::valid_version(legacy.version) || !show23::is_local_path(legacy.runtime) ||
            !show23::is_local_path(legacy.dump)) return {"missing", {}, setting};
        return {regular(legacy.run() / "preview26.json") && prepared(legacy) ? "setUp" : "missing",
            legacy.version, setting, false, package_manifest(legacy.runtime, legacy.version), legacy.run(), legacy.dump};
    }

    void append_tile(rapidjson::Document& games)
    {
        std::lock_guard lock(mutex);
        auto& a = games.GetAllocator();
        rapidjson::Value tile(rapidjson::kObjectType);
        add_text(tile, "key", show26::key, a);
        tile.AddMember("wine", utils::nt::is_wine_environment(), a);
        add_text(tile, "displayName", show26::title, a);
        support_commands::write_port(tile, a, show26::port);
        add_text(tile, "titleId", show26::title_id, a);
        add_text(tile, "playableVersion", show26::game_version, a);
        const auto selected = read_selection();
        const auto state = persistent::read(install_root());
        const auto managed = state.selected().version;
        add_text(tile, "state", active == task::play ? "playing" : active == task::setup ? "settingUp" :
            (!managed.empty() && regular(install_root() / "run" / "preview26.json")) || prepared(selected)
            ? "setUp" : selected.run_id.empty() && managed.empty() ? "notSetUp" : "missing", a);
        rapidjson::Value art(rapidjson::kObjectType);
        add_text(art, "card", "show26-card.png", a);
        add_text(art, "banner", "show23-banner.png", a);
        add_text(art, "thumb", "show26-thumb.png", a);
        tile.AddMember("art", art, a);
        rapidjson::Value features(rapidjson::kObjectType);
        features.AddMember("preview", true, a);
        features.AddMember("runtimeChannel", true, a);
        features.AddMember("versus", false, a);
        // The Mods page follows the package's "mod-overlay-v1" capability only, and the cached answer
        // may arrive after this list: the page asks get-show26 again until it is known.
        const auto fingerprint = state.selected() ? state.selected().fingerprint :
            prepared(selected) ? selected.fingerprint : std::string{};
        const bool known = !fingerprint.empty() && fingerprint == render_fingerprint;
        features.AddMember("mods", known && render_capabilities.mod_overlay, a);
        features.AddMember("modsKnown", known, a);
        tile.AddMember("features", features, a);

        rapidjson::Value commands(rapidjson::kObjectType);
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
            {"status", "get-show26"}, {"setup", "setup-show26"}, {"setupStatus", "get-show26-setup"},
            {"cancelSetup", "cancel-show26-setup"},
            {"verify", "verify-show26"}, {"verifyStatus", "get-show26-verify"},
            {"cards", "fetch-show26-cards"}, {"cardsStatus", "get-show26-cards"}, {"cancelCards", "cancel-show26-cards"},
            {"play", "play-show26"}, {"playStatus", "get-show26-play"}, {"stopPlay", "stop-show26-play"}})
            add_text(commands, name, value, a);
        tile.AddMember("commands", commands, a);
        games.PushBack(tile, a);
    }

    void register_commands(cef::cef_ui& ui)
    {
        play_ui = &ui;
        constexpr auto blocked = "Show 26 is busy or the launcher is still starting.";
        {
            // A power cut can have left a career out of its place: before the page looks for progress.
            std::lock_guard lock(mutex);
            if (const auto run = install_root() / "run"; show26_careers::under_way(run)) read_careers(run, false);
        }
        ui.add_command("get-show26", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            status(response);
        });
        ui.add_command("get-show26-render-size", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto fingerprint = selected_render_fingerprint();
            probe_render_size(fingerprint, request.IsObject() && request.HasMember("refresh") && request["refresh"].IsTrue());
            // The first Settings view after the package reports its sizes decides a size the player never chose.
            // Detection runs on a background thread; until it is known this waits for the next poll.
            if (const auto card = utils::gpu::ready(); card && !fingerprint.empty() && fingerprint == render_fingerprint &&
                render_block_reason(fingerprint).empty())
                choose_first_render_size(render_capabilities, render_requires_carry, *card);
            render_status(response, fingerprint);
        });
        ui.add_command("set-show26-shadows", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto value = field(request, "value");
            const bool accepted = show26::parse_shadow_setting(value).has_value() &&
                utils::properties::store(show26::shadow_property, value);
            if (accepted)
            {
                utils::logger::write("Show 26 lighter shadows setting: {}", value);
            }
            render_status(response, selected_render_fingerprint());
            response.AddMember("accepted", accepted, response.GetAllocator());
        });
        ui.add_command("set-show26-spread-lighting", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto fingerprint = selected_render_fingerprint();
            const auto value = field(request, "value");
            bool accepted = !fingerprint.empty() && fingerprint == render_fingerprint &&
                render_capabilities.spread_lighting && show26::parse_spread_lighting(value).has_value();
            if (accepted && utils::properties::load(show26::spread_lighting_property) != value)
            {
                utils::properties::store(show26::spread_lighting_property, value);
                accepted = utils::properties::load(show26::spread_lighting_property) == value;
                if (accepted) utils::logger::write("Show 26 spread lighting setting: {}", value);
            }
            render_status(response, fingerprint);
            response.AddMember("accepted", accepted, response.GetAllocator());
        });
        ui.add_command("ack-show26-render-auto", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            utils::properties::store(render_auto_seen_property, "true");
            response.SetBool(true);
        });
        ui.add_command("set-show26-render-size", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto fingerprint = selected_render_fingerprint();
            const auto value = field(request, "value");
            const auto size = show26::parse_render_size(value);
            // A feed check, download or other task that keeps the selection can finish before Prepare.
            const bool accepted = size && render_block_reason(fingerprint).empty() &&
                render_capabilities.supports(*size) && (active != task::none || begin(task::render, {}, {}, {}, false, value));
            if (accepted)
            {
                pending_render = size;
                results[static_cast<std::size_t>(task::render)] = {};
            }
            render_status(response, fingerprint, !accepted);
        });
        ui.add_command("setup-show26", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const bool fresh = request.IsObject() && request.HasMember("freshRun") && request["freshRun"].IsTrue();
            auto files = downloaded_zip_commands::selection(request);
            const auto started = (!downloaded_zip_commands::manual(request) || !files.empty()) &&
                begin(task::setup, utf8_to_path(field(request, "dump")),
                utf8_to_path(field(request, "runtime")), {}, fresh, field(request, "packageVersion"),
                field(request, "confirmFresh"), field(request, "downloadVersion"), std::move(files));
            reply(task::setup, response, started ? "" : blocked);
        });
        ui.add_command("cancel-show26-setup", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const bool download_only = request.IsObject() && request.HasMember("downloadOnly") && request["downloadOnly"].IsTrue();
            const bool can_cancel = active == task::setup && setup_step < step::finish &&
                (!download_only || setup_step == step::download);
            if (can_cancel) worker.request_stop();
            response.SetBool(can_cancel);
        });
        ui.add_command("verify-show26", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            reply(task::verify, response, begin(task::verify) ? "" : blocked);
        });
        ui.add_command("update-show26-package", [](const auto& request, auto& response)
        {
            channel_command("update", request, response);
        });
        ui.add_command("cleanup-show26", [](const auto& request, auto& response)
        {
            channel_command("cleanup", request, response);
        });

        ui.add_command("ack-show26-cleanup", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto notice = field(request, "notice");
            response.SetBool(!notice.empty() && utils::properties::load(cleanup_notice) == notice);
            if (response.GetBool()) utils::properties::store(cleanup_notice, "");
        });

        ui.add_command("open-show26-archive", [](const auto&, auto& response)
        {
            const auto folder = paths::inspect(install_root() / "archive");
            response.SetBool(folder.error == paths::path_error::none && folder.directory);
            if (!response.GetBool() || utils::test_instance::active()) return;
            const auto path = (folder.path / "").wstring();
            response.SetBool(reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32);
        });

        ui.add_command("get-show26-progress", [](const auto&, auto& response)
        {
            progress_status(response);
        });
        ui.add_command("put-back-show26-progress", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto id = field(request, "id");
            response.SetBool(!id.empty() && begin(task::put_back, {}, {}, {}, false, id));
        });
        ui.add_command("get-show26-careers", [](const auto& request, auto& response)
        {
            careers_status(response, request.IsObject() && request.HasMember("refresh") && request["refresh"].IsTrue());
        });
        ui.add_command("set-show26-tokens", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto id = field(request, "id"), tokens = field(request, "tokens");
            response.SetBool(!id.empty() && !tokens.empty() && begin(task::tokens, {}, {}, {}, false, id, tokens));
        });
        ui.add_command("undo-show26-tokens", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto id = field(request, "id"), copy = field(request, "copy"), career = field(request, "state");
            response.SetBool(!id.empty() && !copy.empty() && !career.empty() &&
                begin(task::tokens, {}, {}, {}, false, id, "undo " + copy + ' ' + career));
        });
        ui.add_command("rebuild-show26-cache", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            response.SetBool(begin(task::rebuild_cache));
        });
        ui.add_command("get-show26-cache", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto& report = results[static_cast<std::size_t>(task::rebuild_cache)];
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("busy", active == task::rebuild_cache, a);
            // A thrown error or a refusal has only a message.
            add_text(response, "result", report.message.empty() ? std::string_view(report.code) : "failed", a);
        });
        ui.add_command("open-show26-progress", [](const auto&, auto& response)
        {
            const auto folder = paths::inspect(progress_store());
            response.SetBool(folder.error == paths::path_error::none && folder.directory);
            if (!response.GetBool() || utils::test_instance::active()) return;
            const auto path = (folder.path / "").wstring();
            response.SetBool(reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32);
        });

        ui.add_command("restore-show26-package", [](const auto& request, auto& response)
        {
            channel_command("restore", request, response);
        });
        ui.add_command("fetch-show26-cards", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            if (offline())
                reply(task::cards, response, "Card downloads are disabled in launcher offline mode.");
            else reply(task::cards, response, begin(task::cards) ? "" : blocked);
        });
        ui.add_command("cancel-show26-cards", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            const bool running = active == task::cards || card_check_task(active);
            if (running) worker.request_stop();
            response.SetBool(running);
        });
        for (const auto& [name, operation] : {
            std::pair{"check-show26-cards", task::check_cards}, {"verify-show26-cards", task::verify_cards},
            {"repair-show26-cards", task::repair_cards}})
        {
            ui.add_command(name, [operation](const auto&, auto& response)
            {
                std::lock_guard lock(mutex);
                const auto refusal = operation == task::check_cards && offline() ?
                    "Card downloads are disabled in launcher offline mode." : begin(operation) ? "" : blocked;
                reply(operation, response, refusal);
            });
        }
        ui.add_command("open-show26-card-log", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const auto action = field(request, "action");
            const auto operation = action == "verify" ? task::verify_cards : action == "repair" ? task::repair_cards :
                action == "download" ? task::cards : task::none;
            response.SetBool(false);
            if (operation == task::none || utils::test_instance::active()) return;
            const auto& log = results[static_cast<std::size_t>(operation)].log;
            if (log.empty()) return;
            const auto file = paths::inspect(utf8_to_path(log));
            if (file.error != paths::path_error::none || file.directory) return;
            response.SetBool(reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", file.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32);
        });
        for (const auto& [name, operation] : {
            std::pair{"get-show26-setup", task::setup}, {"get-show26-verify", task::verify}, {"get-show26-cards", task::cards},
            {"get-show26-card-check", task::check_cards}, {"get-show26-card-verify", task::verify_cards},
            {"get-show26-card-repair", task::repair_cards}})
        {
            ui.add_command(name, [operation](const auto&, auto& response)
            {
                std::lock_guard lock(mutex);
                reply(operation, response);
            });
        }
        ui.add_command("play-show26", [](const auto& request, auto& response)
        {
            const auto mode = field(request, "mode");
            std::lock_guard lock(mutex);
            if (active != task::play) results[static_cast<std::size_t>(task::play)].file_warning = false;
            response.SetBool((mode == "offline" || mode == "online") &&
                begin(task::play, {}, {}, utils::string::convert(mode)));
        });
        ui.add_command("get-show26-play", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            reply(task::play, response);
            add_text(response, "phase", phase, response.GetAllocator());
            if (play_notice_install) add_card_use_notice(response, *play_notice_install);
        });
        ui.add_command("stop-show26-play", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            response.SetBool(active == task::play);
            if (active != task::play) return;
            phase = "stopping";
            presence::shared().stopped();
            play_stop.request_stop();
        });
    }
}
