#include "std_include.hpp"
#include "test.hpp"

#include "updater/release_index.hpp"
#include "updater/test_kit.hpp"
#include "updater/release_resolver.hpp"

#include <array>
#include <map>

#include <tomcrypt.h>
#include <utils/finally.hpp>

// The signed release index (docs/release-index.md) against synthetic indexes signed with test keys
// made here, and an in-memory index host and GitHub.
namespace
{
    using release_channel::channel;
    using release_resolver::http_answer;

    constexpr auto repo = "example-owner/example-sets";
    constexpr auto index_url = "https://index.example/releases/v1/example-sets.json";
    constexpr auto now_text = "2026-12-09T00:00:00Z";

    struct test_key
    {
        std::array<unsigned char, 32> seed{};
        release_index::public_key pub{};
    };

    test_key make_key(const unsigned char fill)
    {
        register_hash(&sha512_desc);
        test_key key;
        key.seed.fill(fill);
        curve25519_key imported{};
        // Runs during static initialisation: no CHECK here (sign() checks the same import).
        if (ed25519_import_raw(key.seed.data(), 32, PK_PRIVATE, &imported) == CRYPT_OK) std::copy_n(imported.pub, 32, key.pub.begin());
        return key;
    }

    const test_key current = make_key(1);
    const test_key next = make_key(2);
    const test_key stranger = make_key(3);

    std::string base64(const unsigned char* data, const std::size_t size)
    {
        std::string text(size * 2 + 8, '\0');
        unsigned long length = static_cast<unsigned long>(text.size());
        CHECK(base64_encode(data, static_cast<unsigned long>(size), text.data(), &length) == CRYPT_OK);
        text.resize(length);
        return text;
    }

    std::string sign(const test_key& key, const std::string_view body)
    {
        curve25519_key imported{};
        CHECK(ed25519_import_raw(key.seed.data(), 32, PK_PRIVATE, &imported) == CRYPT_OK);
        std::array<unsigned char, 64> signature{};
        unsigned long length = 64;
        static const unsigned char empty = 0;
        CHECK(ed25519_sign(body.empty() ? &empty : reinterpret_cast<const unsigned char*>(body.data()),
                           static_cast<unsigned long>(body.size()), signature.data(), &length, &imported) == CRYPT_OK);
        return base64(signature.data(), signature.size()) + "\n";
    }

    TEST(test_kit_separates_signatures_and_checks_signed_description)
    {
        const std::string body = R"({"schema":1,"kind":"show-pc-test-kit","game":"show23","version":"0.2.9-0.test.1","base":"0.2.8","title":"Fixture test","created":"2026-12-09T00:00:00Z","set":{"size":123,"sha256":")" +
            std::string(64, 'a') + "\"}}";
        const std::array<release_index::public_key, 1> public_keys{current.pub};
        const auto kit_signature = sign(current, std::string(test_kit::domain) + body);
        const auto result = test_kit::verify(body, kit_signature, public_keys);
        CHECK(result && result->base == "0.2.8" && result->title == "Fixture test");
        CHECK(!release_index::verify(body, kit_signature, public_keys));
        CHECK(!test_kit::verify(body, sign(current, body), public_keys));
        CHECK(!test_kit::verify(body, sign(stranger, std::string(test_kit::domain) + body), public_keys));
        CHECK(!test_kit::verify(body + "\n", kit_signature, public_keys));
        CHECK(!test_kit::verify(body, "", public_keys));

        for (const auto& [from, to] : std::array{
            std::pair{"show23", "show26"}, std::pair{"0.2.8", "0.2.7"},
            std::pair{"Fixture test", "\\u0000"}, std::pair{"\"size\":123", "\"size\":123,\"size\":123"},
            std::pair{"\"size\":123", "\"size\":999999999"}})
        {
            auto invalid = body;
            invalid.replace(invalid.find(from), std::strlen(from), to);
            CHECK(!test_kit::verify(invalid, sign(current, std::string(test_kit::domain) + invalid), public_keys));
        }
    }

    TEST(test_kit_refuses_unsafe_or_unsigned_outer_archives)
    {
        namespace fs = std::filesystem;
        const auto folder = fs::temp_directory_path() / ("kit-test-" + std::to_string(GetCurrentProcessId()) +
            "-" + std::to_string(GetTickCount64()));
        fs::create_directory(folder);
        const auto clean = utils::finally([&] { fs::remove_all(folder); });
        const auto check = [&](const char* name, const std::array<const char*, 6>& entries, const char* error)
        {
            const auto path = folder / name;
            mz_zip_archive writer{};
            std::FILE* file{};
            CHECK(_wfopen_s(&file, path.c_str(), L"wb") == 0);
            if (!file) return;
            CHECK(mz_zip_writer_init_cfile(&writer, file, 0));
            for (const auto* entry : entries)
                CHECK(mz_zip_writer_add_mem(&writer, entry, "fixture", 7, MZ_NO_COMPRESSION));
            CHECK(mz_zip_writer_finalize_archive(&writer));
            CHECK(mz_zip_writer_end(&writer));
            std::fclose(file);

            test_kit::package package;
            CHECK(package.open(path, "show23", "1.9.15") == test_kit::package::kind::refused);
            CHECK(package.error.find(error) != package.error.npos);
            CHECK(fs::is_regular_file(path));
        };
        check("unsafe.zip", {"kit.json", "kit.json.sig", "set.json", "a.zip", "b.zip", "../fixture.zip"}, "file list");
        check("duplicate.zip", {"kit.json", "kit.json.sig", "set.json", "a.zip", "A.zip", "c.zip"}, "file list");
        check("bad-signature.zip", {"kit.json", "kit.json.sig", "set.json", "a.zip", "b.zip", "c.zip"}, "signature");
        check("unsigned.zip", {"kit.json", "set.json", "a.zip", "b.zip", "c.zip", "extra.zip"}, "file list");
    }

    TEST(test_kit_versions_follow_only_their_base)
    {
        CHECK(test_kit::version_for("0.1.8-beta.9.test.1", "0.1.8-beta.9"));
        CHECK(test_kit::version_for("0.1.7-0.test.1", "0.1.6"));
        CHECK(!test_kit::version_for("0.1.7-0.test.01", "0.1.6"));
        CHECK(!test_kit::version_for("0.1.7-0.test.0", "0.1.6"));
        CHECK(!test_kit::version_for("0.1.8-beta.9.test.1", "0.1.8-beta.10"));
        CHECK(!test_kit::version_for("0.1.7-1.test.1", "0.1.6"));
        CHECK(!test_kit::version_for("0.1.7-0.test.1", "0.1.7"));
        CHECK(release_channel::compare("0.1.8-beta.9.test.1", "0.1.8-beta.10") < 0);
        CHECK(release_channel::compare("0.1.7-0.test.1", "0.1.7-beta.1") < 0);
    }

    std::string asset(const std::string& tag, const std::string& name, const std::string& owner = repo)
    {
        return std::format(R"({{"name":"{}","size":10,"sha256":"{}","url":"https://github.com/{}/releases/download/{}/{}"}})",
                           name, std::string(64, 'a'), owner, tag, name);
    }

    std::string release(const std::string& tag, const std::string& version, const bool prerelease,
                        const std::vector<std::string>& assets = {})
    {
        std::string files;
        for (const auto& name : assets) files += (files.empty() ? "" : ",") + asset(tag, name);
        return std::format(R"({{"tag":"{}","version":"{}","prerelease":{},"draft":false,"published":"2026-12-01T10:00:00Z","assets":[{}]}})",
                           tag, version, prerelease ? "true" : "false", files);
    }

    std::string index(const std::vector<std::string>& releases, const std::uint64_t sequence = 7, const std::string& owner = repo,
                      const std::string& generated = "2026-12-08T00:00:00Z", const std::string& expires = "2026-12-22T00:00:00Z")
    {
        std::string list;
        for (const auto& entry : releases) list += (list.empty() ? "" : ",") + entry;
        return std::format(R"({{"schema":1,"repo":"{}","sequence":{},"generated":"{}","expires":"{}","releases":[{}]}})",
                           owner, sequence, generated, expires, list);
    }

    // Three set releases and an engine release, as a game repository has them.
    std::string sets_index(const std::uint64_t sequence = 7)
    {
        return index({release("set-v0.2.11-beta.1", "0.2.11-beta.1", true, {"set.json"}),
                      release("set-v0.2.10", "0.2.10", false, {"set.json", "SHA256SUMS.txt"}),
                      release("v0.3.0", "0.3.0", false, {"set.json"}),
                      release("set-v0.2.9", "0.2.9", false, {"set.json"})}, sequence);
    }

    // The same releases as GitHub's API lists them.
    std::string sets_feed()
    {
        const auto entry = [](const std::string& tag, const bool prerelease, const std::vector<std::string>& names)
        {
            std::string files;
            for (const auto& name : names)
                files += std::format(R"({}{{"name":"{}","size":10,"browser_download_url":"https://github.com/{}/releases/download/{}/{}"}})",
                                     files.empty() ? "" : ",", name, repo, tag, name);
            return std::format(R"({{"tag_name":"{}","draft":false,"prerelease":{},"assets":[{}]}})", tag, prerelease ? "true" : "false", files);
        };
        return "[" + entry("set-v0.2.11-beta.1", true, {"set.json"}) + "," + entry("set-v0.2.10", false, {"set.json", "SHA256SUMS.txt"}) +
            "," + entry("v0.3.0", false, {"set.json"}) + "," + entry("set-v0.2.9", false, {"set.json"}) + "]";
    }

    http_answer ok(const std::string& body)
    {
        return {true, {}, 200, body};
    }

    struct fake
    {
        std::map<std::string, http_answer> answers; // GitHub and the index host, by URL
        std::map<std::string, std::string> properties;
        std::vector<std::string> asked, notes;
        std::int64_t now = *release_index::parse_utc(now_text);
        std::vector<release_index::public_key> keys{current.pub, next.pub};
        std::unique_ptr<release_index::seen_sequences> seen = new_run();

        // As after a restart: only the properties are left.
        std::unique_ptr<release_index::seen_sequences> new_run()
        {
            return std::make_unique<release_index::seen_sequences>(release_index::seen_sequences::settings{
                [this](const std::string& key) -> std::optional<std::string>
                {
                    const auto it = this->properties.find(key);
                    return it == this->properties.end() ? std::nullopt : std::optional(it->second);
                },
                [this](const std::string& key, const std::uint64_t value) { this->properties[key] = std::to_string(value); },
                {}, {},
            });
        }

        void publish(const std::string& body, const std::string& signature)
        {
            this->answers[index_url] = ok(body);
            this->answers[std::string(index_url) + ".sig"] = ok(signature);
        }

        void api_list(const http_answer& answer, const std::string& owner = repo)
        {
            this->answers["https://api.github.com/repos/" + owner + "/releases?per_page=30"] = answer;
        }

        bool asked_api() const
        {
            return std::ranges::any_of(this->asked, [](const std::string& url) { return url.starts_with("https://api.github.com/"); });
        }

        std::string last_note() const
        {
            return this->notes.empty() ? std::string{} : this->notes.back();
        }

        release_resolver::io io()
        {
            release_resolver::io io{};
            const auto answer = [this](const std::string& url)
            {
                this->asked.push_back(url);
                const auto it = this->answers.find(url);
                return it == this->answers.end() ? http_answer{false, "no connection", 0, {}} : it->second;
            };
            io.get = answer;
            io.index_get = answer;
            io.load = [this](const std::string& key) -> std::optional<std::string>
            {
                const auto it = this->properties.find(key);
                return it == this->properties.end() ? std::nullopt : std::optional(it->second);
            };
            io.store = [this](const std::string& key, const std::string& value) { this->properties[key] = value; };
            io.now = [] { return std::chrono::steady_clock::time_point{}; };
            io.api_base = [] { return std::string("https://api.github.com"); };
            io.index_base = [] { return std::string("https://index.example/releases/v1"); };
            io.wall_clock = [this] { return this->now; };
            io.keys = [this] { return this->keys; };
            io.allowed = [](const std::string_view url, const std::string_view owner)
            {
                return release_channel::is_download_url(url, owner, "https://github.com");
            };
            io.note = [this](const std::string& line) { this->notes.push_back(line); };
            io.seen = this->seen.get();
            return io;
        }

        // What resolve_set does: the index first, else GitHub's list.
        release_channel::outcome resolve_set(const channel selected)
        {
            const auto value = this->io();
            if (const auto listed = release_resolver::index_releases(value, repo, "set-"))
                return release_resolver::select_from_list(*listed, selected, {"set.json"});
            return release_resolver::select_from_feed(value.get("https://api.github.com/repos/" + std::string(repo) + "/releases?per_page=30"),
                                                      selected, {"set.json"}, "set-");
        }
    };

    const std::string sequence_key = release_index::sequence_key(repo);
}

TEST(release_index_verifies_an_rfc_8032_signature)
{
    // RFC 8032 section 7.1, TEST 2: the one-byte message 0x72.
    const release_index::public_key key{0x3d, 0x40, 0x17, 0xc3, 0xe8, 0x43, 0x89, 0x5a, 0x92, 0xb7, 0x0a, 0xa7, 0x4d, 0x1b, 0x7e, 0xbc,
                                        0x9c, 0x98, 0x2c, 0xcf, 0x2e, 0xc4, 0x96, 0x8c, 0xc0, 0xcd, 0x55, 0xf1, 0x2a, 0xf4, 0x66, 0x0c};
    const unsigned char raw[64]{0x92, 0xa0, 0x09, 0xa9, 0xf0, 0xd4, 0xca, 0xb8, 0x72, 0x0e, 0x82, 0x0b, 0x5f, 0x64, 0x25, 0x40,
                                0xa2, 0xb2, 0x7b, 0x54, 0x16, 0x50, 0x3f, 0x8f, 0xb3, 0x76, 0x22, 0x23, 0xeb, 0xdb, 0x69, 0xda,
                                0x08, 0x5a, 0xc1, 0xe4, 0x3e, 0x15, 0x99, 0x6e, 0x45, 0x8f, 0x36, 0x13, 0xd0, 0xf1, 0x1d, 0x8c,
                                0x38, 0x7b, 0x2e, 0xae, 0xb4, 0x30, 0x2a, 0xee, 0xb0, 0x0d, 0x29, 0x16, 0x12, 0xbb, 0x0c, 0x00};
    const auto signature = base64(raw, sizeof(raw));
    const std::array<release_index::public_key, 1> keys{key};
    CHECK(release_index::verify("r", signature, keys));
    CHECK(release_index::verify("r", signature + "\r\n", keys));
    CHECK(!release_index::verify("s", signature, keys));
    CHECK(!release_index::verify("r", " " + signature, keys));
    CHECK(!release_index::verify("r", signature.substr(4), keys));
    CHECK(!release_index::verify("r", "not base64 at all", keys));
    const std::array<release_index::public_key, 1> other{current.pub};
    CHECK(!release_index::verify("r", signature, other));
}

TEST(release_index_good_index_lists_the_releases_without_asking_github)
{
    fake host;
    const auto body = sets_index();
    host.publish(body, sign(current, body));
    const auto beta = host.resolve_set(channel::beta);
    CHECK(beta.chosen && beta.chosen->version == "0.2.11-beta.1" && beta.chosen->tag == "set-v0.2.11-beta.1");
    CHECK(beta.chosen->find("set.json") && beta.chosen->find("set.json")->url ==
          "https://github.com/example-owner/example-sets/releases/download/set-v0.2.11-beta.1/set.json");
    CHECK(beta.chosen->page == "https://github.com/example-owner/example-sets/releases/tag/set-v0.2.11-beta.1");
    CHECK(beta.chosen->find("set.json") && beta.chosen->find("set.json")->sha256.size() == 64);
    const auto stable = host.resolve_set(channel::stable);
    CHECK(stable.chosen && stable.chosen->version == "0.2.10" && stable.error.empty());
    CHECK(!host.asked_api());
    CHECK(host.properties[sequence_key] == "7");
    CHECK(host.last_note() == "release index: example-owner/example-sets: used, sequence 7, 4 releases");
}

TEST(release_index_refusals_fall_back_to_github)
{
    const auto refused = [](fake& host, const std::string& why)
    {
        host.api_list(ok(sets_feed()));
        const auto found = host.resolve_set(channel::stable);
        CHECK(found.chosen && found.chosen->version == "0.2.10");
        CHECK(host.asked_api());
        CHECK(host.last_note().find("not used, " + why) != std::string::npos);
        CHECK(host.last_note().ends_with("; asking GitHub"));
        return found;
    };
    const auto body = sets_index();

    fake unsigned_by_us;
    unsigned_by_us.publish(body, sign(stranger, body));
    refused(unsigned_by_us, "the signature does not verify");
    CHECK(!unsigned_by_us.properties.contains(sequence_key));

    fake tampered;
    auto changed = body;
    changed.replace(changed.find("0.2.10"), 6, "0.2.12");
    tampered.publish(changed, sign(current, body));
    refused(tampered, "the signature does not verify");

    fake garbled_signature;
    garbled_signature.publish(body, "AAAA\n");
    refused(garbled_signature, "the signature does not verify");

    fake other_repo;
    const auto theirs = index({release("set-v0.2.10", "0.2.10", false, {"set.json"})}, 7, "example-owner/other-sets");
    other_repo.publish(theirs, sign(current, theirs));
    refused(other_repo, "it is for another repository");

    fake expired;
    expired.now = *release_index::parse_utc("2026-12-22T00:00:00Z");
    expired.publish(body, sign(current, body));
    refused(expired, "it has expired");

    fake too_long;
    const auto forever = index({release("set-v0.2.10", "0.2.10", false, {"set.json"})}, 7, repo, "2026-12-08T00:00:00Z", "2027-01-09T00:00:01Z");
    too_long.publish(forever, sign(current, forever));
    refused(too_long, "not a valid index");

    fake bad_json;
    const auto garbage = std::string("{\"schema\":1,");
    bad_json.publish(garbage, sign(current, garbage));
    refused(bad_json, "not a valid index: The index is not valid JSON.");

    fake oversize;
    auto large = sets_index();
    large.insert(1, std::string(release_index::max_index_bytes, ' '));
    oversize.publish(large, sign(current, large));
    refused(oversize, "larger than allowed");

    fake unreachable;
    refused(unreachable, "the index is unreachable (no connection)");

    fake missing;
    missing.answers[index_url] = {true, {}, 404, "Not Found"};
    refused(missing, "the index is HTTP 404");

    fake no_signature;
    no_signature.answers[index_url] = ok(body);
    refused(no_signature, "the signature is unreachable");

    // Both fail: the API's own error, as before the index.
    fake both;
    both.publish(body, sign(stranger, body));
    both.api_list({true, {}, 403, "{\"message\":\"API rate limit exceeded\"}"});
    const auto found = both.resolve_set(channel::stable);
    CHECK(!found.chosen && found.error.find("limit") != std::string::npos);
}

TEST(release_index_accepts_the_next_key)
{
    fake host;
    const auto body = sets_index();
    host.publish(body, sign(next, body));
    CHECK(host.resolve_set(channel::stable).chosen->version == "0.2.10");
    CHECK(!host.asked_api());

    // Without that key compiled in, the same index is refused.
    fake old_launcher;
    old_launcher.keys = {current.pub};
    old_launcher.publish(body, sign(next, body));
    old_launcher.api_list(ok(sets_feed()));
    CHECK(old_launcher.resolve_set(channel::stable).chosen->version == "0.2.10");
    CHECK(old_launcher.asked_api());
}

TEST(release_index_sequence_never_goes_back)
{
    fake host;
    host.api_list(ok(sets_feed()));
    const auto serve = [&](const std::uint64_t sequence)
    {
        const auto body = sets_index(sequence);
        host.publish(body, sign(current, body));
        host.asked.clear();
        return host.resolve_set(channel::stable);
    };
    CHECK(serve(7).chosen && !host.asked_api() && host.properties[sequence_key] == "7");
    // Equal: fine, and nothing changes.
    CHECK(serve(7).chosen && !host.asked_api() && host.properties[sequence_key] == "7");
    // Higher: used and stored.
    CHECK(serve(9).chosen && !host.asked_api() && host.properties[sequence_key] == "9");
    // Lower (an old index replayed): refused, GitHub asked, the stored value kept.
    CHECK(serve(8).chosen && host.asked_api() && host.properties[sequence_key] == "9");
    CHECK(host.last_note().find("its sequence 8 is lower than 9 already seen") != std::string::npos);
    // A damaged stored value: this run still knows its own number, and puts it back with the next index.
    host.properties[sequence_key] = "nine";
    CHECK(serve(8).chosen && host.asked_api());
    CHECK(serve(9).chosen && !host.asked_api() && host.properties[sequence_key] == "9");
    // After a restart it reads as none.
    host.properties[sequence_key] = "nine";
    host.seen = host.new_run();
    CHECK(serve(3).chosen && !host.asked_api() && host.properties[sequence_key] == "3");
}

TEST(release_index_skips_a_release_with_an_asset_elsewhere)
{
    fake host;
    auto newest = release("set-v0.2.12", "0.2.12", false, {"set.json"});
    newest.replace(newest.find("https://github.com/"), 19, "https://example.invalid/");
    auto other_repo = release("set-v0.2.11", "0.2.11", false, {});
    other_repo.replace(other_repo.find("\"assets\":[]"), 11, "\"assets\":[" + asset("set-v0.2.11", "set.json", "example-owner/other-sets") + "]");
    const auto body = index({newest, other_repo, release("set-v0.2.10", "0.2.10", false, {"set.json"})});
    host.publish(body, sign(current, body));
    const auto found = host.resolve_set(channel::stable);
    CHECK(found.chosen && found.chosen->version == "0.2.10");
    CHECK(!host.asked_api());
    CHECK(host.last_note().find("2 skipped") != std::string::npos);
}

TEST(release_index_parse_is_strict)
{
    std::string error;
    const auto valid = sets_index();
    CHECK(release_index::parse(valid, error).has_value() && error.empty());
    const auto refuses = [&](const std::string& json)
    {
        std::string why;
        const auto parsed = release_index::parse(json, why);
        CHECK(!parsed && !why.empty());
    };
    const auto replaced = [&](const std::string& from, const std::string& to)
    {
        auto json = valid;
        json.replace(json.find(from), from.size(), to);
        return json;
    };
    refuses(replaced("\"schema\":1", "\"schema\":2"));
    refuses(replaced("\"schema\":1", "\"schema\":1.0"));
    refuses(replaced("\"schema\":1,", "\"schema\":1,\"extra\":true,"));
    refuses(replaced("\"schema\":1,", "\"schema\":1,\"schema\":1,"));
    refuses(replaced("\"sequence\":7", "\"sequence\":-1"));
    refuses(replaced("\"sequence\":7", "\"sequence\":9007199254740992"));
    refuses(replaced("\"sequence\":7", "\"sequence\":\"7\""));
    refuses(replaced("\"generated\":\"2026-12-08T00:00:00Z\"", "\"generated\":\"2026-12-08 00:00:00\""));
    refuses(replaced("\"expires\":\"2026-12-22T00:00:00Z\"", "\"expires\":\"2026-12-07T00:00:00Z\""));
    refuses(replaced("\"expires\":\"2026-12-22T00:00:00Z\"", "\"expires\":\"2026-02-30T00:00:00Z\""));
    refuses(replaced("\"repo\":\"example-owner/example-sets\"", "\"repo\":\"example-sets\""));
    refuses(replaced("\"draft\":false", "\"draft\":true"));
    refuses(replaced("\"draft\":false,", ""));
    refuses(replaced("\"prerelease\":true", "\"prerelease\":\"true\""));
    refuses(replaced("\"version\":\"0.2.11-beta.1\"", "\"version\":\"0.2.11-beta.2\""));
    refuses(replaced("\"tag\":\"set-v0.2.10\",\"version\":\"0.2.10\"", "\"tag\":\"set-v0.2.010\",\"version\":\"0.2.10\""));
    refuses(replaced("\"tag\":\"set-v0.2.9\"", "\"tag\":\"set-v0.2.10\""));
    refuses(replaced("\"tag\":\"set-v0.2.9\",\"version\":\"0.2.9\"", "\"tag\":\"nightly\",\"version\":\"0.2.9\""));
    refuses(replaced("\"published\":\"2026-12-01T10:00:00Z\"", "\"published\":null"));
    refuses(replaced("\"name\":\"SHA256SUMS.txt\"", "\"name\":\"../SHA256SUMS.txt\""));
    refuses(replaced("\"name\":\"SHA256SUMS.txt\"", "\"name\":\"set.json\""));
    refuses(replaced("\"size\":10", "\"size\":\"10\""));
    refuses(replaced(std::string(64, 'a'), std::string(64, 'A')));
    refuses(replaced(std::string(64, 'a'), std::string(63, 'a')));
    refuses(replaced(",\"url\":\"https://github.com/example-owner/example-sets/releases/download/set-v0.2.9/set.json\"", ""));
    refuses("[]");
    refuses("{\"schema\":1}");
    refuses(valid.substr(0, valid.size() - 1));
    refuses(std::string(valid) + "\xff");

    // A null sha256 (a large asset no checksum file lists) is fine.
    CHECK(release_index::parse(replaced("\"sha256\":\"" + std::string(64, 'a') + "\"", "\"sha256\":null"), error));

    // At most 30 releases and 64 assets each.
    std::vector<std::string> many;
    for (int i = 0; i < 31; ++i) many.push_back(release(std::format("v1.0.{}", i), std::format("1.0.{}", i), false));
    refuses(index(many));
    many.pop_back();
    CHECK(release_index::parse(index(many), error));
    std::vector<std::string> names;
    for (int i = 0; i < 65; ++i) names.push_back(std::format("part-{}.zip", i));
    refuses(index({release("v1.0.0", "1.0.0", false, names)}));
    names.pop_back();
    CHECK(release_index::parse(index({release("v1.0.0", "1.0.0", false, names)}), error));
}

TEST(release_index_times_and_names)
{
    CHECK(release_index::parse_utc("1970-01-01T00:00:00Z") == 0);
    CHECK(release_index::parse_utc("2026-12-09T08:30:15Z") == 1796805015);
    CHECK(release_index::parse_utc("2028-02-29T00:00:00Z").has_value());
    CHECK(!release_index::parse_utc("2027-02-29T00:00:00Z"));
    CHECK(!release_index::parse_utc("2026-12-09T24:00:00Z"));
    CHECK(!release_index::parse_utc("2026-12-09T08:30:15+00:00"));
    CHECK(!release_index::parse_utc("2026-12-09T08:30:15.000Z"));
    CHECK(release_index::file_name("ChronoRixun/show26-pc") == "show26-pc.json");
    CHECK(release_index::file_name("ChronoRixun/show-pc-launcher") == "show-pc-launcher.json");
    CHECK(release_index::file_name("show26-pc").empty());
    CHECK(release_index::file_name("a/b/c").empty());
    CHECK(release_index::file_name("ChronoRixun/..").empty());
    CHECK(release_index::file_name("ChronoRixun/x?y").empty());
}

TEST(release_index_selection_matches_the_api_for_the_same_releases)
{
    // Runtime sets (resolve_set): the index and GitHub's list give the same choice on both channels.
    for (const auto selected : {channel::stable, channel::beta})
    {
        fake from_index;
        const auto body = sets_index();
        from_index.publish(body, sign(current, body));
        fake from_api;
        from_api.api_list(ok(sets_feed()));
        const auto a = from_index.resolve_set(selected);
        const auto b = from_api.resolve_set(selected);
        CHECK(!from_index.asked_api() && from_api.asked_api());
        CHECK(a.chosen && b.chosen && a.chosen->tag == b.chosen->tag && a.chosen->version == b.chosen->version &&
              a.chosen->prerelease == b.chosen->prerelease && a.chosen->assets.size() == b.chosen->assets.size());
        for (std::size_t i = 0; a.chosen && b.chosen && i < a.chosen->assets.size(); ++i)
            CHECK(a.chosen->assets[i].name == b.chosen->assets[i].name && a.chosen->assets[i].url == b.chosen->assets[i].url &&
                  a.chosen->assets[i].size == b.chosen->assets[i].size);
        // Nothing with the files asked for: the same outcome too.
        const auto value_a = from_index.io();
        const auto listed = release_resolver::index_releases(value_a, repo, "set-");
        CHECK(listed.has_value());
        const auto none_a = release_resolver::select_from_list(*listed, selected, {"missing.zip"});
        const auto none_b = release_resolver::select_from_feed(ok(sets_feed()), selected, {"missing.zip"}, "set-");
        CHECK(!none_a.chosen && !none_b.chosen && none_a.error == none_b.error && none_a.unpublished == none_b.unpublished);
    }

    // The launcher's own lookup (release_source::resolve): Stable as releases/latest, Beta as the list.
    constexpr auto launcher = "example-owner/example-launcher";
    const std::vector<std::string> files{"launcher.json"};
    const auto launcher_release = [&](const std::string& tag, const std::string& version, const bool prerelease)
    {
        auto text = release(tag, version, prerelease, {});
        return text.replace(text.find("\"assets\":[]"), 11, "\"assets\":[" + asset(tag, "launcher.json", launcher) + "]");
    };
    const auto api_release = [&](const std::string& tag, const bool prerelease)
    {
        return std::format(R"({{"tag_name":"{}","draft":false,"prerelease":{},"assets":[{{"name":"launcher.json","size":10,)"
                           R"("browser_download_url":"https://github.com/{}/releases/download/{}/launcher.json"}}]}})",
                           tag, prerelease ? "true" : "false", launcher, tag);
    };
    const auto body = index({launcher_release("v1.9.0-beta.1", "1.9.0-beta.1", true), launcher_release("v1.8.1", "1.8.1", false),
                             launcher_release("v1.8.0", "1.8.0", false)}, 3, launcher);
    for (const auto selected : {channel::stable, channel::beta})
    {
        fake from_index;
        from_index.answers["https://index.example/releases/v1/example-launcher.json"] = ok(body);
        from_index.answers["https://index.example/releases/v1/example-launcher.json.sig"] = ok(sign(current, body));
        fake from_api;
        from_api.answers[std::string("https://api.github.com/repos/") + launcher + "/releases/latest"] = ok(api_release("v1.8.1", false));
        from_api.api_list(ok("[" + api_release("v1.9.0-beta.1", true) + "," + api_release("v1.8.1", false) + "," +
                             api_release("v1.8.0", false) + "]"), launcher);
        release_resolver::resolver with_index{from_index.io()};
        release_resolver::resolver with_api{from_api.io()};
        const auto a = with_index.resolve(launcher, selected, files, true);
        const auto b = with_api.resolve(launcher, selected, files, true);
        CHECK(!from_index.asked_api() && from_api.asked_api());
        CHECK(a.chosen && b.chosen && a.chosen->tag == b.chosen->tag && a.error == b.error && !a.from_cache);
        CHECK(a.chosen->version == (selected == channel::stable ? "1.8.1" : "1.9.0-beta.1"));

        // The newest final release still uploading its files: Stable says so, as with releases/latest.
        fake uploading;
        auto partial = index({launcher_release("v1.8.2", "1.8.2", false)}, 4, launcher);
        partial.replace(partial.find("\"name\":\"launcher.json\""), 22, "\"name\":\"SHA256SUMS.txt\"");
        uploading.answers["https://index.example/releases/v1/example-launcher.json"] = ok(partial);
        uploading.answers["https://index.example/releases/v1/example-launcher.json.sig"] = ok(sign(current, partial));
        release_resolver::resolver waiting{uploading.io()};
        const auto c = waiting.resolve(launcher, selected, files, true);
        CHECK(!c.chosen && !uploading.asked_api());
        CHECK(c.error == (selected == channel::stable ? "The latest release (1.8.2) does not have all its files yet." :
                          "No release has been published yet with all its files."));
    }
}

TEST(release_index_without_an_index_host_asks_github_as_before)
{
    fake host;
    auto io = host.io();
    io.index_base = [] { return std::string{}; };
    host.api_list(ok(sets_feed()));
    const auto listed = release_resolver::index_releases(io, repo, "set-");
    CHECK(!listed);
    CHECK(host.last_note() == "release index: example-owner/example-sets: not used, no index host in this build; asking GitHub");
    CHECK(host.asked.empty());

    // An io without an index (the emulator's, older tests'): nothing asked, nothing noted.
    io.index_get = {};
    host.notes.clear();
    CHECK(!release_resolver::index_releases(io, repo));
    CHECK(host.notes.empty());

    // Without a place to remember the sequence, no index is used.
    io = host.io();
    io.seen = nullptr;
    CHECK(!release_resolver::index_releases(io, repo));
    CHECK(host.asked.empty());
}
