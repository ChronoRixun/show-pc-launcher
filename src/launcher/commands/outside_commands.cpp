#include "std_include.hpp"
#include "outside_commands.hpp"
#include "game_channel_commands.hpp"

#include "outside/games.hpp"
#include "outside/list_source.hpp"
#include "outside/machine.hpp"
#include "outside/launch.hpp"
#include "outside/package.hpp"
#include "outside/ps3_copy.hpp"
#include "presence/presence.hpp"
#include "tools/checked_download.hpp"
#include "updater/launcher_update.hpp"
#include "versioned_start.hpp"

#include <utils/finally.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <map>
#include <thread>

namespace commands::outside_commands
{
    namespace
    {
        namespace fs = std::filesystem;

        enum class work { none, checking, downloading, installing, restoring, settingUp, starting, playing };

        struct session
        {
            const outside::known* game{};
            std::mutex mutex;
            work active{};
            // The last answer of the signed list this run, and whether it was asked at all.
            std::optional<outside::offer> answer;
            // What the offered version needs and this PC doesn't have, or doesn't say.
            outside::shortfall pc;
            outside::withdrawal_news news;
            // Before the last start the list was due to be asked again, and couldn't be.
            bool unchecked{};
            bool played{}; // the program was started this run
            // What went wrong last: list, download, space, install or restore. The details are in the log.
            std::string error;
            // The saved copy as the last check saw it, and a chosen one that didn't fit. A failed choice
            // changes nothing: the saved copy stays in use.
            std::optional<outside::copy_result> copy, refused;
            // How the last Play ended ("" before the first one), and the program's exit code.
            std::string play_end, play_found;
            // What the installed version's record says, and which version that was read for.
            std::string known_version, tag;
            bool copies_data = true, has_server{};
            // The server beside the last started program: "" when it has none, "ready", "needsFolder" or "failed".
            std::string server;
            std::uint32_t exit_code{};
            // Play found the installed version damaged, or a foreign file in it: the page offers a repair.
            bool damaged{};
            // Where files that weren't from the program went, when its folder was replaced or removed this run.
            std::string kept;
            // Only the worker of this game uses it.
            outside::reading_trouble trouble;
            std::uint64_t done{}, total{};
            double speed{};
            std::atomic_bool cancel{};
            std::jthread worker;
        };

        std::map<std::string, session, std::less<>>& sessions()
        {
            static std::map<std::string, session, std::less<>> entries;
            return entries;
        }

        std::atomic_bool shutting_down{};

        const char* name(const work value)
        {
            return std::array{"idle", "checking", "downloading", "installing", "restoring", "settingUp", "starting", "playing"}[static_cast<std::size_t>(value)];
        }

        const char* name(const outside::status value)
        {
            return std::array{"off", "unavailable", "notOffered", "needsLauncher", "upToDate", "available"}[static_cast<std::size_t>(value)];
        }

        fs::path root_of(const session& entry)
        {
            return utils::properties::get_appdata_path() / "outside" / std::string(entry.game->game);
        }

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            return field != value.MemberEnd() && field->value.IsString() ?
                std::string(field->value.GetString(), field->value.GetStringLength()) : std::string{};
        }

        session* find(const rapidjson::Value& value)
        {
            const auto entry = sessions().find(string(value, "game"));
            return entry == sessions().end() ? nullptr : &entry->second;
        }

        std::string property(const session& entry, const char* name)
        {
            return "outside-" + std::string(entry.game->game) + "-" + name;
        }

        std::string load(const session& entry, const char* name)
        {
            return utils::properties::load(property(entry, name)).value_or("");
        }

        // The withdrawn versions of the last list that could be read. They are remembered, so that a broken
        // version stays marked without a connection, and also as the version before.
        // Call without the entry's lock.
        std::vector<std::string> withdrawn_versions(session& entry)
        {
            auto remembered = outside::split_versions(load(entry, "withdrawn"));
            std::lock_guard lock(entry.mutex);
            return entry.news.with(std::move(remembered));
        }

        // How old an answer may be before Play asks again. The off-screen check makes it shorter.
        std::chrono::seconds answer_limit()
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            char text[8]{};
            std::size_t length{};
            if (utils::test_instance::active() && !getenv_s(&length, text, "LAUNCHER_FIXTURE_OUTSIDE_LIST_SECONDS") && length > 1)
                return std::chrono::seconds(std::atoi(text));
#endif
            return std::chrono::hours(1);
        }

        bool contains(const std::vector<std::string>& versions, const std::string& version)
        {
            return std::ranges::find(versions, version) != versions.end();
        }

        outside::copy_result check_saved_copy(const session& entry)
        {
            return outside::check_copy(utils::string::utf8_to_path(load(entry, "folder")),
                                       utils::string::utf8_to_path(load(entry, "eboot")), entry.game->copy);
        }

        // Beside the installed versions, so that no update, restore or repair can reach the saves.
        fs::path saves_of(const session& entry)
        {
            return utils::properties::get_appdata_path() / "outside-saves" / std::string(entry.game->game);
        }

        outside::play_settings load_settings(const session& entry)
        {
            outside::play_settings settings;
            for (const auto& [name, value] : outside::choices(settings)) outside::set_choice(settings, name, load(entry, name.c_str()));
            return settings;
        }

        struct saved_values
        {
            std::string withdrawn, folder, eboot;
            outside::play_settings settings;
            bool discord_notice{}; // the status is on, and its one-time notice wasn't dismissed yet
        };

        // Everything the page shows, with one look at the settings file: while something runs, it asks more than twice a second.
        saved_values load_saved(const session& entry)
        {
            saved_values saved;
            const auto choices = outside::choices(saved.settings);
            std::vector<std::string> names{property(entry, "withdrawn"), property(entry, "folder"), property(entry, "eboot")};
            for (const auto& [name, value] : choices) names.push_back(property(entry, name.c_str()));
            names.emplace_back(property_keys::DISCORD_PRESENCE);
            names.emplace_back(property_keys::DISCORD_PRESENCE_NOTICE);
            const auto values = utils::properties::load_list(names);
            saved.withdrawn = values[0].value_or("");
            saved.folder = values[1].value_or("");
            saved.eboot = values[2].value_or("");
            for (std::size_t i = 0; i < choices.size(); ++i) outside::set_choice(saved.settings, choices[i].first, values[i + 3].value_or(""));
            const auto at = choices.size() + 3;
            saved.discord_notice = presence::notice_pending(presence::enabled_from(values[at]), values[at + 1]);
            return saved;
        }

        // Called with the entry locked. The body runs without the lock and returns an error code or "".
        bool start(session& entry, const work kind, std::function<std::string()> body)
        {
            if (entry.active != work::none || shutting_down || !versioned_start::unlocked()) return false;
            if (entry.worker.joinable()) entry.worker.join();
            entry.active = kind;
            entry.error.clear();
            entry.cancel = false;
            entry.done = entry.total = 0;
            entry.speed = 0;
            try
            {
                entry.worker = std::jthread([&entry, body = std::move(body)]
                {
                    std::string error;
                    try { error = body(); }
                    catch (const std::exception& failure)
                    {
                        utils::logger::write("outside games: {}: {}", entry.game->game, failure.what());
                        error = "failed";
                    }
                    std::lock_guard lock(entry.mutex);
                    entry.active = work::none;
                    entry.error = entry.cancel ? std::string{} : std::move(error);
                });
                return true;
            }
            catch (const std::exception&) { entry.active = work::none; }
            return false;
        }

        // With `before_play` the player is waiting: a short limit, and a failure leaves the page's offer as it was.
        std::string check(session& entry, const bool before_play = false)
        {
            bool damaged;
            {
                std::lock_guard lock(entry.mutex);
                damaged = entry.damaged;
            }
            // For a damaged version the newest one is offered as if none was installed: that repairs it.
            const auto installed = damaged ? std::string{} : outside::read_selection(root_of(entry)).current;
            auto answer = outside::look_up(*entry.game, installed, launcher_update::running_version(), before_play ? 3 : 10);
            const bool answered = answer.state != outside::status::unavailable && answer.state != outside::status::off;
            // Without the entry's lock: the first look asks the graphics driver.
            const auto pc = answer.found ? outside::compare(answer.found->needs, answer.found->needs.empty() ? outside::machine{} : outside::this_machine()) :
                outside::shortfall{};
            if (answered && answer.listed)
                utils::properties::store(property(entry, "withdrawn"), outside::join_versions(answer.withdrawn_versions));
            std::lock_guard lock(entry.mutex);
            entry.news.learn(answer, std::chrono::steady_clock::now());
            if (answered || !before_play)
            {
                if (pc != entry.pc)
                    for (const auto& [names, what] : {std::pair{&pc.missing, "is missing on this PC"}, std::pair{&pc.unknown, "couldn't be checked, so the download stays possible"}})
                        for (const auto& need : *names)
                            utils::logger::write("outside games: {}: {} needs {}: {}", entry.game->game, answer.found->version, need, what);
                entry.pc = pc;
                if (!answered && entry.answer) answer.same = std::move(entry.answer->same);
                entry.answer = std::move(answer);
                entry.known_version.clear();
            }
            return answered ? std::string{} : std::string("list");
        }

        // Every file of the installed `version` was just found right, and nothing foreign beside them.
        void intact(session& entry, const std::string& version)
        {
            std::lock_guard lock(entry.mutex);
            if (!entry.damaged) return;
            entry.damaged = false;
            entry.play_end.clear();
            // While it counted as damaged, the same version was offered again as its repair.
            if (entry.answer && entry.answer->found && entry.answer->found->version == version)
            {
                entry.answer->found.reset();
                entry.answer->state = outside::status::up_to_date;
            }
        }

        // The player may have removed the foreign file, or the antivirus program let go of one: then no repair
        // is needed any more.
        void look_again(session& entry)
        {
            {
                std::lock_guard lock(entry.mutex);
                if (!entry.damaged) return;
            }
            const auto root = root_of(entry);
            const auto lock_file = outside::lock_folder(root);
            if (!lock_file) return;
            const auto version = outside::read_selection(root).current;
            const auto installed = outside::read_package(root, version);
            if (!installed || !outside::verify(*installed, [] { return shutting_down.load(); }).empty() || !outside::extra_file(*installed).empty()) return;
            entry.trouble.since.reset();
            intact(entry, version);
        }

        std::string log(const session& entry, const char* code, const std::string& details)
        {
            if (details != "cancelled") utils::logger::write("outside games: {}: {}: {}", entry.game->game, code, details);
            return code;
        }

        std::string download(session& entry, const outside::release& found)
        {
            // An answer can be hours old. Ask again: the list may have expired, or the version was withdrawn.
            if (check(entry) == "list") return "list";
            {
                std::lock_guard lock(entry.mutex);
                if (!entry.answer || !outside::still_offers(*entry.answer, found)) return "changed";
                if (!entry.pc.missing.empty()) return {}; // the page says what is missing
            }
            const auto root = root_of(entry);
            std::string locked;
            const auto lock_file = outside::lock_folder(root, &locked);
            if (!lock_file) return log(entry, locked.c_str(), "the game's folder can't be locked");
            outside::clear_leftovers(root, found.sha256);
            const auto folder = show23::input_paths::ensure_directory(outside::downloads_folder(root));
            if (!folder.directory || folder.error != show23::input_paths::path_error::none)
                return log(entry, "install", "the download folder can't be used");
            const auto downloads = outside::downloads_folder(root);
            std::error_code failed;
            const auto stopped = [&entry] { return entry.cancel.load() || shutting_down.load(); };

            const auto url = outside::file_url(*entry.game, found);
            if (!outside::allowed_url(*entry.game, url)) return log(entry, "download", "address refused");
            const auto file = checked_download::staging_file(downloads, found.sha256);
            const auto space = fs::space(downloads, failed);
            // What an interrupted download already has doesn't need room again.
            if (failed || space.available < checked_download::additional_disk_bytes(file, found.size) + found.size / 10) return log(entry, "space", "download");
            const auto failure = checked_download::download_file(url, file, found.size, found.sha256,
                [&entry](const std::uint64_t done, const std::uint64_t total, const double speed)
                {
                    std::lock_guard lock(entry.mutex);
                    entry.done = done;
                    entry.total = total;
                    entry.speed = speed;
                }, stopped);
            if (!failure.empty()) return log(entry, "download", failure);
            {
                std::lock_guard lock(entry.mutex);
                entry.active = work::installing;
            }
            std::vector<fs::path> kept;
            auto error = outside::install(root, found, file, entry.game->program, stopped, {}, &kept);
            for (const auto& moved : kept)
            {
                const auto place = utils::string::path_to_utf8(moved);
                utils::logger::write("outside games: {}: other files in the program's folder, kept in {}", entry.game->game, place);
                std::lock_guard lock(entry.mutex);
                entry.kept = place;
            }
            if (!error.empty())
                return log(entry, error == "space" ? "space" : "install", error);
            fs::remove(file, failed);
            checked_download::forget_resume(file);
            utils::logger::write("outside games: {}: installed {}", entry.game->game, found.version);
            {
                std::lock_guard lock(entry.mutex);
                entry.damaged = false;
                entry.play_end.clear();
            }
            check(entry); // the new version works, whatever the list answers now
            return {};
        }

        void add(rapidjson::Value& object, const char* key, const std::string_view value, rapidjson::Document::AllocatorType& a)
        {
            object.AddMember(rapidjson::StringRef(key),
                rapidjson::Value(value.data(), static_cast<rapidjson::SizeType>(value.size()), a), a);
        }

        // Call with the entry locked.
        void know_version(session& entry, const std::string& version)
        {
            if (entry.known_version == version && !version.empty()) return;
            auto installed = outside::read_package(root_of(entry), version);
            if (installed && entry.answer && entry.answer->same) outside::correct(*installed, *entry.answer->same);
            entry.copies_data = !installed || installed->copies_data;
            entry.has_server = installed && installed->server;
            // The tag becomes a part of an address.
            entry.tag = installed && (installed->tag == version || installed->tag == "v" + version) ? installed->tag : std::string{};
            entry.known_version = installed ? version : std::string{};
        }

        // What a start of the installed version still has to copy from the player's folder. Call with the entry locked.
        outside::game_data data_of(session& entry, const std::string& version)
        {
            know_version(entry, version);
            return entry.copies_data && entry.copy && entry.copy->problem.empty() ?
                outside::look_at_game_data(entry.copy->folder, saves_of(entry), entry.game->copy.title_id) : outside::game_data{};
        }

        // The player's copy is there again, or another one was chosen: what the last Play said about it is over.
        void copy_fits_again(session& entry)
        {
            if (entry.play_end != "copy" && entry.play_end != "eboot") return;
            entry.play_end.clear();
            entry.play_found.clear();
        }

        // With `again`, a saved copy that had a problem is looked at once more.
        void write_status(session& entry, rapidjson::Document& response, const bool again = false)
        {
            const auto selected = outside::read_selection(root_of(entry));
            const auto saved = load_saved(entry);
            const auto& folder = saved.folder;
            const auto offline = game_channel_commands::offline_mode();
            response.SetObject();
            auto& a = response.GetAllocator();
            std::lock_guard lock(entry.mutex);
            const auto withdrawn = entry.news.with(outside::split_versions(saved.withdrawn));
            add(response, "game", entry.game->game, a);
            add(response, "installed", selected.current, a);
            add(response, "previous", selected.previous, a);
            response.AddMember("withdrawn", contains(withdrawn, selected.current), a);
            response.AddMember("previousWithdrawn", contains(withdrawn, selected.previous), a);
            add(response, "work", name(entry.active), a);
            add(response, "error", entry.error, a);
            // The saved copy is looked at once per start and after every Set up, and when the page is opened with a problem.
            if ((!entry.copy || (again && !entry.copy->problem.empty())) && !folder.empty() && entry.active == work::none)
            {
                entry.copy = check_saved_copy(entry);
                if (entry.copy->problem.empty()) copy_fits_again(entry);
            }
            response.AddMember("setUp", !folder.empty() && entry.copy && entry.copy->problem.empty(), a);
            const auto data = data_of(entry, selected.current);
            response.AddMember("image", !folder.empty() && entry.copy && entry.copy->image, a);
            response.AddMember("dataTotal", data.total, a);
            response.AddMember("dataDone", data.done, a);
            response.AddMember("dataCopying", data.copying, a);
            // A version that reads the player's copy where it is (copies_data: false) doesn't unpack anything there either.
            response.AddMember("addsFiles", entry.copies_data && entry.copy && entry.copy->problem.empty() && outside::will_add_files(entry.copy->folder), a);
            add(response, "folder", folder, a);
            add(response, "eboot", saved.eboot, a);
            const auto& shown = entry.refused ? entry.refused : entry.copy;
            add(response, "copyProblem", shown ? shown->problem : std::string{}, a);
            add(response, "copyFound", shown ? shown->found : std::string{}, a);
            add(response, "playEnd", entry.play_end, a);
            add(response, "playFound", entry.play_found, a);
            add(response, "kept", entry.kept, a);
            add(response, "server", entry.server, a);
            response.AddMember("damaged", entry.damaged, a);
            response.AddMember("unchecked", entry.unchecked, a);
            // As with our games, after the first Play. A test instance shows nothing on Discord.
            response.AddMember("discordNotice", entry.played && saved.discord_notice &&
                !presence::pipe_base_for(utils::test_instance::active()).empty(), a);
            response.AddMember("exitCode", entry.exit_code, a);
            rapidjson::Value settings(rapidjson::kObjectType);
            for (const auto& [name, value] : outside::choices(saved.settings))
                if (name != "frameLimit" || entry.game->frame_limit_option)
                    settings.AddMember(rapidjson::Value(name.c_str(), a), rapidjson::Value(value.c_str(), a), a);
            response.AddMember("settings", settings, a);
            response.AddMember("offline", offline, a);
            response.AddMember("done", entry.done, a);
            response.AddMember("total", entry.total, a);
            response.AddMember("speed", entry.speed, a);
            add(response, "list", entry.answer ? name(entry.answer->state) : "notAsked", a);
            const bool offered = entry.answer && entry.answer->found;
            add(response, "latest", offered ? entry.answer->found->version : std::string{}, a);
            response.AddMember("size", offered ? entry.answer->found->size : 0, a);
            // The version the page speaks of: the one on offer, else the installed one.
            // Then whoever deletes the launcher's folder deletes the saves with it.
            response.AddMember("savesWithLauncher", utils::properties::is_portable(), a);
            response.AddMember("hasServer", offered ? entry.answer->found->server.has_value() : entry.has_server, a);
            add(response, "notes", offered ? entry.answer->found->version : entry.tag.empty() ? std::string{} : selected.current, a);
            rapidjson::Value lacks(rapidjson::kArrayType);
            if (offered)
                for (const auto& need : entry.pc.missing) lacks.PushBack(rapidjson::Value(need.c_str(), a), a);
            response.AddMember("lacks", lacks, a);
            add(response, "needsLauncher", entry.answer ? entry.answer->needs_launcher : std::string{}, a);
            add(response, "needsVersion", entry.answer ? entry.answer->needs_version : std::string{}, a);
        }

        // What the first starts of the other games that run right now still have to copy.
        std::uint64_t still_copying(const session& entry)
        {
            std::uint64_t bytes{};
            for (auto& item : sessions())
            {
                auto& other = item.second;
                if (&other == &entry) continue;
                std::lock_guard lock(other.mutex);
                if (other.active == work::starting || other.active == work::playing)
                    bytes += data_of(other, outside::read_selection(root_of(other)).current).missing();
            }
            return bytes;
        }

        // `accepted` is the withdrawn version the player chose to start anyway, else empty.
        std::string play(session& entry, const std::string& accepted, const std::int64_t play_start)
        {
            const auto finish = [&entry](const char* end, const std::uint32_t code = 0)
            {
                std::lock_guard lock(entry.mutex);
                entry.play_end = end;
                entry.exit_code = code;
                return std::string{};
            };
            const auto damaged = [&](const char* end, const std::string& found)
            {
                log(entry, "verify", found);
                {
                    std::lock_guard lock(entry.mutex);
                    entry.damaged = true;
                    entry.play_found = found;
                }
                if (!game_channel_commands::offline_mode()) check(entry);
                return finish(end);
            };
            // The file is there, but something else has it open. That is no reason for a new download.
            const auto unreadable = [&](const std::string& found)
            {
                if (entry.trouble.lasts(std::chrono::steady_clock::now()))
                    return damaged("program", std::string(outside::unreadable) + found);
                log(entry, "verify", std::string(outside::unreadable) + found);
                {
                    std::lock_guard lock(entry.mutex);
                    entry.play_found = found;
                }
                return finish("unreadable");
            };
            const auto stopped = [&entry] { return entry.cancel.load() || shutting_down.load(); };
            const auto root = root_of(entry);
            {
                std::lock_guard lock(entry.mutex);
                entry.server.clear();
            }
            std::string locked;
            auto lock_file = outside::lock_folder(root, &locked);
            if (!lock_file)
            {
                log(entry, locked.c_str(), "the game's folder can't be locked");
                return finish(locked.c_str());
            }
            // A version can be withdrawn while the launcher stays open. An old answer isn't enough for a start,
            // but a list that can't be reached doesn't keep anybody from playing: the page says so instead.
            bool ask;
            {
                std::lock_guard lock(entry.mutex);
                ask = entry.news.is_old(std::chrono::steady_clock::now(), answer_limit());
            }
            const bool unchecked = ask && !game_channel_commands::offline_mode() && check(entry, true) == "list";
            {
                std::lock_guard lock(entry.mutex);
                entry.unchecked = unchecked;
            }
            if (stopped()) return finish("stopped");
            auto version = outside::read_selection(root).current;
            auto installed = outside::read_package(root, version);
            if (!installed)
            {
                if (const auto found = outside::unreadable_record(root, version); !found.empty()) return unreadable(found);
                // Whatever had a record open may just have closed it.
                version = outside::read_selection(root).current;
                installed = outside::read_package(root, version);
            }
            if (!installed) return damaged("program", "no usable record");
            if (contains(withdrawn_versions(entry), version) && accepted != version) return finish("withdrawn");
            // Every file of the program stays locked from its check until the game has ended.
            std::vector<show23::input_paths::location> held;
            if (const auto failure = outside::verify(*installed, stopped, &held); !failure.empty())
            {
                if (failure == "cancelled") return finish("stopped");
                return failure.starts_with(outside::unreadable) ? unreadable(failure.substr(outside::unreadable.size())) : damaged("program", failure);
            }
            entry.trouble.since.reset();
            {
                std::lock_guard lock(entry.mutex);
                if (entry.answer && entry.answer->same) outside::correct(*installed, *entry.answer->same);
            }
            auto copy = check_saved_copy(entry);
            const bool fits = copy.problem.empty();
            const auto game = copy.folder, eboot = copy.eboot;
            const bool image = copy.image;
            {
                std::lock_guard lock(entry.mutex);
                entry.copy = std::move(copy);
            }
            if (!fits) return finish("copy");
            const auto saves = saves_of(entry);
            if (!outside::passable_path(saves)) return finish("savesPath");
            // The first start copies about 10 GB beside the saves; without room it would fail in the middle. What
            // another of these games is still copying isn't free any more either.
            const auto data = installed->copies_data ? outside::look_at_game_data(game, saves, entry.game->copy.title_id) : outside::game_data{};
            const auto needed = data.needed() + still_copying(entry);
            if (const auto room = show23::input_paths::free_space(utils::properties::get_appdata_path()); room && *room < needed)
            {
                std::lock_guard lock(entry.mutex);
                entry.play_found = std::to_string((needed + 999'999'999) / 1'000'000'000);
                entry.play_end = data.missing() ? "room" : "roomForSaves";
                entry.exit_code = 0;
                return {};
            }
            // Last of all, so that a file added during the other checks is noticed too.
            if (const auto extra = outside::extra_file(*installed); !extra.empty()) return damaged("extra", extra);
            intact(entry, version);
            // While the program runs, Discord shows the game as it shows ours, from the click on Play. Only this
            // launcher tells it so: nothing is read from the program or told to it.
            const auto shown = presence::game_of(entry.game->game);
            const auto clear_status = utils::finally([&] { if (shown) presence::shared().ended(*shown); });
            const auto result = outside::play({installed->folder / std::string(entry.game->program), game, eboot, saves, root / "cache",
                root / "logs", load_settings(entry), entry.game->frame_limit_option, image, installed->server, installed->version,
                entry.game->read_image}, {.stop = stopped, .started = [&]
            {
                if (shown) presence::shared().started({.which = *shown, .start_unix = play_start, .author = entry.game->author});
                std::lock_guard lock(entry.mutex);
                entry.active = work::playing;
                entry.played = true;
            }, .served = [&](const std::string& problem, const bool kept)
            {
                if (!kept) log(entry, "server", "the progress has no new copy");
                if (!problem.empty()) log(entry, "server", problem);
                std::lock_guard lock(entry.mutex);
                entry.server = problem.empty() ? "ready" : problem == outside::needs_folder ? "needsFolder" : "failed";
            }, .untouched = [&] { return outside::extra_file(*installed).empty(); }});
            utils::logger::write("outside games: {}: {} ended: {}, code {}", entry.game->game, installed->version, outside::name(result.end), result.code);
            if (result.end == outside::play_end::extra) return damaged("extra", outside::extra_file(*installed));
            if (result.end == outside::play_end::library || result.end == outside::play_end::savesBusy)
            {
                std::lock_guard lock(entry.mutex);
                entry.play_found = result.found;
            }
            return finish(outside::name(result.end), result.code);
        }

        // Checks the chosen copy and remembers where it is. Nothing is copied or changed.
        std::string set_up(session& entry, const fs::path& folder, const fs::path& eboot)
        {
            auto found = outside::check_copy(folder, eboot, entry.game->copy);
            const bool fits = found.problem.empty();
            if (fits)
            {
                const auto folder_name = property(entry, "folder"), eboot_name = property(entry, "eboot");
                const auto folder_text = utils::string::path_to_utf8(found.folder), eboot_text = utils::string::path_to_utf8(found.eboot);
                if (!utils::properties::store_many({{folder_name, folder_text}, {eboot_name, eboot_text}})) return "failed";
            }
            std::lock_guard lock(entry.mutex);
            entry.refused.reset();
            (fits ? entry.copy : entry.refused) = std::move(found);
            if (fits) copy_fits_again(entry);
            return {};
        }

        bool open(const std::wstring& address)
        {
            if (utils::test_instance::active()) return false;
            return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", address.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
        }
    }

    void register_commands(cef::cef_ui& ui)
    {
        if (!outside::enabled()) return;
        for (const auto& game : outside::known_games)
            if (outside::shown(game, outside::all_games())) sessions()[std::string(game.game)].game = &game;

        ui.add_command("get-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const bool again = value.IsObject() && value.HasMember("again") && value["again"].IsTrue();
            if (auto* entry = find(value)) write_status(*entry, response, again);
        });
        ui.add_command("check-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry || game_channel_commands::offline_mode()) return;
            std::lock_guard lock(entry->mutex);
            response.SetBool(start(*entry, work::checking, [entry]
            {
                look_again(*entry);
                return check(*entry);
            }));
        });
        // Only the version the page showed is downloaded, and only when the list, asked again, still offers it.
        ui.add_command("download-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry || game_channel_commands::offline_mode()) return;
            std::lock_guard lock(entry->mutex);
            if (!entry->answer || !entry->answer->found || entry->answer->found->version != string(value, "version") ||
                !entry->pc.missing.empty()) return;
            response.SetBool(start(*entry, work::downloading, [entry, found = *entry->answer->found] { return download(*entry, found); }));
        });
        ui.add_command("cancel-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            std::lock_guard lock(entry->mutex);
            if (entry->active != work::downloading && entry->active != work::installing) return;
            entry->cancel = true;
            response.SetBool(true);
        });
        ui.add_command("restore-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            std::lock_guard lock(entry->mutex);
            response.SetBool(start(*entry, work::restoring, [entry]
            {
                std::string locked;
                const auto lock_file = outside::lock_folder(root_of(*entry), &locked);
                if (!lock_file) return log(*entry, locked.c_str(), "the game's folder can't be locked");
                const auto failure = outside::restore(root_of(*entry), withdrawn_versions(*entry), [] { return shutting_down.load(); });
                if (failure == "withdrawn") return log(*entry, "restoreWithdrawn", failure);
                if (!failure.empty()) return log(*entry, "restore", failure);
                {
                    std::lock_guard other(entry->mutex);
                    entry->damaged = false;
                    entry->play_end.clear();
                }
                // The last answer was about the other version.
                if (!game_channel_commands::offline_mode()) check(*entry);
                else
                {
                    std::lock_guard changed(entry->mutex);
                    entry->answer.reset();
                }
                return std::string{};
            }));
        });
        ui.add_command("setup-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            const auto folder = utils::string::utf8_to_path(string(value, "folder"));
            const auto eboot = utils::string::utf8_to_path(string(value, "eboot"));
            std::lock_guard lock(entry->mutex);
            response.SetBool(start(*entry, work::settingUp, [entry, folder, eboot] { return set_up(*entry, folder, eboot); }));
        });
        ui.add_command("play-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            std::lock_guard lock(entry->mutex);
            if (entry->active != work::none) return;
            entry->play_end.clear();
            entry->play_found.clear();
            response.SetBool(start(*entry, work::starting, [entry, accepted = string(value, "accepted"), now = presence::now_unix()] { return play(*entry, accepted, now); }));
        });
        ui.add_command("stop-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            std::lock_guard lock(entry->mutex);
            if (entry->active != work::starting && entry->active != work::playing) return;
            entry->cancel = true;
            response.SetBool(true);
        });
        ui.add_command("set-outside", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            outside::play_settings settings;
            const auto name = string(value, "name"), choice = string(value, "value");
            if (!entry || !outside::set_choice(settings, name, choice)) return;
            response.SetBool(utils::properties::store(property(*entry, name.c_str()), choice));
        });
        ui.add_command("open-outside-saves", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry) return;
            const auto saves = saves_of(*entry);
            std::error_code failed;
            fs::create_directories(saves, failed);
            response.SetBool(!failed && open(saves.native()));
        });
        // The author's own pages. The addresses come from the compiled-in repository, never from the page.
        ui.add_command("open-outside-page", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetBool(false);
            auto* entry = find(value);
            if (!entry || game_channel_commands::offline_mode()) return;
            const auto page = string(value, "page");
            auto address = L"https://github.com/" + utils::string::convert(std::string(entry->game->repo));
            if (page == "help") address += L"/issues";
            else if (page == "release")
            {
                std::lock_guard lock(entry->mutex);
                const auto& tag = entry->answer && entry->answer->found ? entry->answer->found->tag : entry->tag;
                if (tag.empty()) return;
                address += L"/releases/tag/" + utils::string::convert(tag);
            }
            else if (page != "project") return;
            response.SetBool(open(address));
        });
    }

    void append_tiles(rapidjson::Document& games)
    {
        auto& a = games.GetAllocator();
        for (const auto& [key, entry] : sessions())
        {
            rapidjson::Value tile(rapidjson::kObjectType);
            add(tile, "key", key, a);
            add(tile, "displayName", entry.game->name, a);
            add(tile, "titleId", entry.game->copy.title_id, a);
            add(tile, "playableVersion", entry.game->copy.version, a);
            add(tile, "updateVersion", "", a);
            rapidjson::Value art(rapidjson::kObjectType);
            // Drawn by us (art/tiles/build.py), until the author has art of their own.
            add(art, "card", key + "-card.png", a);
            add(art, "banner", "", a);
            add(art, "thumb", key + "-thumb.png", a);
            tile.AddMember("art", art, a);
            rapidjson::Value features(rapidjson::kObjectType);
            for (const auto* feature : {"cardImport", "mods", "unlockAllCards", "removeCopy", "setupPackages", "versions", "matchData",
                                        "runtimeChannel", "versus"})
                features.AddMember(rapidjson::StringRef(feature), false, a);
            tile.AddMember("features", features, a);
            add(tile, "state", load(entry, "folder").empty() ? "notSetUp" : "setUp", a);
            rapidjson::Value outside(rapidjson::kObjectType);
            add(outside, "author", entry.game->author, a);
            add(outside, "original", entry.game->original, a);
            add(outside, "repo", entry.game->repo, a);
            tile.AddMember("outside", outside, a);
            tile.AddMember("console", "PS3", a); // every known outside game is a PS3 game
            tile.AddMember("ownAboutPanel", true, a); // the page has one with the author's own words and buttons
            games.PushBack(tile, a);
        }
    }

    bool busy()
    {
        for (auto& [key, entry] : sessions())
        {
            std::lock_guard lock(entry.mutex);
            if (entry.active != work::none && entry.active != work::checking) return true;
        }
        return false;
    }

    bool playing()
    {
        for (auto& [key, entry] : sessions())
        {
            std::lock_guard lock(entry.mutex);
            if (entry.active == work::starting || entry.active == work::playing) return true;
        }
        return false;
    }

    void begin_shutdown() { shutting_down = true; }

    void stop_workers()
    {
        begin_shutdown();
        for (auto& [key, entry] : sessions())
        {
            entry.cancel = true;
            if (entry.worker.joinable()) entry.worker.join();
        }
    }
}
