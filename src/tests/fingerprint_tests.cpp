#include "std_include.hpp"
#include "test.hpp"
#include "games/show23/fingerprint.hpp"
#include "mods/pack_order.hpp"
#include "show23/game_record.hpp"

#include <utils/cryptography.hpp>

#include <Windows.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <set>

namespace
{
    namespace fp = show23::fingerprint;
    namespace fs = std::filesystem;

    std::string sha(const std::string& bytes)
    {
        utils::cryptography::sha256::stream hash;
        hash.update(bytes.data(), bytes.size());
        return hash.finish_hex();
    }

    void put(const fs::path& path, const std::string& bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << bytes;
    }

    struct pack
    {
        std::string name;
        std::map<std::string, std::string> files; // relative path -> bytes (pack.json added when absent)
        bool enabled = true;
    };

    // Everything a Show 23 install's match data reads, small and synthetic.
    struct options
    {
        std::string executable = "Stand-in executable; not a game file.\n";
        std::string engine = "stand-in engine\n";
        std::string engine_listed;   // the engine bytes the manifest lists (default: engine)
        std::string release = "0.2.8";
        std::map<std::string, std::string> min_launcher{{"emulator", "0.2.0"}, {"server", "0.2.0"}, {"profile", "0.2.0"}};
        std::vector<pack> packs;
        bool load_order = true;
        std::optional<std::string> cards;  // items-mlb_card.json bytes
        std::string finished = "2026-11-25T10:00:00Z";
        std::optional<bool> unlock;
    };

    std::string manifest(const std::string& part, const std::string& version, const std::string& minimum,
                         const std::string& files)
    {
        std::string rules;
        for (const auto* other : {"launcher", "emulator", "server", "profile"})
            if (part != other) rules += std::format(R"({}"{}":"*")", rules.empty() ? "" : ",", other);
        return std::format(R"({{"schema":1,"part":"{}","version":"{}","channel":"stable","min_launcher":"{}","files":[{}],"compatibility":{{{}}}}})",
                           part, version, minimum, files, rules);
    }

    std::string file_entry(const std::string& path, const std::string& bytes)
    {
        return std::format(R"({{"path":"{}","size":{},"sha256":"{}"}})", path, bytes.size(), sha(bytes));
    }

    struct fixture
    {
        fs::path root, install, base;

        explicit fixture(const std::string& label, const options& o = {}, const std::string& base_name = "base")
        {
            static unsigned sequence{};
            root = fs::absolute("build") / std::format("fingerprint-{}-{}-{}-{}", label, GetCurrentProcessId(),
                GetTickCount64(), ++sequence);
            install = root / "install";
            base = root / base_name;
            put(base / "eboot.bin", o.executable);
            for (const auto* name : {"PS4", "CROSS", "FLUX", "FRONTEND"}) fs::create_directories(base / name);

            show23::game_record record{{base, "1.00", o.executable.size(), sha(o.executable), {}}, std::nullopt,
                "2026-11-20T12:00:00Z", false};
            put(install / "data/games/CUSA35521/game.json", show23::encode_game(record));
            put(install / "manifests/game-ready.txt", "CUSA35521\n");
            put(install / "manifests/runtime.txt", o.release + "\n");
            const auto runtime = install / "runtime" / o.release;
            const auto listed = o.engine_listed.empty() ? o.engine : o.engine_listed;
            put(runtime / "emulator/bb-probe.exe", o.engine);
            put(runtime / "server/olserver.py", "stand-in server\n");
            put(runtime / "tools/profile/defaults.txt", "stand-in profile\n");
            const auto manifests = install / "manifests" / o.release;
            put(manifests / "emulator.json", manifest("emulator", o.release, o.min_launcher.at("emulator"),
                file_entry("bb-probe.exe", listed)));
            put(manifests / "server.json", manifest("server", o.release, o.min_launcher.at("server"),
                file_entry("olserver.py", "stand-in server\n")));
            put(manifests / "profile.json", manifest("profile", o.release, o.min_launcher.at("profile"),
                file_entry("defaults.txt", "stand-in profile\n")));
            put(install / "manifests/server-state-version.txt", o.release + "\n");

            if (!o.packs.empty())
            {
                const auto mods = install / "data/mods";
                std::string order = "# Content pack order.\r\n";
                for (const auto& item : o.packs)
                {
                    auto files = item.files;
                    files.try_emplace("pack.json", R"({"name":")" + item.name + R"("})");
                    for (const auto& [path, bytes] : files) put(mods / item.name / path, bytes);
                    order += (item.enabled ? "+" : "-") + item.name + "\r\n";
                }
                if (o.load_order) put(mods / "load-order.txt", order);
            }
            if (o.cards)
            {
                const auto folder = install / "data/import-cache/2026-11-25";
                put(folder / "items-mlb_card.json", *o.cards);
                put(folder / "manifest.json", std::format(
                    R"({{"complete": true, "cards": 2, "date": "2026-11-25", "finished_utc": "{}", "pages": 1, "source": "fixture"}})",
                    o.finished));
            }
            if (o.unlock)
                put(install / "data/profiles/default/server/unlock-all-cards.json",
                    *o.unlock ? "{\"unlock_all_cards\":true}\n" : "{\"unlock_all_cards\":false}\n");
        }

        ~fixture()
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }
    };

    fp::capability_probe answers(const unsigned versus)
    {
        return [versus](const fs::path&, const std::string&) { return versus; };
    }

    fp::result read(const fixture& f, const unsigned versus = 1)
    {
        return fp::compute_leased(f.install, answers(versus));
    }

    const std::string card_list = R"([{"uuid":"0123456789abcdef0123456789abcdef"},{"uuid":"fedcba9876543210fedcba9876543210"}])";

    options full()
    {
        options o;
        o.packs = {{"Uniforms", {{"textures/home.dds", "home"}, {"textures/away.dds", "away"}}},
                   {"Stadium", {{"park/field.bin", "grass"}}}};
        o.cards = card_list;
        o.unlock = true;
        return o;
    }
}

TEST(fingerprint_reads_every_part_in_a_fixed_order)
{
    const fixture f("parts", full());
    const auto result = read(f);
    CHECK(result.problem.empty());
    std::vector<std::string> keys;
    for (const auto& part : result.parts) keys.push_back(part.key);
    CHECK((keys == std::vector<std::string>{"fingerprint", "title", "version", "executable", "engine", "server",
        "profile", "packs", "pack-1", "pack-2", "cards", "unlock-all-cards", "versus"}));
    CHECK(result.text == fp::canonical_text(result.parts));
    CHECK(result.digest == sha(result.text) && result.digest.size() == 64);
    CHECK(result.text.starts_with("fingerprint 1\ntitle CUSA35521\nversion 1.00\nexecutable " +
        sha("Stand-in executable; not a game file.\n") + " 38\n"));
    CHECK(result.text.ends_with("cards " + sha(card_list) + " 2\nunlock-all-cards true\nversus 1\n"));
    CHECK(result.versus == 1);
    const auto install = f.install.string(), root = f.root.string();
    for (const auto& part : result.parts)
    {
        CHECK(part.value.find(root) == std::string::npos && part.source.find(root) == std::string::npos);
        CHECK(part.value.find(':') == std::string::npos && part.source.find(':') == std::string::npos);
        CHECK(part.value.find(' ') == std::string::npos || part.key == "executable" || part.key == "engine" ||
            part.key == "server" || part.key == "profile" || part.key == "cards");
    }
    if (result.parts.size() != 13)
    {
        std::printf("    problem: %s, %zu parts\n", result.problem.c_str(), result.parts.size());
        CHECK(result.parts.size() == 13);
        return;
    }
    CHECK(result.parts[4].source ==R"(manifests\0.2.8\emulator.json)");
    CHECK(result.parts[8].source.starts_with(R"(data\mods\Uniforms, 3 files)"));
}

TEST(fingerprint_is_the_same_for_the_same_inputs_in_two_installs)
{
    auto second = full();
    second.finished = "2026-11-25T23:59:59Z"; // another import of the same card list
    const fixture a("same-a", full()), b("same-b", second, "Another base folder");
    const auto left = read(a), right = read(b);
    CHECK(left.problem.empty() && right.problem.empty());
    CHECK(left.text == right.text);
    CHECK(left.digest == right.digest);
    CHECK(a.install != b.install && a.base != b.base);

    // Without a load order the packs count as enabled in name order, as the Mods page reconciles them.
    auto listed = full();
    std::swap(listed.packs[0], listed.packs[1]);
    auto unlisted = full();
    unlisted.load_order = false;
    const fixture c("same-c", listed), d("same-d", unlisted);
    const auto by_name = read(c);
    CHECK(by_name.problem.empty() && by_name.digest != left.digest);
    CHECK(read(d).digest == by_name.digest);
}

TEST(fingerprint_changes_with_each_part)
{
    const fixture reference("reference", full());
    const auto expected = read(reference);
    CHECK(expected.problem.empty());
    std::set<std::string> digests{expected.digest};
    const auto differs = [&](const char* label, const options& changed, const unsigned versus = 1)
    {
        const fixture f(label, changed);
        const auto result = read(f, versus);
        const auto fresh = result.problem.empty() && digests.insert(result.digest).second;
        if (!fresh) std::printf("    digest did not change: %s (%s)\n", label, result.problem.c_str());
        CHECK(fresh);
    };

    auto o = full(); o.executable = "Another stand-in executable.\n"; differs("executable", o);
    o = full(); o.engine = o.engine_listed = "another engine\n"; differs("engine-files", o);
    o = full(); o.min_launcher["emulator"] = "0.2.1"; differs("engine-manifest", o);
    o = full(); o.release = "0.2.9"; differs("runtime-version", o);
    o = full(); o.min_launcher["server"] = "0.2.1"; differs("server", o);
    o = full(); o.min_launcher["profile"] = "0.2.1"; differs("profile", o);
    o = full(); o.packs.pop_back(); differs("pack-removed", o);
    o = full(); o.packs[0].enabled = false; differs("pack-disabled", o);
    o = full(); std::swap(o.packs[0], o.packs[1]); differs("pack-order", o);
    o = full(); o.packs[0].files["textures/home.dds"] = "HOME"; differs("pack-content", o);
    o = full(); o.packs[0].files["textures/extra.dds"] = ""; differs("pack-file-added", o);
    o = full(); o.packs[0].files.erase("textures/away.dds"); o.packs[0].files["textures/Away.dds"] = "away";
    differs("pack-file-renamed", o);
    o = full(); o.packs.push_back({"Third", {{"a.bin", "a"}}}); differs("pack-added", o);
    o = full(); o.cards.reset(); differs("cards-none", o);
    o = full(); o.cards = R"([{"uuid":"0123456789abcdef0123456789abcdef"},{"uuid":"00000000000000000000000000000000"}])";
    differs("cards-content", o);
    o = full(); o.unlock = false; differs("unlock-off", o);
    o = full(); o.unlock.reset(); // no setting file reads as off, the same as false
    {
        const fixture f("unlock-missing", o);
        const auto off = read(f);
        CHECK(off.problem.empty() && digests.contains(off.digest));
    }
    differs("versus-0", full(), 0);
    differs("versus-2", full(), 2);
    CHECK(digests.size() == 19);
}

TEST(fingerprint_names_the_part_it_could_not_read)
{
    const auto missing = fs::absolute("build") / std::format("fingerprint-none-{}", GetCurrentProcessId());
    CHECK(fp::compute_leased(missing, answers(1)).problem == "setup");
    CHECK(!fs::exists(missing));
    {
        const fixture f("no-runtime");
        put(f.install / "manifests/runtime.txt", "not a version\n");
        const auto result = read(f);
        CHECK(result.problem == "runtime" && result.digest.empty() && result.text.empty());
    }
    {
        auto o = options{};
        o.engine_listed = "the engine the manifest lists\n";
        const fixture f("engine-damaged", o);
        CHECK(read(f).problem == "runtime");
    }
    {
        const fixture f("server-manifest-missing");
        fs::remove(f.install / "manifests/0.2.8/server.json");
        CHECK(read(f).problem == "runtime");
    }
    {
        auto o = full();
        const fixture f("cards-missing", o);
        fs::remove(f.install / "data/import-cache/2026-11-25/items-mlb_card.json");
        CHECK(read(f).problem == "cards");
    }
    {
        const fixture f("plain");
        const auto result = read(f, 0);
        CHECK(result.problem.empty() && result.versus == 0);
        CHECK(result.text.find("packs 0\ncards none\nunlock-all-cards false\nversus 0\n") != std::string::npos);
    }
}

TEST(fingerprint_capability_comes_only_from_a_matching_engine)
{
    const fixture f("capability");
    std::vector<std::string> asked;
    const auto result = fp::compute_leased(f.install, [&](const fs::path& engine, const std::string& digest)
    {
        asked.push_back(engine.filename().string() + ' ' + digest);
        return 3u;
    });
    CHECK(result.problem.empty() && result.versus == 3);
    CHECK((asked == std::vector<std::string>{"bb-probe.exe " + sha("stand-in engine\n")}));
    // A file that is not a program answers no capability.
    CHECK(fp::query_capability(f.install / "runtime/0.2.8/emulator/bb-probe.exe", sha("stand-in engine\n")) == 0);
    // The capability alone, for the tile's Head-to-head button: the same engine check, no lease.
    asked.clear();
    CHECK(fp::engine_capability(f.install, [&](const fs::path& engine, const std::string& digest)
    {
        asked.push_back(engine.filename().string() + ' ' + digest);
        return 1u;
    }) == 1);
    CHECK((asked == std::vector<std::string>{"bb-probe.exe " + sha("stand-in engine\n")}));
    CHECK(fp::engine_capability(f.install / "missing", [](const fs::path&, const std::string&) { return 1u; }) == 0);
}

TEST(pack_order_reads_like_the_mods_page)
{
    const auto entries = pack_order::parse("\xEF\xBB\xBF# comment\r\n+Alpha\r\n-beta \r\nx\r\n+ALPHA\n-\n+Gamma\t\n");
    CHECK(entries.size() == 3);
    CHECK(entries[0].name == "beta" && !entries[0].enabled);
    CHECK(entries[1].name == "ALPHA" && entries[1].enabled);
    CHECK(entries[2].name == "Gamma" && entries[2].enabled);
    bool changed{};
    const auto order = pack_order::reconcile(entries, {"alpha", "Delta", "BETA"}, changed);
    CHECK(changed && order.size() == 3);
    CHECK(order[0].name == "beta" && !order[0].enabled && order[1].name == "ALPHA" && order[2].name == "Delta" && order[2].enabled);
    pack_order::reconcile(order, {"alpha", "Delta", "BETA"}, changed);
    CHECK(!changed);
}

TEST(fingerprint_pack_digest_covers_names_sizes_and_bytes)
{
    const fixture f("pack-digest", full());
    const auto folder = f.install / "data/mods/Uniforms";
    std::uint64_t files{};
    const auto digest = fp::pack_digest(folder, &files);
    CHECK(files == 3);
    const auto line = [](const std::string& path, const std::string& bytes)
    {
        return path + '\t' + std::to_string(bytes.size()) + '\t' + sha(bytes) + '\n';
    };
    CHECK(digest == sha(line("pack.json", R"({"name":"Uniforms"})") + line("textures/away.dds", "away") +
        line("textures/home.dds", "home")));
    CHECK(fp::pack_digest(f.install / "data/mods/Missing").empty());
}
