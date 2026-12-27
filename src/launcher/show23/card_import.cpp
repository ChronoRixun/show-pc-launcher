#include "std_include.hpp"
#include "games/game.hpp"
#include "card_import.hpp"
#include "child_process.hpp"
#include "play_session.hpp"
#include "updater/part_store.hpp"

#include <utils/named_mutex.hpp>
#include <utils/string.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>

namespace show23
{
    namespace
    {
        using namespace input_paths;

        bool number(std::string_view text, unsigned& out)
        {
            if (text.empty()) return false;
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
            return error == std::errc{} && end == text.data() + text.size();
        }

        bool date_valid(std::string_view date)
        {
            unsigned year{}, month{}, day{};
            if (date.size() != 10 || date[4] != '-' || date[7] != '-' ||
                !number(date.substr(0, 4), year) || !number(date.substr(5, 2), month) ||
                !number(date.substr(8), day)) return false;
            return std::chrono::year_month_day{std::chrono::year(int(year)), std::chrono::month(month),
                                                std::chrono::day(day)}.ok() && year > 0;
        }

        // Windows mutexes are recursive on one thread. Prevent accidental reentry as well: one activity of
        // this launcher at a time, named so a refusal can say which one runs.
        std::atomic<activity> activity_started{activity::none};
        constexpr std::size_t progress_line_limit = 512;

        bool parse_page_json(std::string_view body, card_progress& progress, card_step step)
        {
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(body.data(), body.size());
            if (doc.HasParseError() || !doc.IsObject()) return false;
            const auto name = doc.FindMember("step"), done = doc.FindMember("done"), total = doc.FindMember("total");
            const auto failed = doc.FindMember("failed"), elapsed = doc.FindMember("elapsed_s"), eta = doc.FindMember("eta_s");
            if (name == doc.MemberEnd() || !name->value.IsString() ||
                std::string_view(name->value.GetString(), name->value.GetStringLength()) !=
                    (step == card_step::cards ? "cards" : "ratings") ||
                done == doc.MemberEnd() || !done->value.IsUint() || total == doc.MemberEnd() ||
                !total->value.IsUint() || !total->value.GetUint() || done->value.GetUint() > total->value.GetUint() ||
                failed == doc.MemberEnd() || !failed->value.IsUint() ||
                failed->value.GetUint() > total->value.GetUint() - done->value.GetUint() ||
                elapsed == doc.MemberEnd() || !elapsed->value.IsUint64() ||
                eta == doc.MemberEnd() || (!eta->value.IsNull() && !eta->value.IsUint()))
                return false;
            // The legacy page line counts processed pages, including those with no valid record.
            progress.page = done->value.GetUint() + failed->value.GetUint();
            progress.total = total->value.GetUint();
            progress.done = false;
            progress.eta_seconds.reset();
            if (eta->value.IsUint()) progress.eta_seconds = eta->value.GetUint();
            return true;
        }
    }

    card_download_request::card_download_request(std::string_view saved)
    {
        if (saved.find('\0') != saved.npos) return;
        if (saved.starts_with("ratings\n"))
        {
            step_ = card_step::ratings;
            saved.remove_prefix(8);
        }
        else if (saved.starts_with("cards\n")) saved.remove_prefix(6);
        else return;
        install_ = utils::string::utf8_to_path(std::string(saved));
        resume_ = wanted();
    }

    std::string card_download_request::record() const
    {
        if (!wanted()) return {};
        return (step_ == card_step::cards ? "cards\n" : "ratings\n") + utils::string::path_to_utf8(install_);
    }

    void card_download_request::begin(const fs::path& install)
    {
        clear();
        install_ = install;
    }

    void card_download_request::clear()
    {
        install_.clear();
        step_ = card_step::cards;
        paused_ = resume_ = false;
    }

    bool card_download_request::forget_other_install(const std::optional<fs::path>& install)
    {
        if (!wanted() || install == install_) return false;
        clear();
        return true;
    }

    bool card_download_request::take_resume(bool blocked)
    {
        if (!resume_ || paused_ || blocked) return false;
        resume_ = false;
        return true;
    }

    void card_download_request::pause_for_play()
    {
        if (wanted()) paused_ = resume_ = true;
    }

    void card_progress_lines::append(std::string_view bytes, const reporter& report)
    {
        for (const char ch : bytes)
        {
            if (ch == '\n') { finish(report); continue; }
            if (line_.size() < progress_line_limit && !discard_) line_ += ch;
            else discard_ = true;
        }
    }

    void card_progress_lines::finish(const reporter& report)
    {
        if (!discard_ && parse_card_progress(line_, progress_, step_) && report) report(progress_);
        line_.clear();
        discard_ = false;
    }

    activity_lock::activity_lock(const activity what, const std::chrono::milliseconds wait,
                                 const games::game_descriptor& game)
        : mutex_(game.activity_mutex), track_show23_(&game == &games::show23)
    {
        if (!track_show23_)
        {
            held_ = mutex_.try_lock(wait);
            return;
        }
        using clock = std::chrono::steady_clock;
        const auto deadline = clock::now() + wait;
        const auto claimed = what == activity::none ? activity::manual : what;
        for (auto expected = activity::none; !activity_started.compare_exchange_strong(expected, claimed);
             expected = activity::none)
        {
            if (clock::now() >= deadline) return;
            Sleep(25);
        }
        try
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now());
            held_ = mutex_.try_lock((std::max)(left, std::chrono::milliseconds{}));
        }
        catch (...) {}
        if (!held_) activity_started = activity::none;
    }

    activity_lock::~activity_lock()
    {
        if (!held_) return;
        mutex_.unlock();
        if (track_show23_) activity_started = activity::none;
    }

    activity activity_lock::holder() { return activity_started.load(); }

    bool parse_card_progress(std::string_view line, card_progress& progress, card_step step)
    {
        if (line.size() > progress_line_limit || line.find('\0') != line.npos) return false;
        if (line.ends_with('\r')) line.remove_suffix(1);
        constexpr std::string_view json_prefix = "progress: ";
        if (line.starts_with(json_prefix)) return parse_page_json(line.substr(json_prefix.size()), progress, step);
        constexpr std::string_view page_prefix = "import: page ";
        constexpr std::string_view reused_prefix = "import: reused ";
        constexpr std::string_view reused_suffix = " pages from an earlier import";
        constexpr std::string_view done_prefix = "import: done ";
        const std::string_view done_suffix = step == card_step::cards ? " cards" : " ratings";
        constexpr std::string_view pictures_prefix = "import: pictures ";
        constexpr std::string_view incomplete_prefix = "import: pictures incomplete ";
        if (!progress.total && line.size() > reused_prefix.size() + reused_suffix.size() &&
            line.starts_with(reused_prefix) && line.ends_with(reused_suffix))
        {
            line.remove_prefix(reused_prefix.size());
            line.remove_suffix(reused_suffix.size());
            unsigned reused{};
            if (!number(line, reused)) return false;
            progress.reused_pages = reused;
            return true;
        }
        if (line.starts_with(page_prefix))
        {
            line.remove_prefix(page_prefix.size());
            const auto slash = line.find('/');
            unsigned page{}, total{};
            if (slash == line.npos || !number(line.substr(0, slash), page) ||
                !number(line.substr(slash + 1), total) || !page || page > total) return false;
            if (progress.page != page || progress.total != total) progress.eta_seconds.reset();
            progress.page = page;
            progress.total = total;
            progress.done = false;
            return true;
        }
        if (step == card_step::cards && line.starts_with(incomplete_prefix))
        {
            unsigned missing{};
            if (!number(line.substr(incomplete_prefix.size()), missing) || !missing) return false;
            progress.pictures_missing = missing;
            return true;
        }
        if (step == card_step::cards && line.starts_with(pictures_prefix))
        {
            // "import: pictures N/M", optionally followed by " <bytes> bytes".
            line.remove_prefix(pictures_prefix.size());
            if (const auto space = line.find(' '); space != line.npos)
            {
                constexpr std::string_view bytes_suffix = " bytes";
                std::uint64_t bytes{};
                const auto count = line.substr(space + 1);
                if (!count.ends_with(bytes_suffix) || count.size() == bytes_suffix.size()) return false;
                const auto digits = count.substr(0, count.size() - bytes_suffix.size());
                const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), bytes);
                if (error != std::errc{} || end != digits.data() + digits.size()) return false;
                line = line.substr(0, space);
            }
            const auto slash = line.find('/');
            unsigned done{}, total{};
            if (slash == line.npos || !number(line.substr(0, slash), done) ||
                !number(line.substr(slash + 1), total) || done > total) return false;
            progress.pictures = done;
            progress.picture_total = total;
            progress.counted = true;
            progress.done = false;
            return true;
        }
        if (line.starts_with(done_prefix) && line.ends_with(done_suffix) &&
            line.size() > done_prefix.size() + done_suffix.size())
        {
            unsigned cards{};
            if (!number(line.substr(done_prefix.size(), line.size() - done_prefix.size() - done_suffix.size()), cards))
                return false;
            progress.cards = cards;
            progress.done = true;
            return true;
        }
        return false;
    }

    // Python's UTC isoformat uses +00:00 and can include fractional seconds.
    bool valid_card_timestamp(std::string_view text)
    {
        if (text.size() < 20 || text.size() > 40 || !date_valid(text.substr(0, 10)) ||
            text[10] != 'T' || text[13] != ':' || text[16] != ':') return false;
        unsigned hour{}, minute{}, second{};
        if (!number(text.substr(11, 2), hour) || !number(text.substr(14, 2), minute) ||
            !number(text.substr(17, 2), second) || hour > 23 || minute > 59 || second > 59) return false;
        auto rest = text.substr(19);
        if (rest.starts_with('.'))
        {
            rest.remove_prefix(1);
            const auto digits = rest.find_first_not_of("0123456789");
            if (digits == 0 || digits == rest.npos) return false;
            rest.remove_prefix(digits);
        }
        return rest == "+00:00" || rest == "Z";
    }

    namespace
    {
    std::optional<card_status> read_completed_import(const fs::path& root, const char* count_field, bool require_finished)
    {
        const auto cache = inspect(root);
        if (cache.error != path_error::none || !cache.directory) return std::nullopt;
        std::optional<card_status> newest;
        std::error_code error;
        for (fs::directory_iterator entry(extended(cache.path), error), end; !error && entry != end; entry.increment(error))
        {
            const auto folder = entry->path().filename().wstring();
            if (folder.size() != 10 || folder.find_first_not_of(L"0123456789-") != folder.npos) continue;
            std::string date;
            for (const auto ch : folder) date += static_cast<char>(ch);
            if (!date_valid(date) || (newest && newest->date >= date)) continue;
            // The importer may be writing this manifest right now: never keep it from doing so. A read that
            // overlaps a write fails to parse and is skipped; the next status check reads the finished file.
            const auto file = inspect(cache.path / folder / "manifest.json", false, true, true);
            if (file.error != path_error::none || file.directory || !file.length || file.length > 64 * 1024) continue;
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!read_at(file.pins.back().get(), 0, bytes) || bytes.find('\0') != bytes.npos) continue;

            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            if (doc.HasParseError() || !doc.IsObject()) continue;
            const auto complete = doc.FindMember("complete"), count = doc.FindMember(count_field), stamp = doc.FindMember("date");
            if (complete == doc.MemberEnd() || !complete->value.IsTrue() || count == doc.MemberEnd() ||
                !count->value.IsUint() || stamp == doc.MemberEnd() || !stamp->value.IsString() ||
                std::string_view(stamp->value.GetString(), stamp->value.GetStringLength()) != date) continue;
            // A resumed import can finish on a later day than its cache folder.
            std::string finished;
            const auto finish = doc.FindMember("finished_utc");
            if (finish != doc.MemberEnd() && finish->value.IsString())
            {
                const std::string_view text(finish->value.GetString(), finish->value.GetStringLength());
                if (valid_card_timestamp(text) && text.substr(0, 10) >= date) finished = text;
            }
            if (require_finished && finished.empty()) continue;
            newest = card_status{count->value.GetUint(), date, std::move(finished), cache.path / folder};
            const auto pictures = doc.FindMember("pictures");
            if (pictures == doc.MemberEnd() || !pictures->value.IsObject()) continue;
            const auto state = pictures->value.FindMember("state"), missing = pictures->value.FindMember("missing");
            if (state != pictures->value.MemberEnd() && state->value == "partial" &&
                missing != pictures->value.MemberEnd() && missing->value.IsUint())
                newest->missing_pictures = missing->value.GetUint();
        }
        return newest;
    }
    }

    bool cards_available(const parts::installed_runtime& runtime, const games::game_descriptor& game)
    {
        return parts::card_server_supported(runtime, game);
    }

    std::optional<card_status> read_card_status(const fs::path& install, const games::game_descriptor& game)
    {
        return read_completed_import(install / game.import_cache, "cards", false);
    }

    bool ratings_import_complete(const fs::path& install)
    {
        return read_completed_import(install / "data/import-cache/ratings", "ratings", true).has_value();
    }

    std::optional<card_status> card_status_cache::cards(const fs::path& install, const games::game_descriptor& game,
        const std::optional<card_step> running)
    {
        if (running != card_step::cards || cards_install_ != install)
        {
            cards_ = read_card_status(install, game);
            cards_install_ = install;
        }
        return cards_;
    }

    bool card_status_cache::ratings(const fs::path& install, const std::optional<card_step> running)
    {
        if (running != card_step::ratings || ratings_install_ != install)
        {
            ratings_ = ratings_import_complete(install);
            ratings_install_ = install;
        }
        return ratings_;
    }

    const char* card_exit_status(const std::optional<unsigned long> code, const card_progress& progress,
                                 const std::optional<card_status>& status)
    {
        if (code != 2ul) return "failed";
        return progress.pictures_missing && status && status->missing_pictures ? "picturesMissing" : "network";
    }

    std::vector<std::wstring> card_import_arguments(const fs::path& script, const fs::path& install,
        const games::game_descriptor& game, const card_step step)
    {
        const bool ratings = step == card_step::ratings;
        std::vector<std::wstring> args{L"-u", script.native(), ratings ? L"import-ratings" : L"import-cards",
            L"--install", install.native()};
        // Show 21's and 22's servers document their command with -B; the other games' commands stay as they were.
        if (std::string_view(game.key) == "show21" || std::string_view(game.key) == "show22") args.insert(args.begin(), L"-B");
        if (!ratings && game.card_pictures) args.emplace_back(L"--pictures");
        return args;
    }

    card_import_result import_cards(const fs::path& install, const fs::path& server_folder,
        const std::function<bool()>& cancel, const std::function<void(const card_progress&)>& report,
        const games::game_descriptor& game, card_step step)
    {
        const bool ratings = step == card_step::ratings;
        activity_lock lock(activity::cards, {}, game);
        if (!lock) return {"occupied"};
        if (!local_server_ports_available(game)) return {"serverRunning"};
        const auto requested_cancel = [&] { return cancel && cancel(); };
        if (requested_cancel()) return {"canceled"};
        const auto python = inspect(server_folder / game.server_python, false, true);
        const auto script = inspect(server_folder / (game.card_script ? game.card_script : game.server_script), false, true);
        const auto target = inspect(install);
        if (python.error != path_error::none || python.directory || script.error != path_error::none ||
            script.directory || target.error != path_error::none || !target.directory) return {"runtime"};
        const auto logs = ensure_directory(target.path / "data/logs");
        if (logs.error != path_error::none || !logs.directory) return {"logUnavailable"};

        static std::atomic_uint sequence{};
        const auto log = logs.path / (std::string(ratings ? "ratings-import-" : "card-import-") + std::to_string(GetCurrentProcessId()) + "-" +
            std::to_string(GetTickCount64()) + "-" + std::to_string(++sequence) + ".log");
        const handle logfile(CreateFileW(extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!logfile) return {"logUnavailable"};
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE read{}, write{};
        if (!CreatePipe(&read, &write, &inherit, 0)) return {"failed", log};
        handle reader(read), writer(write);
        const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        const auto args = card_import_arguments(script.path, target.path, game, step);
        child_process child;
        std::vector<environment_entry> environment;
        for (const auto& [name, value] : game.server_environment) environment.emplace_back(name, value);
        if (!input || !child.start(python.path, script.path.parent_path(), args, input.get(), writer.get(), true,
            environment, game.server_ignored_prefix ? game.server_ignored_prefix : L""))
            return {"failed", log};
        writer = {};

        card_progress_lines lines(step);
        DWORD logged{};
        constexpr DWORD limit = 2 * 1024 * 1024;
        const auto drain = [&]
        {
            std::array<char, 4096> bytes{};
            for (unsigned block = 0; block < 32; ++block)
            {
                DWORD pending{}, count{};
                if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &pending, nullptr) || !pending ||
                    !ReadFile(reader.get(), bytes.data(), (std::min)(pending, DWORD(bytes.size())), &count, nullptr) || !count)
                    break;
                if (logged < limit)
                {
                    DWORD written{};
                    if (WriteFile(logfile.get(), bytes.data(), (std::min)(count, limit - logged), &written, nullptr))
                        logged += written;
                }
                lines.append({bytes.data(), count}, report);
            }
        };

        while (!requested_cancel() && child.running())
        {
            drain();
            Sleep(35);
        }
        const bool canceled = requested_cancel();
        const auto code = child.exit_code();
        if (!child.stop()) return {"stopFailed", log};
        drain();
        lines.finish(report);
        if (code == 0 && lines.completed() &&
            (ratings ? ratings_import_complete(target.path) : read_card_status(target.path, game).has_value()))
            return {"complete", log};
        if (canceled) return {"canceled", log};
        return {card_exit_status(code, lines.progress(), ratings ? std::nullopt : read_card_status(target.path, game)), log};
    }
}
