#include "std_include.hpp"
#include "games/game.hpp"
#include "card_import.hpp"
#include "child_process.hpp"
#include "play_session.hpp"
#include "server_paths.hpp"

#include <utils/named_mutex.hpp>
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

        // "2026-11-29T00:12:38.417116+00:00" (Python's isoformat of a UTC time) on the folder's day.
        bool utc_timestamp(std::string_view text, std::string_view day)
        {
            if (text.size() < 20 || text.size() > 40 || !text.starts_with(day) || text[10] != 'T' ||
                text[13] != ':' || text[16] != ':') return false;
            unsigned hour{}, minute{}, second{};
            if (!number(text.substr(11, 2), hour) || !number(text.substr(14, 2), minute) ||
                !number(text.substr(17, 2), second) || hour > 23 || minute > 59 || second > 60) return false;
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

        // Windows mutexes are recursive on one thread. Prevent accidental reentry as well: one activity of
        // this launcher at a time, named so a refusal can say which one runs.
        std::atomic<activity> activity_started{activity::none};

        class output_lines
        {
        public:
            void append(std::string_view bytes, const std::function<void(const card_progress&)>& report)
            {
                for (const char ch : bytes)
                {
                    if (ch == '\n') { finish(report); continue; }
                    if (line_.size() < 512 && !discard_) line_ += ch;
                    else discard_ = true;
                }
            }

            void finish(const std::function<void(const card_progress&)>& report)
            {
                if (!discard_ && parse_card_progress(line_, progress_) && report) report(progress_);
                line_.clear();
                discard_ = false;
            }

            bool completed() const { return progress_.done; }

        private:
            std::string line_;
            bool discard_{};
            card_progress progress_;
        };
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

    bool parse_card_progress(std::string_view line, card_progress& progress)
    {
        if (line.ends_with('\r')) line.remove_suffix(1);
        constexpr std::string_view page_prefix = "import: page ";
        constexpr std::string_view done_prefix = "import: done ";
        constexpr std::string_view done_suffix = " cards";
        constexpr std::string_view pictures_prefix = "import: pictures ";
        if (line.starts_with(page_prefix))
        {
            line.remove_prefix(page_prefix.size());
            const auto slash = line.find('/');
            unsigned page{}, total{};
            if (slash == line.npos || !number(line.substr(0, slash), page) ||
                !number(line.substr(slash + 1), total) || !page || page > total) return false;
            progress.page = page;
            progress.total = total;
            progress.done = false;
            return true;
        }
        if (line.starts_with(pictures_prefix))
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

    std::optional<card_status> read_card_status(const fs::path& install, const games::game_descriptor& game)
    {
        const auto cache = inspect(install / game.import_cache);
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
            const auto file = inspect(cache.path / folder / "manifest.json", false, true);
            if (file.error != path_error::none || file.directory || !file.length || file.length > 64 * 1024) continue;
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!read_at(file.pins.back().get(), 0, bytes) || bytes.find('\0') != bytes.npos) continue;

            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            if (doc.HasParseError() || !doc.IsObject()) continue;
            const auto complete = doc.FindMember("complete"), count = doc.FindMember("cards"), stamp = doc.FindMember("date");
            if (complete == doc.MemberEnd() || !complete->value.IsTrue() || count == doc.MemberEnd() ||
                !count->value.IsUint() || stamp == doc.MemberEnd() || !stamp->value.IsString() ||
                std::string_view(stamp->value.GetString(), stamp->value.GetStringLength()) != date) continue;
            // The folder is named by the UTC day; the finish time lets the page show the player's own day.
            std::string finished;
            const auto finish = doc.FindMember("finished_utc");
            if (finish != doc.MemberEnd() && finish->value.IsString())
            {
                const std::string_view text(finish->value.GetString(), finish->value.GetStringLength());
                if (utc_timestamp(text, date)) finished = text;
            }
            newest = card_status{count->value.GetUint(), date, std::move(finished), cache.path / folder};
        }
        return newest;
    }

    card_import_result import_cards(const fs::path& install, const fs::path& server_folder,
        const std::function<bool()>& cancel, const std::function<void(const card_progress&)>& report,
        const games::game_descriptor& game)
    {
        activity_lock lock(activity::cards, {}, game);
        if (!lock) return {"occupied"};
        if (!local_server_ports_available(game)) return {"serverRunning"};
        const auto requested_cancel = [&] { return cancel && cancel(); };
        if (requested_cancel()) return {"canceled"};
        const auto paths = server_paths(server_folder, game);
        const auto python = inspect(paths.python, false, true);
        const auto script = inspect(paths.script, false, true);
        const auto target = inspect(install);
        if (python.error != path_error::none || python.directory || script.error != path_error::none ||
            script.directory || target.error != path_error::none || !target.directory) return {"runtime"};
        const auto logs = ensure_directory(target.path / "data/logs");
        if (logs.error != path_error::none || !logs.directory) return {"logUnavailable"};

        static std::atomic_uint sequence{};
        const auto log = logs.path / ("card-import-" + std::to_string(GetCurrentProcessId()) + "-" +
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
        const std::array args{std::wstring(L"-u"), script.path.native(), std::wstring(L"import-cards"),
            std::wstring(L"--install"), target.path.native(), std::wstring(L"--pictures")};
        child_process child;
        std::vector<environment_entry> environment;
        for (const auto& [name, value] : game.server_environment) environment.emplace_back(name, value);
        if (!input || !child.start(python.path, script.path.parent_path(), args, input.get(), writer.get(), true,
            environment, game.server_ignored_prefix ? game.server_ignored_prefix : L""))
            return {"failed", log};
        writer = {};

        output_lines lines;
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
        if (!child.stop()) return {"failed", log};
        drain();
        lines.finish(report);
        if (canceled) return {"canceled", log};
        if (code == 2) return {"network", log};
        if (code != 0 || !lines.completed() || !read_card_status(target.path, game)) return {"failed", log};
        return {"complete", log};
    }
}
