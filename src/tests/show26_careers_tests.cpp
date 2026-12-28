#include "std_include.hpp"
#include "test.hpp"
#include "games/show26_careers.hpp"
#include "games/show26_progress.hpp"
#include "games/show26_run_lock.hpp"
#include "show23/input_paths.hpp"

#include <utils/cryptography.hpp>
#include <versions/records.hpp>

#include <miniz.h>

#undef GetObject // Windows.h; the JSON library has one, too

#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <span>
#include <thread>

// The careers are made up: small, with a size, a number of players and a list of tables of their own. They are
// built here, piece by piece. fixtures/show26_careers/cases.json has the expected results, from another program.
namespace
{
    namespace fs = std::filesystem;
    namespace careers = show26_careers;
    namespace progress = show26_progress;

    const fs::path fixtures = "src/tests/fixtures/show26_careers";
    const std::string career = "CARR00000000000000AB";

    std::string read(const fs::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    void write(const fs::path& path, const std::string_view text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    const rapidjson::Document& cases()
    {
        static const auto doc = []
        {
            rapidjson::Document value;
            const auto text = read(fixtures / "cases.json");
            value.Parse(text.data(), text.size());
            return value;
        }();
        return doc;
    }

    careers::format made_up()
    {
        const auto& value = cases()["format"];
        return {value["size"].GetUint(), value["players"].GetUint(), value["layout"].GetString()};
    }

    std::string sha256(const std::string_view bytes)
    {
        utils::cryptography::sha256::stream hash;
        hash.update(bytes.data(), bytes.size());
        return hash.finish_hex();
    }

    std::string raw_sha256(const std::string_view bytes)
    {
        const auto hex = sha256(bytes);
        std::string result;
        for (std::size_t i = 0; i < hex.size(); i += 2) result += static_cast<char>(std::stoi(hex.substr(i, 2), nullptr, 16));
        return result;
    }

    std::string unpacked(const fs::path& folder)
    {
        const auto packed = read(folder / "SAVE_000");
        std::string data(1 << 20, '\0');
        auto size = static_cast<mz_ulong>(data.size());
        if (mz_uncompress(reinterpret_cast<unsigned char*>(data.data()), &size,
            reinterpret_cast<const unsigned char*>(packed.data()), static_cast<mz_ulong>(packed.size())) != MZ_OK) return {};
        data.resize(size);
        return data;
    }

    std::string pack(const std::string_view data, const int level = 6)
    {
        std::string packed(mz_compressBound(static_cast<mz_ulong>(data.size())), '\0');
        auto size = static_cast<mz_ulong>(packed.size());
        CHECK(mz_compress2(reinterpret_cast<unsigned char*>(packed.data()), &size,
            reinterpret_cast<const unsigned char*>(data.data()), static_cast<mz_ulong>(data.size()), level) == MZ_OK);
        packed.resize(size);
        return packed;
    }

    void store_career(const fs::path& folder, const std::string_view data)
    {
        const auto packed = pack(data);
        write(folder / "SAVE_000", packed);
        write(folder / "META", raw_sha256(packed));
    }

    // ---- the made-up careers ----

    std::string little(const std::uint32_t value, const unsigned bytes)
    {
        std::string result;
        for (unsigned i = 0; i < bytes; ++i) result += static_cast<char>(value >> (8 * i));
        return result;
    }

    std::string padded(std::string name) { name.resize(16, '\0'); return name; }

    using fields = std::vector<std::pair<std::string, unsigned>>;

    std::string describe(const std::vector<std::pair<std::string, fields>>& tables)
    {
        std::string out = "[DESC]";
        for (const auto& [name, list] : tables)
        {
            out += padded(name) + little(0, 4) + little(static_cast<std::uint32_t>(list.size()), 4);
            for (const auto& [field, size] : list) out += padded(field) + std::string(12, '\0') + little(size, 4);
        }
        return out + "[DATA]";
    }

    std::string table(const std::string& name, const unsigned count, const std::string& rows) { return padded(name) + little(count, 4) + rows; }

    struct made
    {
        std::string last = "TESTER";
        std::string uuid = "0a1b2c3d-1111-2222-3333-444455556666";
        unsigned first = 40, tokens = 300, days = 5;
        std::vector<unsigned> numbers{0, 1, 2, 3, 4};
    };
    const std::string other_uuid = "99999999-1111-2222-3333-444455556666";

    // Three blocks as in a real career: the options with the career's ID, the training with the tokens and the days
    // played, and the players, each with a small table of its own behind it.
    std::string build_career(const made& of = {})
    {
        fields ratings;
        for (const auto* name : {"BAT_PRC_FLY_GB", "RANK", "CONTACT_LEFT", "CONTACT_RIGHT", "POWER_LEFT", "POWER_RIGHT", "BATTING_CLUTCH",
            "BUNTING_ABILITY", "DRG_BUNTING_ABLT", "PLATE_VISION", "PLATE_DISCIPLINE", "POTENTIAL", "DURABILITY", "SPEED", "BASE_STEALING",
            "BASERUNNING_AGG", "ARM_STRENGTH", "ARM_ACCURACY", "FIELDING_ABILITY", "REACTION_TIME", "REACTION_RIGHT", "REACTION_FORWARD",
            "REACTION_BACK", "BLOCKING", "HIT_ZONES", "STAMINA", "PITCHING_CLUTCH", "HITS_PER_BF", "HITS_PER_BF_RGHT", "HR_PER_BF",
            "K_PER_BF_LEFT", "K_PER_BF_RIGHT", "BB_PER_BF"}) ratings.emplace_back(name, std::string_view(name) == "HIT_ZONES" ? 12 : 1);
        const unsigned width = static_cast<unsigned>(ratings.size()) + 11, players = 5;
        std::string rows, profiles, uuid = of.uuid;
        uuid.resize(40, '\0');
        for (unsigned number = 0; number < players; ++number)
            for (unsigned place = 0; place < width; ++place) rows += static_cast<char>((of.first + number + place) % 100);
        for (unsigned row = 0; row < players; ++row)
            profiles += little(0, 2) + padded("MADE") + padded(row + 1 == players ? of.last : "SOMEBODY") + little(of.numbers[row], 2) +
                table("D_QUIRKS", 1, "\1\2\3\4");
        return "LE90" + std::string(4, '\0') +
            describe({{"D_GAME_OPTIONS", {{"SEASONDATE", 2}, {"UUID_STR", 40}}}, {"D_PLAYER_ATTS", ratings}}) +
            table("D_GAME_OPTIONS", 1, little(0, 2) + uuid) + table("D_PLAYER_ATTS", 1, rows.substr(rows.size() - width)) +
            describe({{"D_SPOTLIGHT", {}}, {"D_CR_TRNG_DATA", {{"LAST_BOOST_TYPE", 1}, {"SHOW_TOKENS", 2}, {"SHOW_POINTS", 2}}},
                {"D_CR_HISTORY", {{"NUM_YEARS_STORED", 1}, {"DAYS_PLAYED", 2}}}}) +
            table("D_SPOTLIGHT", 1, "") + table("D_CR_TRNG_DATA", 1, little(7, 1) + little(of.tokens, 2) + little(33, 2)) +
            table("D_CR_HISTORY", 1, little(1, 1) + little(of.days, 2)) +
            describe({{"D_PLR_PROFILE", {{"PLAYER_ID", 2}, {"FIRST_NAME", 16}, {"LAST_NAME", 16}, {"DATABASE_INDEX", 2}}},
                {"D_QUIRKS", {{"QUIRKS", 4}}}, {"D_PLAYER_ATTS", ratings}}) +
            table("D_PLR_PROFILE", players, profiles) + table("D_PLAYER_ATTS", players, rows) + std::string(64, '\0');
    }

    // The three files of every case in cases.json, some of them broken on purpose.
    using files = std::map<std::string, std::string>;
    std::map<std::string, files> build_cases()
    {
        const auto good = build_career(), packed = pack(good), training = padded("D_CR_TRNG_DATA") + little(1, 4);
        const auto tokens_at = good.find(training) + training.size() + 1;
        const auto of = [](const std::string& stream) -> files
        {
            return {{"TITLE", "Made Tester, Catcher, Spring Game 2" + std::string(1, '\0')}, {"META", raw_sha256(stream)}, {"SAVE_000", stream}};
        };
        const auto with = [](files value, const std::string& name, const std::string& bytes) { value[name] = bytes; return value; };
        const auto without = [](files value, const std::string& name) { value.erase(name); return value; };
        const auto swapped = [&](const std::string& from, const std::string& to)
        {
            auto data = good;
            CHECK(from.size() == to.size() && data.find(from) != data.npos);
            data.replace(data.find(from), from.size(), to);
            return of(pack(data));
        };
        const auto tokens = [&](const unsigned value) { return of(pack(std::string(good).replace(tokens_at, 2, little(value, 2)))); };
        auto twice = good.substr(0, good.size() - 64) + training + good.substr(tokens_at - 1, 5);
        twice.resize(good.size(), '\0');
        auto options = good.substr(0, good.size() - 120) + padded("D_GAME_OPTIONS") + little(1, 4);
        options.resize(good.size(), '\0');
        auto wrong_sum = packed;
        wrong_sum.back() ^= 1;
        return {
            {"good", of(packed)}, {"good-level-1", of(pack(good, 1))}, {"good-level-9", of(pack(good, 9))},
            {"good-0-tokens", tokens(0)}, {"good-40000-tokens", tokens(40000)},
            {"good-title-utf8", with(of(packed), "TITLE", "Made Tester, \xed\x8f\xac\xec\x88\x98, 2026" + std::string(1, '\0'))},
            {"good-other-player", of(pack(build_career({"SOMEONE NEW", other_uuid})))},
            {"good-other-career-same-name", of(pack(build_career({"TESTER", other_uuid})))},
            {"good-same-career-later", of(pack(build_career({.first = 41, .tokens = 12})))},
            {"good-same-career-new-name", of(pack(build_career({"SOMEONE NEW"})))},
            {"without-id", of(pack(build_career({"TESTER", ""})))},
            {"odd-id", of(pack(build_career({"TESTER", "0A1B2C3D-1111-2222-3333-444455556666"})))},
            {"options-twice", of(pack(options))},
            {"meta-wrong", with(of(packed), "META", std::string(32, '\0'))},
            {"meta-short", with(of(packed), "META", raw_sha256(packed).substr(0, 31))},
            {"meta-of-the-unpacked", with(of(packed), "META", raw_sha256(good))},
            {"no-meta", without(of(packed), "META")}, {"no-title", without(of(packed), "TITLE")},
            {"one-file-too-many", with(of(packed), "SAVE_001", "x")},
            {"cut-off", of(packed.substr(0, packed.size() / 2))}, {"end-missing", of(packed.substr(0, packed.size() - 1))},
            {"one-byte-changed", of(wrong_sum)}, {"something-behind", of(packed + "more")}, {"two-streams", of(packed + packed)},
            {"not-packed", of(good)}, {"empty", of("")},
            {"one-byte-more", of(pack(good + '\0'))}, {"one-byte-less", of(pack(good.substr(0, good.size() - 1)))},
            {"other-beginning", swapped("LE90", "LE93")}, {"other-field", swapped("SHOW_TOKENS", "SHOW_TOKENZ")},
            {"tokens-twice", of(pack(twice))}, {"tokens-table-with-two-rows", swapped(training, padded("D_CR_TRNG_DATA") + little(2, 4))},
            {"players-out-of-order", of(pack(build_career({.numbers = {0, 1, 2, 4, 3}})))}, {"player-without-name", of(pack(build_career({.last = ""})))},
        };
    }

    // LAUNCHER_CAREER_CASES: a folder with the same cases as another program has packed them, instead.
    const std::map<std::string, files>& all_cases()
    {
        static const auto result = []
        {
            wchar_t folder[MAX_PATH]{};
            const auto length = GetEnvironmentVariableW(L"LAUNCHER_CAREER_CASES", folder, MAX_PATH);
            if (!length || length >= MAX_PATH) return build_cases();
            std::map<std::string, files> given;
            for (const auto& entry : fs::directory_iterator(folder))
                for (const auto& file : fs::directory_iterator(entry.path())) given[entry.path().filename().string()][file.path().filename().string()] = read(file.path());
            return given;
        }();
        return result;
    }

    // Every file below a folder with its bytes.
    std::map<std::string, std::string> everything(const fs::path& folder)
    {
        std::map<std::string, std::string> result;
        std::error_code error;
        for (const auto& entry : fs::recursive_directory_iterator(folder, error))
            result[entry.path().lexically_relative(folder).generic_string()] = entry.is_directory() ? "" : read(entry.path());
        return result;
    }

    void set_time(const fs::path& path, const std::int64_t unix)
    {
        const show23::input_paths::handle file(CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        const auto ticks = static_cast<std::uint64_t>(unix) * 10'000'000 + 116'444'736'000'000'000;
        const FILETIME time{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
        CHECK(file && SetFileTime(file.get(), &time, nullptr, &time));
    }

    std::int64_t time_of(const fs::path& path)
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        CHECK(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data));
        return (static_cast<std::int64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    }

    constexpr auto entry_1 = "000001-set";
    constexpr std::int64_t evening = 1'798'336'920; // 26 December 2026

    // A made-up run with one career, another save beside it, and the store of the copies.
    struct place
    {
        fs::path root = fs::temp_directory_path() / (L"sp-careers-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++count));
        fs::path home = root / L"launcher \u00e9", run = home / "run", saves = run / "_sd" / "savedata",
            undone = home / "run.tokens-undo", store = root / "store";
        careers::format known = made_up();
        careers::probe probe;
        std::int64_t now = evening + 3600;
        static inline std::atomic_uint count{};

        explicit place(const std::string& name = "good")
        {
            write(run / "preview26.json", "{}");
            write(run / "dd-state.json", "{\"state\":1}");
            write(saves / "FRAN00000000000000CD" / "SAVE_000", "another save");
            put(name);
        }
        ~place() { std::error_code ignored; fs::remove_all(root, ignored); }

        // As the game does: the whole folder is written again.
        void put(const std::string& name, const std::int64_t time = evening, const std::string& id = career)
        {
            std::error_code ignored;
            fs::remove_all(saves / id, ignored);
            fs::create_directories(saves / id);
            for (const auto& [file, bytes] : all_cases().at(name)) write(saves / id / file, bytes);
            for (const auto& entry : fs::directory_iterator(saves / id)) set_time(entry.path(), time);
            set_time(saves / id, time + 5);
        }

        // A career of its own making.
        void put(const made& of, const std::int64_t time)
        {
            const auto packed = pack(build_career(of));
            write(saves / career / "SAVE_000", packed);
            write(saves / career / "META", raw_sha256(packed));
            write(saves / career / "TITLE", std::string("Made\0", 5));
            set_time(saves / career / "SAVE_000", time);
        }

        careers::install install() const { return {run, store, "aaaa", "0.1.19"}; }
        // As the page does it: for the copy and the career it shows.
        std::string set(const unsigned tokens) { return careers::change(install(), {career, tokens, {}, one().state}, ++now, known, probe); }
        std::string undo()
        {
            const auto shown = one();
            return careers::change(install(), {career, std::nullopt, shown.copy, shown.state}, ++now, known, probe);
        }
        std::vector<careers::career> all() const { return careers::list(run, known).value_or(std::vector<careers::career>{}); }
        // A click for the first change, whatever the page offers.
        std::string click(const std::string& state) { return careers::change(install(), {career, std::nullopt, "1", state}, ++now, known, probe); }
        careers::career one() const
        {
            for (auto& value : all()) if (value.id == career) return value;
            return {};
        }
        unsigned tokens() const { return one().tokens.value_or(99'999); }

        // Nothing beside the run but the careers that are kept, and nothing of ours in the run.
        bool tidy() const
        {
            for (const auto& [name, bytes] : everything(run)) if (name.find("change") != name.npos || name.find("tokens") != name.npos) return false;
            return std::ranges::all_of(fs::directory_iterator(home), [&](const auto& entry) { return entry.path() == run || entry.path() == undone; });
        }
        // Where the careers from before are, with the token number each has.
        std::vector<unsigned> kept() const
        {
            std::vector<unsigned> result;
            std::error_code error;
            for (const auto& entry : fs::directory_iterator(undone / career, error))
            {
                if (!fs::exists(entry.path() / "old" / "SAVE_000")) continue;
                const auto data = unpacked(entry.path() / "old");
                const auto at = cases()["format"]["tokens_at"].GetUint();
                result.push_back(static_cast<unsigned char>(data.at(at)) | static_cast<unsigned char>(data.at(at + 1)) << 8);
            }
            return result;
        }
    };

    struct child
    {
        PROCESS_INFORMATION info{};
        child(const fs::path& program, std::wstring arguments)
        {
            STARTUPINFOW startup{sizeof(startup)};
            auto command = L"\"" + program.wstring() + L"\" " + arguments;
            CHECK(CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info));
        }
        ~child()
        {
            if (!info.hProcess) return;
            if (WaitForSingleObject(info.hProcess, 0) != WAIT_OBJECT_0) TerminateProcess(info.hProcess, 9);
            WaitForSingleObject(info.hProcess, 5000);
            CloseHandle(info.hThread);
            CloseHandle(info.hProcess);
        }
        child(const child&) = delete;
        child& operator=(const child&) = delete;
        DWORD wait() const
        {
            DWORD code = 999;
            if (WaitForSingleObject(info.hProcess, 60'000) == WAIT_OBJECT_0) GetExitCodeProcess(info.hProcess, &code);
            return code;
        }
    };

    fs::path own_program()
    {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
        return path;
    }

    std::wstring quoted(const fs::path& path) { return L"\"" + path.wstring() + L"\""; }

    // This program again, which ends itself hard at a step: 111 when it got there.
    DWORD cut(const place& at, const std::wstring& action, const std::string& step)
    {
        return child(own_program(), L"--career made-up " + quoted(at.run) + L" " + quoted(at.store) + L" " + fs::path(career).wstring() +
            L" " + action + L" " + fs::path(step).wstring()).wait();
    }

    const std::vector<std::string> steps{"copied", "change.json", "change-2.json", "before", "new", "old-out", "new-in", "done", "copied-again"};
}

// --career-cases <folder>: writes the made-up careers there, for the feature checks.
// --career <made-up|real> <run> <store> <career> <tokens|undo|list|wait> [<step to end at> | meet <folder>]
// Also by hand, with a copy of a real career: the launcher's own code without a launcher.
std::optional<int> career_child(const std::span<wchar_t*> args)
{
    if (args.size() == 3 && std::wstring_view(args[1]) == L"--career-cases")
    {
        for (const auto& [name, list] : all_cases())
            for (const auto& [file, bytes] : list) write(fs::path(args[2]) / name / file, bytes);
        return 0;
    }
    if (args.size() < 7 || std::wstring_view(args[1]) != L"--career") return std::nullopt;
    const auto known = std::wstring_view(args[2]) == L"made-up" ? made_up() : careers::format{};
    const fs::path run = args[3];
    const auto id = fs::path(args[5]).string(), action = fs::path(args[6]).string();
    const auto last = args.size() > 7 ? fs::path(args[7]).string() : std::string{};
    const fs::path meeting = last == "meet" && args.size() > 8 ? args[8] : L"";
    const auto until = [](const std::function<bool()>& there) { for (int i = 0; i < 1000 && !there(); ++i) Sleep(5); };
    const auto here = [&](const char* what)
    {
        return std::ranges::count_if(fs::directory_iterator(meeting), [&](const auto& entry) { return entry.path().filename().string().starts_with(what); });
    };
    const careers::probe probe{[&](const std::string_view step)
    {
        if (step == last) TerminateProcess(GetCurrentProcess(), 111);
        const auto me = std::to_string(GetCurrentProcessId());
        if (!meeting.empty() && step == "copied")
        {
            write(meeting / ("before-" + me), "");
            until([&] { return here("before-") == 2; });
            if (here("before-") == 2) write(meeting / "met", "");
        }
        if (!meeting.empty() && step == "locked")
        {
            write(meeting / ("inside-" + me), "");
            Sleep(300);
            if (here("inside-") == 2) write(meeting / "both-inside", "");
            fs::remove(meeting / ("inside-" + me));
        }
    }, {}};
    if (action == "wait")
    {
        Sleep(30'000);
        return 0;
    }
    if (action == "list")
    {
        const auto all = careers::list(run, known);
        if (!all) std::puts("playing");
        else for (const auto& value : *all)
            std::printf("%s | %s | saved %lld | tokens %d | %s | undo %lld%s%s%s\n", value.id.c_str(), value.title.c_str(),
                static_cast<long long>(value.saved), value.tokens ? static_cast<int>(*value.tokens) : -1, value.problem.c_str(),
                static_cast<long long>(value.undo.value_or(0)), value.missing ? " | missing" : "", value.notice ? " | notice" : "", value.another ? " | another" : value.held ? " | held" : "");
        return all ? 0 : 1;
    }
    careers::request wish{id};
    if (action != "undo") wish.tokens = static_cast<unsigned>(std::stoul(action));
    for (const auto& value : careers::list(run, known).value_or(std::vector<careers::career>{}))
        if (value.id == id) { wish.copy = value.copy; wish.state = value.state; }
    const auto result = careers::change({run, args[4], "aaaa", "0.1.19"}, wish, std::time(nullptr), known, probe);
    std::printf("%s\n", result.empty() ? "done" : result.c_str());
    return result.empty() ? 0 : result == "playing" ? 2 : 1;
}

TEST(show26_careers_every_made_up_case_has_its_expected_result)
{
    unsigned good{}, damaged{}, unknown{};
    for (const auto& entry : cases()["cases"].GetObject())
    {
        const std::string name = entry.name.GetString(), expected = entry.value["result"].GetString();
        place at(name);
        const auto before = everything(at.saves);
        const auto shown = at.one();
        CHECK(at.all().size() == 1 && shown.id == career);
        if (expected != "ok")
        {
            const std::string problem = expected == "damaged" ? "damaged" : "unknown";
            ++(expected == "damaged" ? damaged : unknown);
            const bool readable = name == "no-title" || name == "without-id" || name == "odd-id";
            if (readable) CHECK(shown.problem.empty() && shown.tokens); // not broken, only not to be changed
            else CHECK(shown.problem == problem && !shown.tokens && !shown.undo);
            if (shown.problem != problem && !readable) std::printf("    %s: %s\n", name.c_str(), shown.problem.c_str());
            CHECK(at.set(500) == problem && !at.undo().empty());
            CHECK(everything(at.saves) == before && at.tidy() && !fs::exists(at.undone));
            continue;
        }
        ++good;
        CHECK(shown.problem.empty() && shown.tokens == entry.value["tokens"].GetUint() && shown.title == entry.value["title"].GetString());
        CHECK(sha256(unpacked(at.saves / career)) == entry.value["unpacked"].GetString());
        for (const auto& after : entry.value["after"].GetObject())
        {
            at.put(name);
            const auto value = static_cast<unsigned>(std::stoul(after.name.GetString()));
            CHECK(at.set(value).empty() && at.tokens() == value);
            CHECK(sha256(unpacked(at.saves / career)) == after.value.GetString());
            CHECK(read(at.saves / career / "META") == raw_sha256(read(at.saves / career / "SAVE_000")));
            CHECK(read(at.saves / career / "TITLE") == before.at(career + "/TITLE") && at.tidy());
        }
    }
    CHECK(good == 10 && damaged == 18 && unknown == 6 && all_cases().size() == 34);
}

TEST(show26_careers_of_another_game_version_are_refused)
{
    place at;
    at.known = {}; // the real one: these made-up careers are another version for it
    CHECK(at.known.size == 34'201'600 && at.known.players == 3335);
    CHECK(at.one().problem == "unknown" && at.set(500) == "unknown" && at.tidy());
    at.known = made_up();
    ++at.known.players;
    CHECK(at.one().problem == "damaged" && at.set(500) == "damaged");
    CHECK(at.set(25'001) == "number" && careers::change(at.install(), {"FRAN00000000000000CD", 5, {}, "empty"}, 1, made_up()) == "failed");
    CHECK(careers::change(at.install(), {"../" + career, 5, {}, "empty"}, 1, made_up()) == "failed");
}

TEST(show26_careers_change_keeps_times_other_saves_and_a_copy)
{
    place at;
    const auto folder = at.saves / career;
    const auto original = everything(folder);
    std::map<std::string, std::int64_t> times;
    for (const auto* name : {"", "TITLE", "META", "SAVE_000"}) times[name] = time_of(folder / name);
    CHECK(at.set(500).empty());
    for (const auto& [name, time] : times) CHECK(time_of(folder / name) == time && time_of(at.undone / career / entry_1 / "before" / name) == time);
    CHECK(everything(folder).size() == 3 && read(at.saves / "FRAN00000000000000CD" / "SAVE_000") == "another save");
    CHECK(at.one().saved == evening && at.one().undo == evening && !at.one().notice && at.tidy());
    // A copy and the original, both whole.
    for (const auto* name : {"before", "old"}) CHECK(everything(at.undone / career / entry_1 / name) == original);

    // The progress is copied before and after, both as closed normally.
    const auto copies = progress::copies(at.store);
    CHECK(copies.size() == 2 && std::ranges::all_of(copies, &progress::copy::good));
    CHECK(progress::keep(at.store, at.run, "aaaa", "0.1.19", progress::ending::crashed, ++at.now) == progress::kept::unchanged);

    // The same number again changes nothing and leaves the way back alone.
    const auto before = everything(at.home);
    CHECK(at.set(500).empty() && everything(at.home) == before);
}

TEST(show26_careers_undo_goes_back_once)
{
    place at;
    const auto original = everything(at.saves / career);
    const auto folder_time = time_of(at.saves / career);
    CHECK(at.undo() == "failed" && !at.one().undo);
    CHECK(at.set(500).empty() && at.set(800).empty() && at.kept() == (std::vector<unsigned>{300, 500}));
    CHECK(at.undo().empty() && at.tokens() == 500);
    CHECK(!at.one().undo && at.undo() == "failed" && at.tokens() == 500); // an Undo isn't undone again, and no older one is offered
    CHECK(at.kept() == (std::vector<unsigned>{300, 500, 800}));           // but nothing is thrown away
    at.put("good");
    CHECK(at.set(500).empty());
    // More games: the game has written the career again, later, with other contents.
    at.put("good-0-tokens", evening + 7200);
    CHECK(at.one().saved == evening + 7200 && at.one().undo == evening && !at.one().notice);
    CHECK(at.undo().empty() && everything(at.saves / career) == original && time_of(at.saves / career) == folder_time);
    CHECK(at.kept().back() == 0 && at.tidy());
}

TEST(show26_careers_undo_goes_by_the_id_of_the_career)
{
    // The same name isn't enough, and another name is no hindrance.
    for (const auto& [name, answer] : std::map<std::string, std::string>{{"good-other-player", "another"}, {"good-other-career-same-name", "another"},
        {"good-same-career-later", ""}, {"good-same-career-new-name", ""}, {"without-id", "another"}, {"odd-id", "another"}})
    {
        place at;
        const auto original = everything(at.saves / career);
        CHECK(at.set(500).empty());
        at.put(name, evening + 60);
        const auto before = everything(at.saves);
        CHECK(at.one().another == !answer.empty() && at.one().undo.has_value() == answer.empty() && at.click(at.one().state) == answer);
        CHECK(answer.empty() ? everything(at.saves / career) == original : everything(at.saves) == before);
        CHECK(at.tidy());
    }
    // Without an ID there would be no way back: nothing is set.
    for (const std::string name : {"without-id", "odd-id"})
    {
        place at(name);
        const auto before = everything(at.saves);
        CHECK(at.set(500) == "unknown" && everything(at.saves) == before && !fs::exists(at.undone));
    }
}

TEST(show26_careers_a_click_is_only_for_what_the_page_has_shown)
{
    place at;
    CHECK(at.set(500).empty());
    const auto shown = at.one();
    const auto ask = [&](const careers::career& value, const std::optional<unsigned> tokens = {})
    {
        return careers::change(at.install(), {career, tokens, value.copy, value.state}, ++at.now, at.known);
    };
    CHECK(shown.copy == "1" && shown.state.size() == 64);
    // Another window has set them again meanwhile: another copy, and another career in the place.
    CHECK(at.set(800).empty());
    CHECK(ask(shown) == "failed" && ask(shown, 5) == "failed" && at.tokens() == 800);
    auto mixed = shown;
    mixed.copy = at.one().copy;
    CHECK(ask(mixed) == "failed" && at.tokens() == 800);
    mixed = at.one();
    mixed.copy = shown.copy;
    CHECK(ask(mixed) == "failed" && at.tokens() == 800);
    // Played on since the page was shown: that is a career nobody said yes to.
    const auto now = at.one();
    at.put("good-same-career-later", evening + 7200);
    CHECK(ask(now) == "failed" && ask(now, 5) == "failed" && at.tokens() == 12);
    fs::remove_all(at.saves / career);
    CHECK(ask(now) == "failed" && !fs::exists(at.saves / career));
}

TEST(show26_careers_nothing_happens_while_the_game_is_open)
{
    place at;
    CHECK(at.set(500).empty());
    const auto before = everything(at.saves);
    const auto shown = at.one();
    const auto refused = [&]
    {
        return !careers::list(at.run, at.known) && everything(at.saves) == before && at.tidy() &&
            careers::change(at.install(), {career, 600, {}, shown.state}, ++at.now, at.known) == "playing" &&
            careers::change(at.install(), {career, std::nullopt, shown.copy, shown.state}, ++at.now, at.known) == "playing" && everything(at.saves) == before;
    };
    {
        const show26::byte_lock lock(show26::run_lock(at.run));
        CHECK(lock && refused());
    }
    for (const auto* name : {"_sd/kept/keeper.lock", "logs/save-keeper.lock"})
    {
        CHECK(!fs::exists(at.run / name)); // never made by the launcher
        write(at.run / name, "");
        {
            const show23::input_paths::handle game(CreateFileW((at.run / name).c_str(), GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
            CHECK(game && refused());
        }
        CHECK(at.tokens() == 500 && fs::exists(at.run / name)); // left behind after a crash: free, and it stays
        fs::remove(at.run / name);
    }
    fs::copy_file(own_program(), at.run / "app-online.exe");
    {
        const child game(at.run / "app-online.exe", L"--career made-up x x x wait");
        CHECK(refused());
    }
    CHECK(at.set(600).empty() && at.tokens() == 600);
    // The same program from another folder is another game, and one that has ended counts for nothing, although
    // Windows still lists it while somebody holds on to it.
    fs::copy_file(own_program(), at.root / "app.exe");
    const child elsewhere(at.root / "app.exe", L"--career made-up x x x wait"), over(at.root / "app.exe", L"--career made-up x x x list");
    CHECK(over.wait() != 999 && at.set(700).empty() && at.tokens() == 700);
    // Started by hand, past the lock, in the last moment.
    std::unique_ptr<child> game;
    at.probe.step = [&](const std::string_view now) { if (now == "new") game = std::make_unique<child>(at.run / "app-online.exe", L"--career made-up x x x wait"); };
    const auto last = everything(at.saves);
    CHECK(at.set(800) == "playing" && everything(at.saves) == last);
    game.reset();
    CHECK(at.tokens() == 700 && !at.one().notice);
}

// What is said goes by what is there. "failed" is "Nothing was changed".
TEST(show26_careers_say_only_what_is_really_there)
{
    const auto during = [](place& at, const std::string& step, const std::function<void()>& what)
    {
        at.probe.step = [step, what](const std::string_view now) { if (now == step) what(); };
    };
    const auto entry = [](const place& at) { return at.undone / career / entry_1; };
    {
        place at;
        at.probe.free = 1024;
        CHECK(at.set(500) == "space" && at.tokens() == 300 && !fs::exists(at.undone));
    }
    // Something else changes the career, or our own files, before anything is moved.
    for (const std::string file : {"place", "before", "new"})
    {
        place at;
        during(at, "new", [&] { if (file == "place") at.put("good-0-tokens"); else write(entry(at) / file / "SAVE_000", "damaged"); });
        CHECK(at.set(500) == "failed" && at.tokens() == (file == "place" ? 0u : 300u) && !fs::exists(entry(at) / "old") && !at.one().undo && !at.one().notice);
    }
    // Another program holds a file and doesn't let go.
    for (const std::string step : {"new", "old-out"})
    {
        place at;
        const auto before = everything(at.saves);
        show23::input_paths::handle other;
        during(at, step, [&] { other = show23::input_paths::handle(CreateFileW(((step == "new" ? at.saves / career : entry(at) / "new") / "SAVE_000").c_str(),
            GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)); });
        CHECK(at.set(500) == "failed" && other && everything(at.saves) == before);
        other = {};
        CHECK(!at.one().notice && !at.one().undo && at.tidy());
    }
    {
        place at; // only for a moment: that is waited for
        std::jthread letting_go;
        during(at, "new", [&]
        {
            const auto other = CreateFileW((at.saves / career / "META").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            letting_go = std::jthread([other] { Sleep(300); CloseHandle(other); });
        });
        CHECK(at.set(500).empty() && at.tokens() == 500 && at.tidy());
    }
    {
        place at; // our new one is taken away between the two moves: the old one is back
        const auto before = everything(at.saves / career);
        during(at, "old-out", [&] { fs::remove(entry(at) / "new" / "SAVE_000"); });
        CHECK(at.set(500) == "failed" && everything(at.saves / career) == before && !at.one().notice);
    }
    {
        place at; // a part of the one that is in: never "saved", never "nothing was changed"
        during(at, "new-in", [&] { fs::remove(at.saves / career / "META"); });
        CHECK(at.set(500) == "interrupted");
        at.probe.step = {};
        CHECK(at.one().notice && at.one().problem == "damaged" && at.undo().empty() && at.tokens() == 300);
    }
    {
        place at; // nothing is left to move: the place is empty, and that is said
        during(at, "old-out", [&] { fs::remove(entry(at) / "new" / "SAVE_000"); fs::rename(entry(at) / "old", at.root / "away"); });
        CHECK(at.set(500) == "interrupted" && at.all().empty()); // and nothing of it counts without "old"
    }
    for (const bool ours_whole : {true, false})
    {
        place at; // the game, started by hand, fills the place between the two moves: nothing replaces that
        const auto before = everything(at.saves / career);
        during(at, "old-out", [&] { at.put("good-0-tokens"); if (!ours_whole) fs::remove(entry(at) / "new" / "SAVE_000"); });
        const auto expected = all_cases().at("good-0-tokens").at("SAVE_000");
        CHECK(at.set(500) == "interrupted" && read(at.saves / career / "SAVE_000") == expected && everything(entry(at) / "old") == before);
        CHECK(at.one().notice && at.one().undo == evening && at.tokens() == 0);
    }
}

namespace
{
    using career_files = std::map<std::string, std::string>;

    // By the tests' own reading, not the launcher's: the files belong together and unpack to a career. The game writes a missing title anew.
    bool is_whole(const fs::path& folder)
    {
        if (!fs::exists(folder / "SAVE_000") || !fs::exists(folder / "META")) return false;
        const auto files = everything(folder);
        return files.size() == 2 + files.count("TITLE") && files.contains("META") && files.contains("SAVE_000") &&
            files.at("META") == raw_sha256(files.at("SAVE_000")) && unpacked(folder).size() == cases()["format"]["size"].GetUint();
    }

    // Another program (the virus scanner, the search index) can hold a file for a moment after it was deleted.
    void clear(const fs::path& folder)
    {
        std::error_code error;
        for (int tries = 0; tries < 100 && (fs::remove_all(folder, error), fs::exists(folder)); ++tries) Sleep(20);
    }

    // Every whole career there is, with all its files.
    std::set<career_files> whole_ones(const place& at)
    {
        std::set<career_files> result;
        for (const auto& entry : fs::recursive_directory_iterator(at.home))
            if (entry.is_directory() && is_whole(entry.path())) result.insert(everything(entry.path()));
        return result;
    }

    struct interruption
    {
        std::string name;
        std::wstring action;                      // what is cut off
        std::function<void(place&)> before;       // what happened until then
        // What has to be there afterwards. The careers that one Undo after the other leads to, by `named`, and whether
        // the page says something: nothing moved yet, between the moves, the new one in but not finished, finished.
        std::vector<std::string> untouched, between, in, done;
        bool says_untouched, says_between, says_in;
    };
}

// The big check. A Set and an Undo, the first one and one after an interruption, are cut off at every step. Then every
// single file, the game's and ours, is missing, damaged or held by another program, one at a time.
namespace
{
    std::vector<interruption> interruptions()
    {
        const auto older = [](place& at) { at.put({.tokens = 7}, evening - 86400); }; // the game has put an older one there
        return {
        {"set", L"900", [](place&) {}, {}, {"first"}, {"first"}, {"first"}, false, true, false},
        {"undo", L"undo", [](place& at) { CHECK(at.set(500).empty()); }, {"first"}, {"first"}, {}, {}, false, true, false},
        {"set after an interrupted set", L"900", [older](place& at) { CHECK(cut(at, L"500", "old-out") == 111); older(at); },
            {"first"}, {"older", "first"}, {"older", "first"}, {"older", "first"}, true, true, false},
        {"undo of an interrupted set", L"undo", [older](place& at) { CHECK(cut(at, L"500", "old-out") == 111); older(at); }, {"first"}, {"first"}, {}, {}, true, true, false}};
    }
}

TEST(show26_careers_survive_every_cut_with_every_file_missing_damaged_or_held)
{
    const auto all = interruptions();
    unsigned tried{}, held{};
    std::map<std::string, unsigned> outcomes;
    const bool full = GetEnvironmentVariableW(L"LAUNCHER_CAREERS_FULL", nullptr, 0) != 0;
    std::mutex counting; // each cut has its own folder and its own thread: it is the drive that takes the time
    const auto sure = [&](const bool good) { std::lock_guard lock(counting); CHECK(good); };
    const auto part = [&](const interruption& what, const std::string& step)
        {
            place at;
            std::map<std::string, career_files> named{{"first", everything(at.saves / career)}};
            what.before(at);
            named["older"] = everything(at.saves / career);
            sure(cut(at, what.action, step) == 111);
            const bool between = step == "old-out", in = step == "new-in", done = step == "done", moved = between || in || done;
            const auto left = at.root / "left";
            fs::copy(at.home, left, fs::copy_options::recursive);
            std::vector<std::string> files;
            for (const auto& [name, bytes] : everything(left))
                if (fs::is_regular_file(left / name) && (name.starts_with("run/_sd/savedata/" + career) || name.starts_with("run.tokens-undo/"))) files.push_back(name);
            unsigned turn{};
            for (const auto& file : files)
                for (const std::string damage : {"missing", "empty", "half", "zeros", "one byte", "held"})
                {
                    // Every kind for every file takes minutes: with LAUNCHER_CAREERS_FULL=1. Otherwise they take turns.
                    if (!full && turn++ % 7 != 0) continue;
                    clear(at.home);
                    fs::copy(left, at.home, fs::copy_options::recursive);
                    const auto path = at.home / file;
                    const auto bytes = read(path);
                    show23::input_paths::handle other;
                    if (damage == "missing") fs::remove(path);
                    if (damage == "empty") write(path, "");
                    if (damage == "half") write(path, bytes.substr(0, bytes.size() / 2));
                    if (damage == "zeros") write(path, std::string(bytes.size(), '\0'));
                    if (damage == "one byte" && !bytes.empty()) { auto changed = bytes; changed[changed.size() / 2] ^= 1; write(path, changed); }
                    if (damage == "held")
                    {
                        other = show23::input_paths::handle(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
                        sure(static_cast<bool>(other));
                        std::lock_guard lock(counting);
                        ++held;
                    }
                    else if (fs::exists(path) && read(path) == bytes) { sure(bytes.empty()); continue; } // nothing to damage

                    // What is there now, from here and not from the launcher.
                    const bool game_file = file.starts_with("run/"), title = file.ends_with("/TITLE"), hold = damage == "held";
                    const bool whole = !between && !(game_file && (hold || !title));
                    auto expected = done ? what.done : in ? what.in : between ? what.between : what.untouched;
                    bool says = done ? false : in ? what.says_in : between ? what.says_between : what.says_untouched;
                    // The finished mark lost: the new one is in its place, so there is nothing to say.
                    // The career in the place broken or not to be read: it is neither of the two any more.
                    const bool open = in || (!moved && what.says_untouched);
                    if (!whole && !between && open) says = true;
                    if (!whole && in && expected.empty()) expected = {"first"};

                    const auto label = what.name + ", " + step + ", " + file + " " + damage + ": ";
                    const auto check = [&](const bool good, const std::string& text)
                    {
                        std::lock_guard lock(counting);
                        CHECK(good);
                        if (!good) std::printf("    %s%s\n", label.c_str(), text.c_str());
                    };
                    const auto had = hold ? std::set<career_files>{} : whole_ones(at);
                    const auto state = hold ? std::map<std::string, std::string>{} : everything(at.home);
                    const auto shown = at.one();
                    if (!hold) // (c): at most a mark in our own entry
                    {
                        auto after = everything(at.home);
                        std::erase_if(after, [&](const auto& item) { return !state.contains(item.first) && (item.first.ends_with("/done") || item.first.ends_with("/unchanged")); });
                        check(after == state, "looking has changed something");
                    }
                    check(shown.notice == says && !shown.another, std::string("says ") + (shown.notice ? "something" : "nothing"));
                    check(shown.missing == between && shown.undo.has_value() == (!expected.empty() && !(hold && game_file)), "offers the wrong thing"); // only what works now
                    {
                        std::lock_guard lock(counting);
                        ++tried;
                        ++outcomes[std::string(says ? "says it" : "silent") + (expected.empty() ? ", nothing to undo" : ", Undo")];
                    }
                    if (hold && game_file)
                    {
                        // Not to be opened: a click fails, and nothing moves.
                        check(at.undo() == "failed", "an Undo over a held file");
                        other = {};
                        check(everything(at.saves) == everything(left / "run/_sd/savedata"), "moved in spite of it");
                        continue;
                    }
                    for (const auto& name : expected) // (b)
                    {
                        const auto answer = at.undo();
                        check(answer.empty(), "Undo says " + answer);
                        if (!hold || !file.starts_with("run/")) check(everything(at.saves / career) == named.at(name), "Undo doesn't lead to the " + name + " career"); // (e)
                        check(!at.one().notice, "still says something after Undo"); // (d)
                    }
                    other = {};
                    if (!hold || !game_file) check(!at.one().undo, "offers more than there is");
                    if (!had.empty()) // (a)
                    {
                        const auto left_over = whole_ones(at);
                        check(std::ranges::includes(left_over, had), "a whole career is gone");
                    }
                    if (damage != "missing" || (expected.empty() && !whole) || file.ends_with("/META")) continue;
                    const auto now = everything(at.saves / career); // (f)
                    if (!now.contains("TITLE")) // to set tokens the title has to be there
                    {
                        check(at.set(77) == "damaged" && everything(at.saves / career) == now, "a career without a title was changed");
                        continue;
                    }
                    check(at.set(77).empty() && at.tokens() == 77 && at.undo().empty() && everything(at.saves / career) == now, "no further change is possible");
                }
        };
    {
        std::vector<std::jthread> parts;
        for (const auto& what : all)
            for (const auto* step : {"change.json", "before", "new", "old-out", "new-in", "done"}) // the next test has them all
                parts.emplace_back([&part, &what, step] { part(what, step); });
    }
    std::printf("    %u combinations, %u of them held:", tried, held);
    for (const auto& [name, count] : outcomes) std::printf(" %s %u;", name.c_str(), count);
    std::printf("\n");
    CHECK(full ? tried > 1800 && held > 400 : tried > 200 && held > 30);
}

// Two files at once, after every cut: both records, a record and the copy, both copies, a record and the mark.
TEST(show26_careers_survive_every_cut_with_two_files_lost_or_held)
{
    const auto all = interruptions();
    std::mutex counting;
    unsigned tried{}, without_a_way{};
    const auto part = [&](const interruption& what, const std::string& step)
    {
        place at;
        std::map<std::string, career_files> known{{"first", everything(at.saves / career)}};
        what.before(at);
        known["older"] = everything(at.saves / career);
        const auto stopped = cut(at, what.action, step);
        const auto left = at.root / "left";
        fs::copy(at.home, left, fs::copy_options::recursive);
        std::vector<std::string> folders;
        for (const auto& entry : fs::directory_iterator(left / "run.tokens-undo" / career)) folders.push_back(entry.path().filename().string());
        std::ranges::sort(folders, std::greater{});
        const bool between = step == "old-out", in = step == "new-in", done = step == "done";
        for (const auto& folder : folders)
            for (const auto& [one, two] : std::vector<std::pair<std::string, std::string>>{{"change.json", "change-2.json"}, {"change.json", "before/META"},
                {"before/SAVE_000", "old/SAVE_000"}, {"change-2.json", "done"}})
                for (const std::string damage : {"lost", "held", "one lost, one held"})
                {
                    if (!fs::exists(left / "run.tokens-undo" / career / folder / one) || !fs::exists(left / "run.tokens-undo" / career / folder / two)) continue;
                    clear(at.home);
                    fs::copy(left, at.home, fs::copy_options::recursive);
                    std::vector<show23::input_paths::handle> others;
                    for (const auto& file : {one, two})
                        if (damage == "lost" || (damage != "held" && file == one)) fs::remove(at.undone / career / folder / file);
                        else others.emplace_back(CreateFileW((at.undone / career / folder / file).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
                    const auto label = what.name + ", " + step + ", " + folder + " " + one + " and " + two + " " + damage + ": ";
                    const auto check = [&](const bool good, const std::string& text)
                    {
                        std::lock_guard lock(counting);
                        CHECK(good);
                        if (!good) std::printf("    %s%s\n", label.c_str(), text.c_str());
                    };
                    check(stopped == 111 && std::ranges::all_of(others, [](const auto& other) { return static_cast<bool>(other); }), "nothing was damaged");

                    auto expected = done ? what.done : in ? what.in : between ? what.between : what.untouched;
                    bool says = done ? false : in ? what.says_in : between ? what.says_between : what.says_untouched;
                    const bool newest = folder == folders.front(), of_set = folder.ends_with("-set");
                    // Without its records nobody knows what the change was to bring there, only what was there before.
                    if (one == "change.json" && two == "change-2.json" && in && newest && of_set) says = true;
                    // Both copies are gone: up to there the way back is right, and nothing else is offered in their place.
                    const bool gone = one.starts_with("before/") && of_set;
                    const std::string whose = what.name == "set after an interrupted set" && folder.starts_with("000002") ? "older" : "first";
                    const auto stops = gone ? std::ranges::find(expected, whose) : expected.end();
                    const bool stopped_there = stops != expected.end();
                    expected.erase(stops, expected.end());

                    const auto had = others.empty() ? whole_ones(at) : std::set<career_files>{};
                    const auto shown = at.one();
                    check(shown.notice == says && shown.undo.has_value() == !expected.empty(), shown.notice ? "says something" : "says nothing");
                    check(shown.held == (stopped_there && expected.empty() && !others.empty()), "says the wrong thing about held files");
                    for (const auto& name : expected)
                    {
                        check(at.undo().empty() && everything(at.saves / career) == known.at(name), "Undo doesn't lead to the " + name + " career");
                        check(!at.one().notice || stopped_there, "still says something");
                    }
                    if (stopped_there)
                    {
                        const auto there = everything(at.saves);
                        check(!at.one().undo && at.undo() == "failed" && everything(at.saves) == there, "offers something else instead");
                        if (damage == "held")
                        {
                            others.clear();
                            check(at.undo().empty() && everything(at.saves / career) == known.at(whose), "no way back when it can be read again");
                        }
                    }
                    else check(!at.one().undo, "offers more than there is");
                    others.clear();
                    const auto now = whole_ones(at);
                    check(std::ranges::includes(now, had), "a whole career is gone");
                    std::lock_guard lock(counting);
                    ++tried;
                    without_a_way += stopped_there;
                }
    };
    {
        std::vector<std::jthread> parts;
        for (const auto& what : all)
            for (const auto* step : {"change-2.json", "before", "new", "old-out", "new-in", "done"}) parts.emplace_back([&part, &what, step] { part(what, step); });
    }
    std::printf("    %u combinations, in %u both copies were lost or held\n", tried, without_a_way);
    CHECK(tried > 250 && without_a_way > 30);
}

TEST(show26_careers_cut_at_every_step_and_played_on)
{
    for (const auto& step : steps)
    {
        const bool between = step == "old-out", moved = between || step == "new-in" || step == "done" || step == "copied-again", finished = step == "done" || step == "copied-again";
        for (const std::string since : {"nothing", "played on", "older", "another", "no id", "none"})
        {
            place at;
            const auto first = everything(at.saves / career);
            CHECK(cut(at, L"900", step) == 111);
            if (since == "played on") at.put({.tokens = 12, .days = 9}, evening + 7200);
            if (since == "older") at.put({.tokens = 0, .days = 4}, evening - 86400);
            if (since == "another") at.put("good-other-career-same-name", evening + 60);
            if (since == "no id") at.put("without-id", evening + 60);
            if (since == "none") fs::remove_all(at.saves / career);
            const auto there = everything(at.saves);
            const auto shown = at.one();
            const bool other = since == "another" || since == "no id", empty = since == "none" || (since == "nothing" && between);
            // Nothing was moved: not a word, whoever plays on. Finished: as after any change.
            const bool open = moved && !finished && since != (between ? "" : "nothing");
            CHECK(shown.notice == (open && !other) && shown.another == (moved && other) && shown.missing == (moved && empty));
            CHECK(shown.undo.has_value() == (moved && !other) && everything(at.saves) == there);
            if (!moved) { CHECK(empty ? at.all().empty() : at.set(5) == (since == "no id" ? "unknown" : "")); continue; }
            CHECK(at.undo() == (!other ? "" : "failed") && (!other || at.click(at.one().state) == "another"));
            CHECK(other ? everything(at.saves) == there : everything(at.saves / career) == first);
            if (!other) { CHECK(!at.one().notice && !at.one().undo); continue; }
            // The other career is deleted later: then the way back is there again.
            fs::remove_all(at.saves / career);
            CHECK(at.one().missing && at.one().notice == !finished && at.undo().empty() && everything(at.saves / career) == first);
        }
    }
}

TEST(show26_careers_every_interruption_stays_reachable)
{
    {
        place at; // set, cut, weeks of playing, set again, cut again: Undo leads to the last weeks first, then to the beginning
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        at.put({.tokens = 7, .days = 40}, evening + 40 * 86400);
        const auto weeks = everything(at.saves / career);
        CHECK(at.one().notice && at.one().undo == evening);
        CHECK(cut(at, L"900", "old-out") == 111);
        CHECK(at.one().missing && at.one().notice && at.one().undo == evening + 40 * 86400);
        CHECK(at.undo().empty() && everything(at.saves / career) == weeks);
        CHECK(!at.one().notice && at.one().undo == evening); // decided, but the first one can still be reached
        CHECK(at.undo().empty() && everything(at.saves / career) == first && !at.one().undo && !at.one().notice);
    }
    {
        place at; // a change that is finished ends the notice, and its own Undo comes first
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        at.put({.tokens = 7}, evening - 60);
        const auto older = everything(at.saves / career);
        CHECK(at.one().notice && at.set(800).empty() && !at.one().notice);
        CHECK(at.undo().empty() && everything(at.saves / career) == older && at.undo().empty() && everything(at.saves / career) == first);
    }
    {
        place at; // an Undo that is cut off itself, again and again: it always leads to the same career, and what it moved is kept
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        at.put({.tokens = 7}, evening - 60);
        const auto older = everything(at.saves / career);
        CHECK(cut(at, L"undo", "old-out") == 111 && at.one().missing && at.one().undo == evening);
        CHECK(cut(at, L"undo", "new") == 111 && cut(at, L"undo", "change.json") == 111 && at.one().missing && at.one().notice);
        CHECK(at.undo().empty() && everything(at.saves / career) == first && !at.one().undo && whole_ones(at).contains(older));
    }
    {
        place at; // finished ones in between: only the very latest is offered, and never an older one after it
        CHECK(at.set(500).empty() && cut(at, L"600", "old-out") == 111 && at.undo().empty() && at.tokens() == 500);
        CHECK(at.set(700).empty() && at.set(800).empty() && at.undo().empty() && at.tokens() == 700 && !at.one().undo);
    }
}

TEST(show26_careers_copies_and_records_that_are_damaged)
{
    const auto interrupted = [](place& at) { CHECK(cut(at, L"900", "old-out") == 111); return at.undone / career / entry_1; };
    {
        place at; // both copies destroyed: nothing moves, and what is said is right
        const auto home = interrupted(at);
        fs::remove(home / "before" / "META");
        write(home / "old" / "SAVE_000", "broken");
        const auto there = everything(at.home);
        const auto place_of_all = everything(at.saves);
        // It is said, but no way back is promised.
        CHECK(at.one().missing && at.one().notice && at.one().saved == evening && !at.one().undo && at.undo() == "failed" && everything(at.saves) == place_of_all);
        for (const auto& [name, bytes] : there) CHECK(everything(at.home).at(name) == bytes);
    }
    for (const std::string which : {"change.json", "change-2.json"})
    {
        place at; // the two records are both readable, but only one fits the career that lies there
        const auto home = interrupted(at);
        place other;
        other.put({.tokens = 55}, evening - 5);
        const auto foreign = interrupted(other);
        fs::copy_file(foreign / "change.json", home / which, fs::copy_options::overwrite_existing);
        CHECK(at.one().undo == evening && at.undo().empty() && at.tokens() == 300);
    }
    {
        place at; // both are lost: the copy is whole by itself, and that is enough
        const auto original = everything(at.saves / career);
        const auto home = interrupted(at);
        write(home / "change.json", "x");
        fs::remove(home / "change-2.json");
        fs::remove(home / "before" / "SAVE_000");
        CHECK(at.one().missing && at.one().notice && at.one().undo == evening && at.undo().empty() && everything(at.saves / career) == original);
    }
}

// Cut after both moves: it has worked. Whoever plays on after that isn't told to go back.
TEST(show26_careers_what_the_place_shows_is_written_down)
{
    for (const bool by_play : {true, false}) // right before Play, or when the page shows the careers
    {
        const auto look = [&](place& at) { if (by_play) careers::settle(at.run, at.known); else at.one(); };
        {
            place at; // a Set: finished, and Undo is offered as after any other
            const auto first = everything(at.saves / career);
            CHECK(cut(at, L"500", "new-in") == 111);
            const auto there = everything(at.saves);
            look(at);
            CHECK(everything(at.saves) == there && fs::exists(at.undone / career / entry_1 / "done"));
            at.put({.tokens = 7, .days = 40}, evening + 40 * 86400);
            CHECK(!at.one().notice && at.one().undo == evening && at.undo().empty() && everything(at.saves / career) == first);
        }
        for (const bool empty : {true, false})
        {
            place at; // an Undo, also into an empty place, where nothing was moved out
            CHECK(cut(at, L"500", "old-out") == 111);
            if (!empty) at.put({.tokens = 7}, evening - 60);
            CHECK(cut(at, L"undo", "new-in") == 111);
            look(at);
            at.put({.tokens = 9, .days = 40}, evening + 40 * 86400);
            CHECK(!at.one().notice && !at.one().undo && at.tokens() == 9);
        }
        {
            place at; // the career from before is back there, by hand or by the game: nothing was changed, nothing to undo
            CHECK(at.set(200).empty() && cut(at, L"500", "old-out") == 111);
            fs::copy(at.undone / career / "000002-set" / "old", at.saves / career);
            look(at);
            CHECK(fs::exists(at.undone / career / "000002-set" / "unchanged"));
            at.put({.tokens = 7, .days = 40}, evening + 40 * 86400);
            CHECK(!at.one().notice && at.one().copy == "1");
        }
        {
            place at; // the mark can't be written: nothing happens, and the next time it can
            CHECK(cut(at, L"500", "new-in") == 111);
            const auto mark = at.undone / career / entry_1 / "done";
            fs::create_directory(mark);
            const auto there = everything(at.home);
            look(at);
            CHECK(everything(at.home) == there && !at.one().notice && at.one().undo == evening);
            fs::remove(mark);
            look(at);
            CHECK(fs::is_regular_file(mark));
        }
    }
    {
        place at; // while the game is open nothing is marked
        CHECK(cut(at, L"500", "new-in") == 111);
        const auto there = everything(at.home);
        const show26::byte_lock lock(show26::run_lock(at.run));
        careers::settle(at.run, at.known);
        CHECK(lock && everything(at.home) == there);
    }
}

// What never moved anything stays nothing, even if the very career it had made comes into the place from elsewhere.
TEST(show26_careers_an_attempt_that_moved_nothing_is_never_finished)
{
    {
        place at;
        CHECK(cut(at, L"500", "new") == 111);
        fs::remove_all(at.saves / career);
        fs::copy(at.undone / career / entry_1 / "new", at.saves / career);
        careers::settle(at.run, at.known);
        CHECK(at.tokens() == 500 && !at.one().undo && !at.one().notice && !fs::exists(at.undone / career / entry_1 / "done"));
    }
    {
        place at; // an Undo into an empty place that was only prepared doesn't end the Set
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111 && cut(at, L"undo", "new") == 111);
        at.put({.tokens = 7}, evening - 60);
        CHECK(at.one().notice && at.one().undo == evening && at.undo().empty() && everything(at.saves / career) == first);
    }
    {
        place at; // one that did move something counts, also without "old"
        CHECK(cut(at, L"500", "old-out") == 111 && cut(at, L"undo", "new-in") == 111);
        careers::settle(at.run, at.known);
        CHECK(fs::exists(at.undone / career / "000002-undo-000001" / "done") && at.tokens() == 300 && !at.one().undo);
    }
}

// The game's save keeper can hold a newer career than the one Undo brings back, and will write over it.
TEST(show26_careers_undo_first_copies_what_the_save_keeper_holds)
{
    const auto fill = [](place& at)
    {
        const auto kept = at.run / "_sd" / "kept";
        for (const auto& [name, bytes] : all_cases().at("good-same-career-later")) write(kept / career / name, bytes);
        write(kept / (career + ".new") / "SAVE_000", "half of a car");
        write(kept / (career + ".new") / "deeper" / "x", "");
        write(kept / (career + ".old") / "META", "any");
        write(kept / "CARR0000000000000001" / "SAVE_000", "another slot");
        std::map<std::string, std::string> expected;
        for (const auto& [name, bytes] : everything(kept)) if (name.starts_with(career)) expected[name] = bytes;
        return expected;
    };
    for (const bool empty : {true, false})
    {
        place at;
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        const auto expected = fill(at);
        if (!empty) write(at.saves / career / "META", "broken");
        const auto kept = at.run / "_sd" / "kept", undo = at.undone / career / "000002-undo-000001";
        const auto there = everything(at.run);
        {
            const show23::input_paths::handle other(CreateFileW((kept / (career + ".old") / "META").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
            CHECK(other && at.undo() == "failed");
        }
        CHECK(everything(at.run) == there && at.one().notice && at.one().undo == evening);
        CHECK(cut(at, L"undo", "game") == 111 && everything(at.run) == there && at.one().undo == evening);
        CHECK(at.undo().empty() && everything(at.saves / career) == first);
        const auto last = at.undone / career / "000004-undo-000001" / "game";
        for (const auto& [name, bytes] : expected) if (!name.ends_with("/x")) CHECK(time_of(last / name) == time_of(kept / name));
        CHECK(everything(last) == expected && everything(at.undone / career / "000003-undo-000001" / "game") == expected);
        for (const auto& [name, bytes] : there) if (name.starts_with("_sd/kept")) CHECK(everything(at.run).at(name) == bytes);
    }
    place at; // over a whole career none of it is needed
    CHECK(at.set(500).empty());
    fill(at);
    CHECK(at.undo().empty() && !fs::exists(at.undone / career / "000002-undo-000001" / "game"));
}

// The game asks only for META and SAVE_000 that belong together, and writes a missing title anew.
TEST(show26_careers_without_a_title_are_whole)
{
    {
        place at;
        fs::remove(at.saves / career / "TITLE");
        const auto first = everything(at.saves / career);
        CHECK(at.tokens() == 300 && at.one().problem.empty() && !at.one().title.empty());
        CHECK(at.set(500) == "damaged" && everything(at.saves / career) == first && !fs::exists(at.undone));
    }
    for (const bool finished : {true, false})
    {
        place at; // Undo over it works, and it is put aside as it is
        const auto original = everything(at.saves / career);
        CHECK(finished ? at.set(500).empty() : cut(at, L"500", "old-out") == 111);
        at.put({.tokens = 7, .days = 40}, evening + 86400);
        fs::remove(at.saves / career / "TITLE");
        const auto there = everything(at.saves / career);
        CHECK(at.one().problem.empty() && at.tokens() == 7 && at.one().notice != finished && at.undo().empty());
        CHECK(everything(at.saves / career) == original && there.size() == 2);
        for (const auto* name : {"before", "old"}) CHECK(everything(at.undone / career / "000002-undo-000001" / name) == there);
    }
    {
        place at; // another career stays another one
        CHECK(cut(at, L"500", "old-out") == 111);
        at.put("good-other-career-same-name");
        fs::remove(at.saves / career / "TITLE");
        const auto there = everything(at.saves);
        CHECK(at.one().another && !at.one().notice && !at.one().undo && at.undo() == "failed" && everything(at.saves) == there);
    }
    {
        place at; // and the same one the same
        CHECK(cut(at, L"500", "new-in") == 111);
        fs::remove(at.saves / career / "TITLE");
        CHECK(!at.one().notice && at.one().undo == evening && at.undo().empty() && at.tokens() == 300 && everything(at.saves / career).size() == 3);
    }
    place at; // but our own copy without its title isn't whole: the other one serves
    CHECK(cut(at, L"500", "old-out") == 111);
    fs::remove(at.undone / career / entry_1 / "before" / "TITLE");
    CHECK(at.undo().empty() && everything(at.saves / career).size() == 3);
}

// What the review found in the design before this one: each time the launcher only looks, as it does when it opens.
TEST(show26_careers_looking_moves_deletes_and_hides_nothing)
{
    const auto look = [](place& at) { careers::settle(at.run, at.known); return at.one(); };
    {
        place at; // the save keeper holds a later one that can't be read at the moment: nothing older goes into the place
        CHECK(cut(at, L"500", "old-out") == 111);
        for (const auto& [name, bytes] : all_cases().at("good-same-career-later")) write(at.run / "_sd" / "kept" / career / name, bytes);
        const show23::input_paths::handle other(CreateFileW((at.run / "_sd" / "kept" / career / "SAVE_000").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        const auto shown = look(at);
        CHECK(other && !fs::exists(at.saves / career) && shown.notice);
    }
    {
        place at; // another whole career lies where ours was being made: it stays
        CHECK(cut(at, L"500", "new") == 111);
        fs::path made;
        for (const auto& entry : fs::recursive_directory_iterator(at.home)) if (entry.path().filename() == "new") made = entry.path();
        for (const auto& [name, bytes] : all_cases().at("good-other-player")) write(made / name, bytes);
        const auto foreign = everything(made);
        look(at);
        CHECK(whole_ones(at).contains(foreign) && at.tokens() == 300);
    }
    for (const bool held : {true, false})
    {
        place at; // an older one is in the place and one record is lost or held: it is said all the same, every time
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        at.put({.tokens = 7}, evening - 86400);
        fs::path record;
        for (const auto& entry : fs::recursive_directory_iterator(at.home)) if (entry.path().filename() == "change.json") record = entry.path();
        show23::input_paths::handle other;
        if (held) other = show23::input_paths::handle(CreateFileW(record.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        else fs::remove(record);
        CHECK(look(at).notice && look(at).notice);
        other = {};
        CHECK(look(at).notice && at.undo().empty() && everything(at.saves / career) == first);
    }
    for (const bool broken : {true, false})
    {
        place at; // a fourth file, as Windows makes one: a broken career goes aside with it, one that would be whole stays
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        if (broken) write(at.saves / career / "META", "x");
        else at.put({.tokens = 7}, evening - 86400);
        write(at.saves / career / "desktop.ini", "x");
        const auto there = everything(at.saves / career);
        CHECK(look(at).notice && at.one().undo.has_value() == broken); // nothing is promised that doesn't work
        if (!broken) { CHECK(at.click(at.one().state) == "damaged" && everything(at.saves / career) == there); continue; }
        CHECK(at.undo().empty() && everything(at.saves / career) == first && everything(at.undone / career / "000002-undo-000001" / "old") == there);
    }
    {
        place at; // all saves are gone, not only this one
        const auto first = everything(at.saves / career);
        CHECK(cut(at, L"500", "old-out") == 111);
        fs::remove_all(at.run / "_sd");
        CHECK(look(at).notice && at.one().missing && at.undo().empty() && everything(at.saves / career) == first);
    }
}

TEST(show26_careers_ended_at_random_moments_are_never_lost)
{
    place at;
    const auto first = everything(at.saves / career);
    std::mt19937 random(26);
    unsigned ended_hard{};
    for (unsigned i = 0; i < 60; ++i)
    {
        {
            const child process(own_program(), L"--career made-up " + quoted(at.run) + L" " + quoted(at.store) + L" " +
                fs::path(career).wstring() + L" " + (at.one().missing || random() % 3 == 0 ? L"undo" : std::to_wstring(1000 + i)));
            if (WaitForSingleObject(process.info.hProcess, 20 + random() % 120) == WAIT_TIMEOUT) ++ended_hard;
        }
        const auto now = at.one();
        CHECK(now.id == career && (now.tokens || (now.missing && now.notice && now.undo)) && at.tidy() && whole_ones(at).contains(first));
    }
    CHECK(ended_hard > 5);
    while (at.one().missing) CHECK(at.undo().empty());
    CHECK(at.set(77).empty() && at.tokens() == 77);
}

TEST(show26_careers_two_launchers_at_once)
{
    place at;
    for (unsigned i = 0; i < 6; ++i)
    {
        const auto meeting = at.root / ("meeting-" + std::to_string(i));
        fs::create_directories(meeting);
        const auto action = [&](const std::wstring& what)
        {
            return L"--career made-up " + quoted(at.run) + L" " + quoted(at.store) + L" " + fs::path(career).wstring() + L" " + what + L" meet " + quoted(meeting);
        };
        const std::wstring other = i % 2 && at.one().undo ? L"undo" : std::to_wstring(200 + i);
        // Both have seen the same career and wait for each other right before the lock.
        const child one(own_program(), action(std::to_wstring(100 + i))), two(own_program(), action(other));
        const auto first = one.wait(), second = two.wait();
        CHECK(fs::exists(meeting / "met") && !fs::exists(meeting / "both-inside"));
        CHECK((first == 0) != (second == 0) && first < 3 && second < 3); // the other one: playing, or not the career it saw
        CHECK((first == 0) == (at.tokens() == 100 + i) && at.tidy());
    }
}

TEST(show26_careers_and_the_rest_of_the_launcher)
{
    place at;
    const auto id = "CARR00000000000000CD";
    at.put("good-title-utf8", evening + 60, id); // a second career, newer
    CHECK(at.all().size() == 2 && at.all()[0].id == id && at.all()[1].id == career);
    CHECK(at.set(500).empty() && at.all()[0].tokens == 300u && at.all()[1].tokens == 500u && !at.all()[0].undo);

    // Whatever lies beside the run under a similar name isn't ours to touch.
    write(at.home / "run.tokens-0123456789abcdef" / career / "new" / "SAVE_000", "somebody's");
    write(at.home / "run.tokens" / career / "old" / "SAVE_000", "somebody's");
    const auto mark = everything(at.home);
    CHECK(at.all().size() == 2 && everything(at.home) == mark);
    fs::remove_all(at.home / "run.tokens-0123456789abcdef");
    fs::remove_all(at.home / "run.tokens");

    // Set up again without progress, Put it back: the changed careers are in the copy, and Undo still works.
    const auto changed = everything(at.saves);
    fs::remove_all(at.run);
    write(at.run / "preview26.json", "{}");
    CHECK(at.all().size() == 1 && at.one().missing && at.one().undo && !at.one().notice && !progress::has_progress(at.run));
    CHECK(progress::put_back(at.store, at.run, progress::copies(at.store).front().id, "0.1.19").empty() && everything(at.saves) == changed);
    CHECK(at.tokens() == 500 && at.undo().empty() && at.tokens() == 300 && at.tidy());
    // The player's files are the game's alone.
    for (const auto& file : progress::player_files(at.run).value()) CHECK(file.path.find("tokens") == file.path.npos);
}

TEST(show26_careers_hostile_folders_and_files)
{
    {
        place at; // a link where the career should be, and names that aren't careers
        fs::remove_all(at.saves / career);
        fs::create_directories(at.root / "elsewhere");
        const child link(fs::path(L"C:/Windows/System32/cmd.exe").make_preferred(), L"/c mklink /J " +
            quoted(fs::path(at.saves / career).make_preferred()) + L" " + quoted(fs::path(at.root / "elsewhere").make_preferred()));
        CHECK(link.wait() == 0);
        for (const auto* name : {"CARR", "CARR00000000000000fe", "CARR00000000000000ABC", "PLYA00000000000000AB"}) write(at.saves / name / "SAVE_000", "x");
        write(at.saves / "CARR00000000000000EE", "a file");
        CHECK(at.all().size() == 1 && !at.one().problem.empty() && !at.set(5).empty() && at.undo() == "failed" && fs::is_empty(at.root / "elsewhere"));
        fs::remove(at.saves / career);
    }
    {
        place at;
        write(at.saves / career / "TITLE", "Tab\there \xff\xfe \x01 " + std::string(3000, 'x'));
        const auto title = at.one().title;
        CHECK(title.starts_with("Tabhere \xef\xbf\xbd") && title.size() < 600 && title.find('\x01') == title.npos);
        write(at.saves / career / "TITLE", "");
        CHECK(at.one().title == "MADE TESTER" && at.tokens() == 300);
        write(at.saves / career / "TITLE", std::string(70'000, 'x'));
        CHECK(at.one().problem == "damaged");
        fs::remove(at.saves / career / "TITLE");
        fs::create_directories(at.saves / career / "TITLE");
        CHECK(at.one().problem == "damaged" && at.set(5) == "damaged");
        fs::remove(at.saves / career / "TITLE");
        write(at.saves / career / "TITLE", "t");
        fs::resize_file(at.saves / career / "SAVE_000", 200'000'000);
        CHECK(at.one().problem == "damaged");
        // Forty million zeros in forty thousand bytes.
        store_career(at.saves / career, std::string(40'000'000, '\0'));
        CHECK(at.one().problem == "unknown");
    }
    // Random damage inside the stream, with a list of tables that is accepted all the same.
    place at;
    const auto good = unpacked(at.saves / career);
    const auto layout = [](const std::string& data)
    {
        utils::cryptography::sha256::stream hash;
        for (auto from = data.find("[DESC]"); from != data.npos; from = data.find("[DESC]", from + 6))
        {
            const auto end = (std::min)(data.find("[DATA]", from), data.size());
            std::array<unsigned char, 8> offset{};
            for (unsigned i = 0; i < 8; ++i) offset[i] = static_cast<unsigned char>(std::uint64_t{from} >> (8 * i));
            hash.update(offset.data(), offset.size());
            hash.update(data.data() + from, end - from);
        }
        return hash.finish_hex();
    };
    CHECK(layout(good) == at.known.layout);
    std::mt19937 random(1227);
    unsigned accepted{}, refused{};
    for (unsigned i = 0; i < 400; ++i)
    {
        auto data = good;
        for (unsigned n = 1 + random() % 6; n; --n)
        {
            const auto where = random() % (data.size() - 4);
            if (random() % 2) data[where] = static_cast<char>(random());
            else for (unsigned b = 0; b < 4; ++b) data[where + b] = static_cast<char>(random() % 3 ? 0xff : random());
        }
        store_career(at.saves / career, data);
        at.known.layout = layout(data);
        ++(at.one().tokens ? accepted : refused);
    }
    CHECK(accepted > 25 && refused > 25);
}
