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
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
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

    // Three blocks as in a real career: a leftover for one player, the training with the tokens, and the players,
    // each with a small table of its own behind it.
    std::string build_career(const std::string& last = "TESTER", const std::vector<unsigned>& numbers = {0, 1, 2, 3, 4})
    {
        fields ratings;
        for (const auto* name : {"BAT_PRC_FLY_GB", "RANK", "CONTACT_LEFT", "CONTACT_RIGHT", "POWER_LEFT", "POWER_RIGHT", "BATTING_CLUTCH",
            "BUNTING_ABILITY", "DRG_BUNTING_ABLT", "PLATE_VISION", "PLATE_DISCIPLINE", "POTENTIAL", "DURABILITY", "SPEED", "BASE_STEALING",
            "BASERUNNING_AGG", "ARM_STRENGTH", "ARM_ACCURACY", "FIELDING_ABILITY", "REACTION_TIME", "REACTION_RIGHT", "REACTION_FORWARD",
            "REACTION_BACK", "BLOCKING", "HIT_ZONES", "STAMINA", "PITCHING_CLUTCH", "HITS_PER_BF", "HITS_PER_BF_RGHT", "HR_PER_BF",
            "K_PER_BF_LEFT", "K_PER_BF_RIGHT", "BB_PER_BF"}) ratings.emplace_back(name, std::string_view(name) == "HIT_ZONES" ? 12 : 1);
        const unsigned width = static_cast<unsigned>(ratings.size()) + 11, players = 5;
        std::string rows, profiles;
        for (unsigned number = 0; number < players; ++number)
            for (unsigned place = 0; place < width; ++place) rows += static_cast<char>((40 + number + place) % 100);
        for (unsigned row = 0; row < players; ++row)
            profiles += little(0, 2) + padded("MADE") + padded(row + 1 == players ? last : "SOMEBODY") + little(numbers[row], 2) +
                table("D_QUIRKS", 1, "\1\2\3\4");
        return "LE90" + std::string(4, '\0') +
            describe({{"D_PLAYER_ATTS", ratings}}) + table("D_PLAYER_ATTS", 1, rows.substr(rows.size() - width)) +
            describe({{"D_SPOTLIGHT", {}}, {"D_CR_TRNG_DATA", {{"LAST_BOOST_TYPE", 1}, {"SHOW_TOKENS", 2}, {"SHOW_POINTS", 2}}}}) +
            table("D_SPOTLIGHT", 1, "") + table("D_CR_TRNG_DATA", 1, little(7, 1) + little(300, 2) + little(33, 2)) +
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
        auto wrong_sum = packed;
        wrong_sum.back() ^= 1;
        return {
            {"good", of(packed)}, {"good-level-1", of(pack(good, 1))}, {"good-level-9", of(pack(good, 9))},
            {"good-0-tokens", tokens(0)}, {"good-40000-tokens", tokens(40000)},
            {"good-title-utf8", with(of(packed), "TITLE", "Made Tester, \xed\x8f\xac\xec\x88\x98, 2026" + std::string(1, '\0'))},
            {"good-other-player", of(pack(build_career("SOMEONE NEW")))},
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
            {"players-out-of-order", of(pack(build_career("TESTER", {0, 1, 2, 4, 3})))}, {"player-without-name", of(pack(build_career("")))},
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

    constexpr std::int64_t evening = 1'798'336'920; // 26 December 2026

    // A made-up run with one career, another save beside it, and the store of the copies.
    struct place
    {
        fs::path root = fs::temp_directory_path() / (L"sp-careers-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++count));
        fs::path home = root / L"launcher \u00e9", run = home / "run", saves = run / "_sd" / "savedata", work = home / "run.tokens",
            undone = home / "run.tokens-undo", store = root / "store";
        careers::format known = made_up();
        careers::probe probe;
        std::int64_t now = evening + 3600;
        static inline unsigned count{};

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

        careers::install install() const { return {run, store, "aaaa", "0.1.19"}; }
        std::string set(const unsigned tokens) { return careers::change(install(), career, tokens, ++now, known, probe); }
        std::string undo() { return careers::change(install(), career, std::nullopt, ++now, known, probe); }
        std::vector<careers::career> all() const { return careers::list(run, known).value_or(std::vector<careers::career>{}); }
        careers::career one() const
        {
            for (auto& value : all()) if (value.id == career) return value;
            return {};
        }
        unsigned tokens() const { return one().tokens.value_or(99'999); }

        // Nothing beside the run but the careers that are kept.
        bool tidy() const
        {
            return std::ranges::all_of(fs::directory_iterator(home), [&](const auto& entry) { return entry.path() == run || entry.path() == undone; });
        }
        // Where the careers from before are, with the token number each has.
        std::vector<unsigned> kept() const
        {
            std::vector<unsigned> result;
            std::error_code error;
            for (const auto& entry : fs::directory_iterator(undone / career, error))
            {
                CHECK(fs::exists(entry.path() / "old" / "TITLE") && !fs::exists(entry.path() / "new"));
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

    const std::vector<std::string> set_steps{"copied", "title-written", "packed-written", "read-back", "staged", "under-way", "old-out",
        "new-in", "over", "copied-again"};
    const std::vector<std::string> undo_steps{"copied", "title-written", "read-back", "staged", "under-way", "old-out", "new-in", "over",
        "copied-again"};
    bool stays(const std::string& step) { return step == "new-in" || step == "over" || step == "copied-again"; }
}

// --career-cases <folder>: writes the made-up careers there, for the feature checks.
// --career <made-up|real> <run> <store> <career> <tokens|undo|back|list|wait> [<step to end at>]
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
    const careers::probe probe{[&](const std::string_view step) { if (step == last) TerminateProcess(GetCurrentProcess(), 111); }, {}};
    if (action == "wait")
    {
        Sleep(30'000);
        return 0;
    }
    if (action == "back") return static_cast<int>(careers::bring_back(run, probe));
    if (action == "list")
    {
        const auto all = careers::list(run, known);
        if (!all) std::puts("playing");
        else for (const auto& value : *all)
            std::printf("%s | %s | saved %lld | tokens %d | %s | undo %lld\n", value.id.c_str(), value.title.c_str(),
                static_cast<long long>(value.saved), value.tokens ? static_cast<int>(*value.tokens) : -1, value.problem.c_str(),
                static_cast<long long>(value.undo.value_or(0)));
        return all ? 0 : 1;
    }
    const auto result = careers::change({run, args[4], "aaaa", "0.1.19"}, id,
        action == "undo" ? std::nullopt : std::optional(static_cast<unsigned>(std::stoul(action))), std::time(nullptr), known, probe);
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
            CHECK(shown.problem == problem && !shown.tokens && !shown.undo);
            if (shown.problem != problem) std::printf("    %s: %s\n", name.c_str(), shown.problem.c_str());
            CHECK(at.set(500) == problem && at.undo() == problem);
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
    CHECK(good == 7 && damaged == 17 && unknown == 4 && all_cases().size() == 28);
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
    CHECK(at.set(25'001) == "number" && careers::change(at.install(), "FRAN00000000000000CD", 5, 1, made_up()) == "failed");
    CHECK(careers::change(at.install(), "../" + career, 5, 1, made_up()) == "failed");
}

TEST(show26_careers_change_keeps_times_other_saves_and_a_copy)
{
    place at;
    const auto folder = at.saves / career;
    std::map<std::string, std::int64_t> times;
    for (const auto* name : {"", "TITLE", "META", "SAVE_000"}) times[name] = time_of(folder / name);
    CHECK(at.set(500).empty());
    for (const auto& [name, time] : times) CHECK(time_of(folder / name) == time);
    CHECK(everything(folder).size() == 3 && read(at.saves / "FRAN00000000000000CD" / "SAVE_000") == "another save");
    CHECK(at.one().saved == evening && at.one().undo == evening && at.kept() == std::vector<unsigned>{300});
    // Nothing of ours where the game looks for saves, and nothing in the run.
    for (const auto& [name, bytes] : everything(at.run)) CHECK(name.find("tokens") == name.npos && name.find("change") == name.npos);

    // One copy from before the change, one from after, both as closed normally.
    const auto copies = progress::copies(at.store);
    CHECK(copies.size() == 2 && std::ranges::all_of(copies, &progress::copy::good));
    const auto of = [&](const progress::copy& value)
    {
        return std::ranges::find(value.files, "_sd/savedata/" + career + "/SAVE_000", &progress::file::path)->sha256;
    };
    CHECK(of(copies[0]) == sha256(read(folder / "SAVE_000")) && of(copies[1]) == sha256(all_cases().at("good").at("SAVE_000")));
    CHECK(progress::keep(at.store, at.run, "aaaa", "0.1.19", progress::ending::crashed, ++at.now) == progress::kept::unchanged);

    // The same number again changes nothing and leaves the way back alone.
    const auto before = everything(at.home);
    CHECK(at.set(500).empty() && everything(at.home) == before);
}

TEST(show26_careers_need_a_copy_first)
{
    place at;
    const auto before = everything(at.saves);
    write(at.root / "file", "x");
    auto install = at.install();
    install.store = at.root / "file"; // no copy can be made there
    CHECK(careers::change(install, career, 500, ++at.now, at.known) == "failed" && everything(at.saves) == before && at.tidy());
    write(at.run / "_sd_backup_tmp" / "x", "half a save");
    CHECK(at.set(500) == "failed" && everything(at.saves) == before && at.tidy());
}

TEST(show26_careers_undo_goes_back_once)
{
    place at;
    const auto original = everything(at.saves / career);
    const auto folder_time = time_of(at.saves / career);
    CHECK(at.undo() == "failed" && !at.one().undo);
    CHECK(at.set(500).empty() && at.set(800).empty() && at.kept() == (std::vector<unsigned>{300, 500}));
    CHECK(at.undo().empty() && at.tokens() == 500);
    CHECK(!at.one().undo && at.undo() == "failed" && at.tokens() == 500); // an Undo isn't undone again
    CHECK(at.kept() == (std::vector<unsigned>{300, 500, 800}));           // but nothing is thrown away
    at.put("good");
    CHECK(at.set(500).empty());
    // More games: the game has written the career again, later, with other contents.
    at.put("good-0-tokens", evening + 7200);
    CHECK(at.one().saved == evening + 7200 && at.one().undo == evening);
    CHECK(at.undo().empty() && everything(at.saves / career) == original && time_of(at.saves / career) == folder_time);
    CHECK(at.kept().back() == 0 && at.tidy());
}

TEST(show26_careers_undo_refuses_another_career_in_the_same_place)
{
    place at;
    CHECK(at.set(500).empty());
    at.put("good-other-player");
    const auto before = everything(at.saves);
    CHECK(at.undo() == "another" && everything(at.saves) == before && at.kept() == std::vector<unsigned>{300});
    at.put("good");
    write(at.undone / career / "000001" / "old" / "SAVE_000", "broken");
    CHECK(at.undo() == "damaged" && at.tokens() == 300);
}

TEST(show26_careers_nothing_happens_while_the_game_is_open)
{
    place at;
    CHECK(at.set(500).empty());
    const auto before = everything(at.saves);
    const auto refused = [&]
    {
        return !careers::list(at.run, at.known) && at.set(600) == "playing" && at.undo() == "playing" && everything(at.saves) == before && at.tidy();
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
}

TEST(show26_careers_without_room_or_with_a_held_file_stay_as_they_are)
{
    place at;
    const auto before = everything(at.saves);
    at.probe.free = 1024;
    CHECK(at.set(500) == "space" && everything(at.saves) == before && at.tidy() && !fs::exists(at.undone));
    at.probe.free = {};
    for (const std::string step : {"staged", "under-way", "old-out"})
    {
        // Another program opens a file right then and doesn't let go.
        show23::input_paths::handle other;
        at.probe.step = [&](const std::string_view now)
        {
            const auto file = (step == "old-out" ? at.work / career / "new" : at.saves / career) / "SAVE_000";
            if (now == step) other = show23::input_paths::handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        };
        CHECK(at.set(500) == "failed" && other && everything(at.saves) == before);
        other = {};
        at.probe.step = {};
        CHECK(careers::bring_back(at.run) != careers::ended::failed && everything(at.saves) == before && at.tidy());
    }
    // Only for a moment: that is waited for.
    std::jthread letting_go;
    at.probe.step = [&](const std::string_view now)
    {
        if (now != "under-way") return;
        const auto other = CreateFileW((at.saves / career / "META").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        letting_go = std::jthread([other] { Sleep(300); CloseHandle(other); });
    };
    CHECK(at.set(500).empty() && at.tokens() == 500 && at.tidy());
}

TEST(show26_careers_that_change_meanwhile_are_left_alone)
{
    for (const std::string step : {"copied", "read-back"})
    {
        place at;
        at.probe.step = [&](const std::string_view now) { if (now == step) at.put("good-0-tokens"); };
        CHECK(at.set(500) == "failed" && at.tokens() == 0 && at.tidy() && !fs::exists(at.undone));
    }
    place at; // what was written isn't what is read back: noticed before the career in the game's folder is touched
    bool staged{};
    at.probe.step = [&](const std::string_view now)
    {
        staged |= now == "staged";
        if (now != "packed-written") return;
        for (const auto& entry : fs::directory_iterator(at.home))
            if (entry.path().filename().native().starts_with(L"run.tokens-"))
            {
                auto bytes = read(entry.path() / career / "new" / "SAVE_000");
                bytes[bytes.size() / 2] ^= 1;
                write(entry.path() / career / "new" / "SAVE_000", bytes);
            }
    };
    CHECK(at.set(500) == "failed" && !staged && at.tokens() == 300 && at.tidy() && !fs::exists(at.undone));
}

// The process ends hard at every step, and again at every step of putting things back.
TEST(show26_careers_survive_a_cut_at_every_step)
{
    for (const bool undo : {false, true})
        for (const auto& step : undo ? undo_steps : set_steps)
            for (const std::string again : {"", "back-before", "back-moved", "back-put-away", "back-over"})
            {
                const bool between = step == "old-out", under_way = step == "under-way" || between || step == "new-in";
                if (!under_way && !again.empty()) continue; // nothing to put back
                place at;
                if (undo) CHECK(at.set(500).empty());
                const auto old = everything(at.saves / career);
                CHECK(cut(at, undo ? L"undo" : L"900", step) == 111);
                CHECK(careers::under_way(at.run) == under_way && fs::exists(at.saves / career) != between);
                if (under_way)
                {
                    // Nothing records or fills the gap meanwhile.
                    CHECK(progress::keep(at.store, at.run, "aaaa", "0.1.19", progress::ending::closed, ++at.now) == progress::kept::busy);
                    CHECK(progress::put_back(at.store, at.run, progress::copies(at.store).front().id, "0.1.19") == "failed");
                }
                if (!again.empty()) cut(at, L"back", again);
                const auto ended = careers::bring_back(at.run);
                CHECK(ended != careers::ended::failed && !careers::under_way(at.run) && at.tidy());
                if (again.empty()) CHECK((ended == careers::ended::taken_back) == (step == "under-way" || between));
                if (stays(step))
                {
                    CHECK(at.tokens() == (undo ? 300u : 900u) && at.kept() == (undo ? std::vector<unsigned>{300, 500} : std::vector<unsigned>{300}));
                    CHECK(at.one().undo.has_value() == !undo);
                }
                else CHECK(everything(at.saves / career) == old && at.kept() == (undo ? std::vector<unsigned>{300} : std::vector<unsigned>{}));
                CHECK(at.set(77).empty() && at.tokens() == 77 && at.undo().empty() && at.tidy());
            }
}

TEST(show26_careers_ended_at_random_moments_are_always_whole)
{
    place at;
    std::mt19937 random(26);
    unsigned ended_hard{};
    for (unsigned i = 0; i < 60; ++i)
    {
        {
            const child process(own_program(), L"--career made-up " + quoted(at.run) + L" " + quoted(at.store) + L" " +
                fs::path(career).wstring() + L" " + std::to_wstring(1000 + i));
            if (WaitForSingleObject(process.info.hProcess, 20 + random() % 120) == WAIT_TIMEOUT) ++ended_hard;
        }
        CHECK(careers::bring_back(at.run) != careers::ended::failed);
        const auto now = at.tokens();
        CHECK((now == 300 || (now >= 1000 && now <= 1000 + i)) && at.tidy());
    }
    CHECK(ended_hard > 5);
}

TEST(show26_careers_from_the_game_stay_when_it_was_started_in_between)
{
    {
        place at; // cut between the two renames, then the save keeper has brought an older version back
        CHECK(cut(at, L"900", "old-out") == 111);
        at.put("good-0-tokens", evening - 86400);
        CHECK(careers::bring_back(at.run) == careers::ended::nothing && at.tokens() == 0 && at.tidy());
        CHECK(at.one().undo == evening && at.undo().empty() && at.tokens() == 300);
    }
    {
        place at; // the same during an Undo: the newest career is offered all the same
        CHECK(at.set(500).empty() && cut(at, L"undo", "old-out") == 111);
        at.put("good-0-tokens", evening - 86400);
        CHECK(careers::bring_back(at.run) == careers::ended::nothing && at.one().undo && at.undo().empty() && at.tokens() == 500);
    }
    {
        place at; // the player has deleted the career in the game: it doesn't come back, but ours is kept
        CHECK(cut(at, L"900", "new-in") == 111);
        fs::remove_all(at.saves / career);
        CHECK(careers::bring_back(at.run) == careers::ended::nothing && !fs::exists(at.saves / career) && at.kept() == std::vector<unsigned>{300});
    }
    {
        place at; // cut before anything was touched, and the career is gone: the changed one is kept
        CHECK(cut(at, L"900", "under-way") == 111);
        fs::remove_all(at.saves / career);
        CHECK(careers::bring_back(at.run) == careers::ended::nothing && !fs::exists(at.saves / career) && at.kept() == std::vector<unsigned>{900});
    }
    {
        place at; // the whole run was deleted: a new Set up isn't in the way, and the career is kept
        CHECK(cut(at, L"900", "old-out") == 111);
        fs::remove_all(at.run);
        CHECK(careers::bring_back(at.run) == careers::ended::nothing && at.kept() == std::vector<unsigned>{300} && !fs::exists(at.work));
    }
    place at; // not possible while the game is open: everything waits
    CHECK(cut(at, L"900", "old-out") == 111);
    {
        const show26::byte_lock lock(show26::run_lock(at.run));
        CHECK(careers::bring_back(at.run) == careers::ended::failed && fs::exists(at.work / career / "old" / "SAVE_000"));
    }
    {
        const show23::input_paths::handle other(CreateFileW((at.work / career / "old" / "SAVE_000").c_str(), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(careers::bring_back(at.run) == careers::ended::failed && fs::exists(at.work / career / "old" / "SAVE_000"));
    }
    CHECK(careers::bring_back(at.run) == careers::ended::taken_back && at.tokens() == 300);
}

TEST(show26_careers_two_launchers_at_once)
{
    place at;
    for (unsigned i = 0; i < 8; ++i)
    {
        const auto action = [&](const unsigned tokens)
        {
            return L"--career made-up " + quoted(at.run) + L" " + quoted(at.store) + L" " + fs::path(career).wstring() + L" " + std::to_wstring(tokens);
        };
        const child one(own_program(), action(100 + i)), two(own_program(), action(200 + i));
        const auto first = one.wait(), second = two.wait();
        CHECK((first == 0 || second == 0) && first < 3 && second < 3);
        CHECK((at.tokens() == 100 + i && first == 0) || (at.tokens() == 200 + i && second == 0));
        CHECK(at.tidy());
    }
}

TEST(show26_careers_and_the_rest_of_the_launcher)
{
    place at;
    const auto id = "CARR00000000000000CD";
    at.put("good-title-utf8", evening + 60, id); // a second career, newer
    CHECK(at.all().size() == 2 && at.all()[0].id == id && at.all()[1].id == career);
    CHECK(at.set(500).empty() && at.all()[0].tokens == 300u && at.all()[1].tokens == 500u && !at.all()[0].undo);

    // Leftovers of our own go, a player's own folder and one with a career in it stay.
    const auto mine = at.home / "run.tokens-0123456789abcdef", safe = at.home / "run.tokens-0123456789abcdee", other = at.home / "run.tokens-backup";
    write(mine / career / "new" / "SAVE_000", "half");
    write(safe / career / "old" / "SAVE_000", "a career");
    write(other / "notes.txt", "the player's own");
    CHECK(careers::bring_back(at.run) == careers::ended::nothing && !fs::exists(mine) && fs::exists(safe / career / "old" / "SAVE_000") && fs::exists(other / "notes.txt"));
    fs::remove_all(safe);
    fs::remove_all(other);

    // Set up again without progress, Put it back: the changed careers are in the copy, and Undo still works.
    const auto changed = everything(at.saves);
    fs::remove_all(at.run);
    write(at.run / "preview26.json", "{}");
    CHECK(at.all().empty() && !progress::has_progress(at.run));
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
        CHECK(at.all().size() == 1 && !at.one().problem.empty() && !at.set(5).empty() && fs::is_empty(at.root / "elsewhere"));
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
    for (unsigned i = 0; i < 1500; ++i)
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
    CHECK(accepted > 100 && refused > 100);
}
