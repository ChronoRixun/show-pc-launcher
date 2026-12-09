#include "std_include.hpp"
#include "test.hpp"
#include "mods/game_mods.hpp"
#include "mods/roster_saves.hpp"
#include "tools/archive.hpp"

#include <miniz.h>
#include <tomcrypt.h>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <cstdio>
#include <fstream>
#include <functional>
#include <io.h>
#include <map>
#include <set>
#include <utils/finally.hpp>

// Player ZIP names (legacy code page, Info-ZIP Unicode Path, '\' separators) and WinZip AES
// passwords for mod packs. The archives are written byte by byte with synthetic content.
namespace
{
    namespace fs = std::filesystem;

    constexpr auto password = "fixture-pass";

    struct work_folder
    {
        fs::path root = fs::temp_directory_path() / ("zn-" + versions::request_id());
        fs::path install = root / "install";
        fs::path mods = game_mods::mods_folder(install);

        work_folder() { fs::create_directories(install); }

        ~work_folder()
        {
            std::error_code ignored;
            fs::remove_all(root, ignored);
        }

        fs::path write(const std::string& name, const std::string& bytes) const
        {
            const auto path = root / name;
            std::ofstream file(path, std::ios::binary);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!file) throw std::runtime_error("Could not write a ZIP fixture.");
            return path;
        }

        std::string read(const fs::path& relative) const
        {
            return versions::read_record(mods / relative);
        }

        // Nothing of a refused import may stay: no pack, no staging folder.
        bool untouched() const
        {
            std::error_code ignored;
            return !fs::exists(mods) || fs::is_empty(mods, ignored);
        }
    };

    struct raw_entry
    {
        std::string name; // the stored bytes
        std::string data; // the stored payload
        std::uint16_t flags{};
        std::uint16_t method{};
        std::uint32_t crc{};
        std::uint64_t size{};
        std::string extra;
        std::uint32_t attributes{0x20};
    };

    void put16(std::string& out, const unsigned value)
    {
        out += static_cast<char>(value & 0xff);
        out += static_cast<char>((value >> 8) & 0xff);
    }

    void put32(std::string& out, const std::uint32_t value)
    {
        put16(out, value & 0xffff);
        put16(out, value >> 16);
    }

    std::uint32_t crc32(const std::string_view data)
    {
        return static_cast<std::uint32_t>(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(data.data()), data.size()));
    }

    std::string zip_bytes(const std::vector<raw_entry>& entries)
    {
        std::string out, central;
        for (const auto& entry : entries)
        {
            const auto offset = static_cast<std::uint32_t>(out.size());
            const unsigned needed = entry.method == 99 ? 51 : 20;
            for (auto* header : {&out, &central})
            {
                const bool local = header == &out;
                put32(*header, local ? 0x04034b50 : 0x02014b50);
                if (!local) put16(*header, 20);
                put16(*header, needed);
                put16(*header, entry.flags);
                put16(*header, entry.method);
                put16(*header, 0);
                put16(*header, 0x21);
                put32(*header, entry.crc);
                put32(*header, static_cast<std::uint32_t>(entry.data.size()));
                put32(*header, static_cast<std::uint32_t>(entry.size));
                put16(*header, static_cast<unsigned>(entry.name.size()));
                put16(*header, static_cast<unsigned>(entry.extra.size()));
                if (!local)
                {
                    put16(*header, 0);
                    put16(*header, 0);
                    put16(*header, 0);
                    put32(*header, entry.attributes);
                    put32(*header, offset);
                }
                *header += entry.name;
                *header += entry.extra;
                if (local) *header += entry.data;
            }
        }
        const auto directory = static_cast<std::uint32_t>(out.size());
        out += central;
        put32(out, 0x06054b50);
        put16(out, 0);
        put16(out, 0);
        put16(out, static_cast<unsigned>(entries.size()));
        put16(out, static_cast<unsigned>(entries.size()));
        put32(out, static_cast<std::uint32_t>(central.size()));
        put32(out, directory);
        put16(out, 0);
        return out;
    }

    raw_entry stored(std::string name, std::string data, const std::uint16_t flags = 0, std::string extra = {})
    {
        const auto crc = crc32(data);
        const auto size = data.size();
        return {std::move(name), std::move(data), flags, 0, crc, size, std::move(extra)};
    }

    // Windows PowerShell 5.1 may leave out the directory attribute on a '\\'-terminated folder.
    raw_entry folder(std::string name, const std::uint32_t attributes = 0x10)
    {
        auto entry = stored(std::move(name), {});
        entry.attributes = attributes;
        return entry;
    }

    raw_entry deflated(std::string name, const std::string& data);

    std::string deflate(const std::string_view data)
    {
        size_t size{};
        auto* bytes = tdefl_compress_mem_to_heap(data.data(), data.size(), &size, TDEFL_DEFAULT_MAX_PROBES);
        if (!bytes) throw std::runtime_error("Could not deflate a fixture.");
        std::string result(static_cast<const char*>(bytes), size);
        mz_free(bytes);
        return result;
    }

    raw_entry deflated(std::string name, const std::string& data)
    {
        return {std::move(name), deflate(data), 0, 8, crc32(data), data.size()};
    }

    std::string unicode_path(const std::string_view utf8, const std::uint32_t crc)
    {
        std::string body;
        body += '\x01';
        put32(body, crc);
        body += utf8;
        std::string field;
        put16(field, 0x7075);
        put16(field, static_cast<unsigned>(body.size()));
        return field + body;
    }

    // A WinZip AES entry as the specification describes it: PBKDF2-HMAC-SHA1 with 1000
    // iterations, AES-CTR with a little-endian counter from 1, and the first 10 bytes of an
    // HMAC-SHA1 over the ciphertext.
    struct aes_options
    {
        unsigned strength = 3;
        unsigned version = 2;
        unsigned method = 8;
        std::string_view password = ::password;
        unsigned char seed = 7;
    };

    raw_entry aes(std::string name, const std::string& plain, const aes_options& options = {})
    {
        static const int cipher = register_cipher(&aes_desc), hash = register_hash(&sha1_desc);
        const unsigned salt_size = 4 * options.strength + 4, key_size = 8 * options.strength + 8;
        std::string salt;
        for (unsigned i = 0; i < salt_size; ++i) salt += static_cast<char>(options.seed + 31 * i);
        std::array<unsigned char, 66> derived{};
        unsigned long derived_size = 2 * key_size + 2;
        if (pkcs_5_alg2(reinterpret_cast<const unsigned char*>(options.password.data()), static_cast<unsigned long>(options.password.size()),
                reinterpret_cast<const unsigned char*>(salt.data()), salt_size, 1000, hash, derived.data(), &derived_size) != CRYPT_OK)
            throw std::runtime_error("PBKDF2 failed.");
        auto body = options.method == 8 ? deflate(plain) : plain;
        std::array<unsigned char, 16> counter{1};
        symmetric_CTR ctr{};
        if (ctr_start(cipher, counter.data(), derived.data(), static_cast<int>(key_size), 0, CTR_COUNTER_LITTLE_ENDIAN, &ctr) != CRYPT_OK ||
            ctr_encrypt(reinterpret_cast<const unsigned char*>(body.data()), reinterpret_cast<unsigned char*>(body.data()),
                static_cast<unsigned long>(body.size()), &ctr) != CRYPT_OK) throw std::runtime_error("AES-CTR failed.");
        ctr_done(&ctr);
        std::array<unsigned char, 20> mac{};
        unsigned long mac_size = static_cast<unsigned long>(mac.size());
        if (hmac_memory(hash, derived.data() + key_size, key_size, reinterpret_cast<const unsigned char*>(body.data()),
                static_cast<unsigned long>(body.size()), mac.data(), &mac_size) != CRYPT_OK) throw std::runtime_error("HMAC failed.");
        std::string data = salt;
        data.append(reinterpret_cast<const char*>(derived.data() + 2 * key_size), 2);
        data += body;
        data.append(reinterpret_cast<const char*>(mac.data()), 10);
        std::string extra;
        put16(extra, 0x9901);
        put16(extra, 7);
        put16(extra, options.version);
        extra += "AE";
        extra += static_cast<char>(options.strength);
        put16(extra, options.method);
        return {std::move(name), std::move(data), 1, 99, options.version == 1 ? crc32(plain) : 0, plain.size(), std::move(extra)};
    }

    struct outcome
    {
        std::optional<std::string> name;
        std::string error;
        game_mods::error_detail detail;

        std::string value(const std::string& key) const
        {
            for (const auto& [field, text] : detail.values)
                if (field == key) return text;
            return {};
        }
    };

    outcome import_zip(const work_folder& work, const std::string& file, const std::vector<raw_entry>& entries,
                   const char* secret_text = nullptr)
    {
        const auto zip = work.write(file, zip_bytes(entries));
        outcome result;
        const archive::secret secret(secret_text ? secret_text : "");
        result.name = game_mods::import(work.install, zip, true, result.error, {}, secret_text ? &secret : nullptr, &result.detail);
        return result;
    }

    const std::string pack_json = R"({"name":"Synthetic","files":[{"path":"PS4/text.bin","source":"text.bin"}]})";
    const auto n_tilde = std::string("\xC3\xB1"); // n with tilde, UTF-8
    const auto n_tilde_upper = std::string("\xC3\x91");

    // A pack ZIP written by 7-Zip with "-mem=AES256 -pfixture-pass": Pack/pack.json (deflate, 128
    // bytes) and Pack/text.bin (stored, "abc"), both WinZip AE-2. Synthetic content.
    std::string seven_zip_vector()
    {
        static constexpr std::string_view hex =
    "504b0304330001006300cebb885d0000000074000000800000000e000b005061636b2f7061636b2e6a736f6e0199070002004145030800d6a34faaff"
    "22015706b957ccef06f8d47763b71bdda1f3dd95c5853ba97ceda2a5b29dc6c090ee67bfbc1fce962ccdad34dbf28dba5f4f6cdca3858987b2ea01a0"
    "78cbb43ae576562b201b13d3c3e7b3b7d6ad34d18fe977dc381ef5881b25e89617d09206590667ec7a3e343a9f6daa8dc9b2b5504b03043300010063"
    "00cebb885d000000001f000000030000000d000b005061636b2f746578742e62696e01990700020041450300007da01d9632233017bbe1c8742d3c9f"
    "9f83dd18e86e0b2cf51050509f2914ff504b01023f00330001006300cebb885d0000000074000000800000000e002f00000000000000200000000000"
    "00005061636b2f7061636b2e6a736f6e0a0020000000000001001800fa7aa1659e87dd01000000000000000000000000000000000199070002004145"
    "030800504b01023f00330001006300cebb885d000000001f000000030000000d002f0000000000000020000000ab0000005061636b2f746578742e62"
    "696e0a0020000000000001001800558fa1659e87dd01000000000000000000000000000000000199070002004145030000504b050600000000020002"
    "00d5000000000100000000";
        std::string bytes;
        for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
            bytes += static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16));
        return bytes;
    }

    const std::string seven_zip_pack =
        R"({"name":"Synthetic pack","files":[{"path":"PS4/text.bin","source":"text.bin"}],"note":"synthetic synthetic synthetic synthetic"})";

    // Runs action with stdout sent to file and returns what it wrote. The logger also writes its
    // lines to stdout when the test has no launcher data directory.
    std::string capture_log(const fs::path& file, const std::function<void()>& action)
    {
        {
            std::FILE* output{};
            CHECK(_wfopen_s(&output, file.c_str(), L"wb") == 0);
            if (!output) return "(not captured)";
            const auto close = utils::finally([&] { std::fclose(output); });
            const auto console = _fileno(stdout);
            const auto saved = _dup(console);
            CHECK(saved >= 0);
            if (saved < 0) return "(not captured)";
            const auto restore = utils::finally([&]
            {
                std::fflush(stdout);
                _dup2(saved, console);
                _close(saved);
            });
            std::fflush(stdout);
            const auto redirected = _dup2(_fileno(output), console) == 0;
            CHECK(redirected);
            if (!redirected) return "(not captured)";
            action();
        }
        std::ifstream file_stream(file, std::ios::binary);
        std::string log{std::istreambuf_iterator<char>(file_stream), std::istreambuf_iterator<char>()};
        std::fputs(log.c_str(), stdout);
        return log;
    }

    std::set<std::wstring> children(const fs::path& folder)
    {
        std::set<std::wstring> names;
        for (const auto& item : fs::directory_iterator(folder)) names.insert(item.path().filename().native());
        return names;
    }
}

TEST(zip_names_decode_legacy_unicode_path_and_flagged_names)
{
    work_folder work;
    const std::string wrong_crc_raw = "bad\xA4.txt", good_raw = "up\xA4.txt";
    const auto result = import_zip(work, "names.zip", {
        stored("Traducci\xA2n en espa\xA4ol 1.01/pack.json", pack_json),
        stored("Traducci\xA2n en espa\xA4ol 1.01/text.bin", "x"),
        stored("Traducci\xA2n en espa\xA4ol 1.01/es/a\xA4o.txt", "cp437"),
        stored("Traducci\xC3\xB3n en espa\xC3\xB1ol 1.01/es/ni\xC3\xB1o.txt", "utf8", 0x800),
        stored("Traducci\xA2n en espa\xA4ol 1.01/es/" + good_raw, "unicode path",
            0, unicode_path("Traducci\xC3\xB3n en espa\xC3\xB1ol 1.01/es/up" + n_tilde_upper + "_path.txt", crc32("Traducci\xA2n en espa\xA4ol 1.01/es/" + good_raw))),
        stored("Traducci\xA2n en espa\xA4ol 1.01/es/" + wrong_crc_raw, "wrong crc",
            0, unicode_path("Traducci\xC3\xB3n en espa\xC3\xB1ol 1.01/es/IGNORED.txt", 0x12345678)),
        stored("Traducci\xC3\xB3n en espa\xC3\xB1ol 1.01/es/mac" + n_tilde + ".txt", "unflagged utf8"),
    });
    const auto pack = "Traducci\xC3\xB3n en espa\xC3\xB1ol 1.01";
    CHECK(result.name == pack);
    CHECK(result.error.empty());
    const auto folder = utils::string::utf8_to_path(std::string(pack) + "/es");
    CHECK(work.read(folder / utils::string::utf8_to_path("a" + n_tilde + "o.txt")) == "cp437");
    CHECK(work.read(folder / utils::string::utf8_to_path("ni" + n_tilde + "o.txt")) == "utf8");
    CHECK(work.read(folder / utils::string::utf8_to_path("up" + n_tilde_upper + "_path.txt")) == "unicode path");
    CHECK(work.read(folder / utils::string::utf8_to_path("bad" + n_tilde + ".txt")) == "wrong crc");
    CHECK(work.read(folder / utils::string::utf8_to_path("mac" + n_tilde + ".txt")) == "unflagged utf8");
    CHECK(!fs::exists(work.mods / utils::string::utf8_to_path(std::string(pack) + "/es/IGNORED.txt")));
}

TEST(zip_names_keep_strict_utf8_for_launcher_downloads)
{
    work_folder work;
    const auto zip = work.write("strict.zip", zip_bytes({stored("pack/a\xA4o.txt", "x"), stored("pack\\b.txt", "y")}));
    archive::zip_reader reader;
    CHECK(reader.open(zip) == archive::zip_open::success);
    archive::entry_issue issue;
    CHECK(!reader.entry(0, false, &issue));
    CHECK(issue.problem == archive::entry_problem::unsafe);
    CHECK(issue.name == "pack/a" + n_tilde + "o.txt");
    CHECK(!reader.entry(1));
    CHECK(reader.entry(0, false, nullptr, {.player_names = true})->name == "pack/a" + n_tilde + "o.txt");
    CHECK(reader.entry(1, false, nullptr, {.player_names = true})->relative == fs::path(L"pack/b.txt").make_preferred());
}

TEST(zip_names_accept_backslash_folders_and_refuse_escapes)
{
    work_folder work;
    {
        const auto result = import_zip(work, "ps51.zip", {folder("Pack\\"), stored("Pack\\pack.json", pack_json),
            folder("Pack\\folder\\", 0), stored("Pack\\folder\\file.txt", "inside"), stored("Pack\\text.bin", "x")});
        CHECK(result.name == "Pack");
        CHECK(work.read("Pack/folder/file.txt") == "inside");
    }
    for (const auto* name : {"..\\x", "a\\..\\..\\x", "C:\\x", "\\\\server\\x", "a/..\\x", "a\\./x", "\\x"})
    {
        work_folder refused;
        const auto result = import_zip(refused, "escape.zip", {stored("pack.json", pack_json), stored(name, "escape")});
        CHECK(!result.name);
        CHECK(result.detail.code == "unsafeEntry");
        CHECK(refused.untouched());
        CHECK(!fs::exists(refused.root / "x") && !fs::exists(refused.install / "x"));
    }
}

TEST(zip_names_refuse_duplicates_and_case_clashes_after_decoding)
{
    const std::vector<std::vector<raw_entry>> clashes = {
        {stored("pack.json", pack_json), stored("\xA4.txt", "cp437"), stored(n_tilde + ".txt", "utf8", 0x800)},
        {stored("pack.json", pack_json), stored("\xA5.txt", "upper"), stored(n_tilde + ".txt", "lower", 0x800)},
        {stored("pack.json", pack_json), stored("Folder\\a.txt", "x"), stored("Folder/a.txt", "y")},
        {stored("pack.json", pack_json), stored("a", "file"), stored("a/b", "child")},
        {stored("pack.json", pack_json), stored("Dir/a", "x"), stored("dir/A", "y")},
        {stored("pack.json", pack_json), folder("Dir/"), stored("dir/a", "x"), stored("DIR/A", "y")},
        {stored("pack.json", pack_json), stored("a", "file"), stored("A/b", "child")},
        {stored("pack.json", pack_json), folder("A/"), stored("a", "file")},
    };
    for (const auto& entries : clashes)
    {
        work_folder work;
        const auto result = import_zip(work, "clash.zip", entries);
        CHECK(!result.name);
        CHECK(result.detail.code == "duplicateEntry");
        CHECK(!result.value("name").empty());
        CHECK(result.error.find(result.value("name")) != std::string::npos);
        CHECK(work.untouched());
    }
}

TEST(zip_names_merge_folders_that_differ_only_in_case)
{
    // Windows and the game's overlay ignore case, so these land in one folder as in 1.8.0.
    work_folder work;
    outcome result;
    const auto log = capture_log(work.root / "merge.log", [&]
    {
        result = import_zip(work, "merge.zip", {stored("pack.json", pack_json), stored("text.bin", "x"),
            folder("PS4/"), stored("PS4/a.txt", "first"), folder("ps4/"), stored("ps4/b.txt", "second"),
            stored("Ps4/Data/c.txt", "third"), stored("ps4\\DATA\\d.txt", "fourth")});
    });
    CHECK(result.name == "merge");
    CHECK(result.error.empty());
    CHECK(result.detail.code.empty());
    const auto pack = work.mods / "merge";
    CHECK(children(pack) == std::set<std::wstring>({L"pack.json", L"text.bin", L"PS4"}));
    CHECK(children(pack / "PS4") == std::set<std::wstring>({L"a.txt", L"b.txt", L"Data"}));
    CHECK(children(pack / "PS4/Data") == std::set<std::wstring>({L"c.txt", L"d.txt"}));
    CHECK(work.read("merge/PS4/a.txt") == "first");
    CHECK(work.read("merge/PS4/b.txt") == "second");
    CHECK(work.read("merge/PS4/Data/c.txt") == "third");
    CHECK(work.read("merge/PS4/Data/d.txt") == "fourth");

    // One line names the merged folders by their names inside the ZIP, never a path on this PC.
    constexpr std::string_view line = "mod ZIP: merged folders whose names differ only in case: ";
    CHECK(log.find(line) != std::string::npos);
    CHECK(log.find(line) == log.rfind(line));
    const auto quote = [](std::string_view name) { return "\xE2\x80\x9C" + std::string(name) + "\xE2\x80\x9D"; };
    CHECK(log.find(quote("PS4") + " with " + quote("ps4")) != std::string::npos);
    CHECK(log.find(quote("PS4") + " with " + quote("Ps4")) != std::string::npos);
    CHECK(log.find(quote("Ps4/Data") + " with " + quote("ps4/DATA")) != std::string::npos);
    CHECK(log.find(utils::string::path_to_utf8(work.root.filename())) == std::string::npos);
}

TEST(zip_names_name_the_refused_entry_in_a_printable_form)
{
    work_folder work;
    const auto result = import_zip(work, "reserved.zip", {stored("pack.json", pack_json), stored("Pack\xA4/CON.txt", "x")});
    CHECK(!result.name);
    CHECK(result.detail.code == "unsafeEntry");
    CHECK(result.value("name") == "Pack" + n_tilde + "/CON.txt");
    CHECK(result.error == "The mod ZIP contains a file or folder name the launcher can't use safely: \xE2\x80\x9C" "Pack" +
        n_tilde + "/CON.txt\xE2\x80\x9D.");
    CHECK(work.untouched());

    // Controls and direction overrides become '?', invalid UTF-8 a replacement character, and
    // long names end with an ellipsis after 79 units.
    CHECK(archive::display_name("a\nb\xE2\x80\xAE" "c") == "a?b?c");
    CHECK(archive::display_name("bad\xFF") == "bad\xEF\xBF\xBD");
    const auto shown = archive::display_name(std::string(200, 'x'));
    CHECK(shown == std::string(79, 'x') + "\xE2\x80\xA6");
    const auto emoji = archive::display_name(std::string(78, 'x') + "\xF0\x9F\x98\x80" + std::string(10, 'y'));
    CHECK(emoji == std::string(78, 'x') + "\xE2\x80\xA6");

    // A flagged name that is not UTF-8 is refused and still named.
    work_folder flagged;
    const auto invalid = import_zip(flagged, "flagged.zip", {stored("pack.json", pack_json), stored("bad\xA4.txt", "x", 0x800)});
    CHECK(invalid.detail.code == "unsafeEntry");
    CHECK(invalid.value("name") == "bad\xEF\xBF\xBD.txt");
}

TEST(mod_folder_names_are_cut_at_a_character_boundary)
{
    const auto name = game_mods::sanitize_name(std::string(99, 'a') + n_tilde + "tail");
    CHECK(name == std::string(99, 'a'));
    CHECK(game_mods::sanitize_name(std::string(98, 'a') + n_tilde + "tail") == std::string(98, 'a') + n_tilde);
    CHECK(game_mods::sanitize_name(std::string(99, 'a') + ". " + n_tilde) == std::string(99, 'a'));

    work_folder work;
    const auto long_name = std::string(96, 'a') + n_tilde + n_tilde + n_tilde;
    const auto result = import_zip(work, "long.zip", {stored(long_name + "/pack.json", pack_json, 0x800), stored(long_name + "/text.bin", "x", 0x800)});
    CHECK(result.name == std::string(96, 'a') + n_tilde + n_tilde);
}

TEST(mod_zip_imports_winzip_aes_entries_of_every_strength_and_version)
{
    for (const unsigned strength : {1u, 2u, 3u})
        for (const unsigned version : {1u, 2u})
            for (const unsigned method : {0u, 8u})
            {
                work_folder work;
                const std::string text(3000, static_cast<char>('a' + strength));
                const aes_options options{strength, version, method};
                const auto result = import_zip(work, "aes.zip", {aes("Pack/pack.json", pack_json, options),
                    aes("Pack/text.bin", text, {strength, version, method, password, 9}), folder("Pack/empty/")}, password);
                CHECK(result.name == "Pack");
                CHECK(result.error.empty());
                CHECK(work.read("Pack/pack.json") == pack_json);
                CHECK(work.read("Pack/text.bin") == text);
                CHECK(fs::is_directory(work.mods / "Pack/empty"));
            }
}

TEST(mod_zip_mixes_encrypted_and_plain_entries_with_one_password)
{
    work_folder work;
    const auto password_text = "contrase" + n_tilde;
    const auto result = import_zip(work, "mixed.zip", {stored("Pack/pack.json", pack_json), deflated("Pack/notes.txt", std::string(500, 'n')),
        aes("Pack/text.bin", "secret", {3, 2, 8, password_text}), stored("Pack/plain.txt", "plain")}, password_text.c_str());
    CHECK(result.name == "Pack");
    CHECK(work.read("Pack/text.bin") == "secret");
    CHECK(work.read("Pack/plain.txt") == "plain");
    CHECK(work.read("Pack/notes.txt") == std::string(500, 'n'));
}

TEST(mod_zip_reads_a_7zip_aes_archive)
{
    work_folder work;
    const auto zip = work.write("seven.zip", seven_zip_vector());
    std::string error;
    game_mods::error_detail detail;
    const archive::secret secret(password);
    CHECK(game_mods::import(work.install, zip, true, error, {}, &secret, &detail) == "Pack");
    CHECK(work.read("Pack/pack.json") == seven_zip_pack);
    CHECK(work.read("Pack/text.bin") == "abc");

    work_folder wrong;
    const archive::secret other("fixture-past");
    CHECK(!game_mods::import(wrong.install, wrong.write("seven.zip", seven_zip_vector()), true, error, {}, &other, &detail));
    CHECK(detail.code == "wrongPassword");
    CHECK(error == "The password is wrong.");
    CHECK(wrong.untouched());
}

TEST(mod_zip_asks_for_a_password_and_refuses_a_wrong_one_before_writing)
{
    const std::vector<raw_entry> entries{stored("Pack/pack.json", pack_json), aes("Pack/text.bin", "secret")};
    {
        work_folder work;
        const auto result = import_zip(work, "locked.zip", entries);
        CHECK(!result.name);
        CHECK(result.detail.code == "passwordRequired");
        CHECK(work.untouched());
        const auto empty = import_zip(work, "locked.zip", entries, "");
        CHECK(empty.detail.code == "passwordRequired");
    }
    {
        work_folder work;
        const auto result = import_zip(work, "locked.zip", entries, "Fixture-pass");
        CHECK(!result.name);
        CHECK(result.detail.code == "wrongPassword");
        CHECK(work.untouched());
        CHECK(import_zip(work, "locked.zip", entries, password).name == "Pack");
    }
}

TEST(mod_zip_refuses_tampered_aes_data_before_anything_is_written)
{
    // The first entry is fine; the second fails authentication. Neither may reach the disk.
    for (const auto offset : {std::size_t{18}, std::size_t{0}})
    {
        auto broken = aes("Pack/text.bin", std::string(4000, 't'));
        if (offset) broken.data[offset] ^= 0x01; // ciphertext
        else broken.data.back() ^= 0x01; // authentication code
        work_folder work;
        const auto result = import_zip(work, "tampered.zip", {stored("Pack/pack.json", pack_json),
            aes("Pack/first.bin", "first", {3, 2, 8, password, 3}), broken}, password);
        CHECK(!result.name);
        CHECK(result.detail.code == "damaged");
        CHECK(result.value("name") == "Pack/text.bin");
        CHECK(work.untouched());
    }
}

TEST(mod_zip_checks_the_ae1_crc_after_inflating)
{
    auto entry = aes("Pack/text.bin", "checked", {3, 1, 8});
    entry.crc ^= 1;
    work_folder work;
    const auto result = import_zip(work, "crc.zip", {stored("Pack/pack.json", pack_json), entry}, password);
    CHECK(!result.name);
    CHECK(result.detail.code == "unpack");
    CHECK(work.untouched());
}

TEST(mod_zip_refuses_zipcrypto_and_other_encryption)
{
    work_folder work;
    auto legacy = deflated("Pack/text.bin", "x");
    legacy.flags = 1;
    const auto result = import_zip(work, "zipcrypto.zip", {stored("Pack/pack.json", pack_json), legacy}, password);
    CHECK(!result.name);
    CHECK(result.detail.code == "zipCrypto");
    CHECK(result.error == "This ZIP uses old ZipCrypto encryption, which is not safe. Re-zip it with AES-256 in 7-Zip or WinRAR.");
    CHECK(work.untouched());

    auto strong = aes("Pack/text.bin", "x");
    strong.flags |= 0x40;
    CHECK(import_zip(work, "strong.zip", {stored("Pack/pack.json", pack_json), strong}, password).detail.code == "unsupportedEntry");
    auto no_field = aes("Pack/text.bin", "x");
    no_field.extra.clear();
    CHECK(import_zip(work, "nofield.zip", {stored("Pack/pack.json", pack_json), no_field}, password).detail.code == "unsupportedEntry");
    CHECK(work.untouched());
}

TEST(roster_zip_import_refuses_encrypted_archives)
{
    work_folder work;
    const auto slot = std::string("ROST0123456789ABCDEF/");
    for (const auto& entry : {aes(slot + "ROSTER.DAT", "x"), [] { auto e = stored("ROST0123456789ABCDEF/ROSTER.DAT", "x"); e.flags = 1; return e; }()})
    {
        const auto zip = work.write("roster.zip", zip_bytes({entry}));
        const auto result = roster_saves::install(work.root / "saves", zip, true);
        CHECK(result.error == "encrypted");
        CHECK(!result.installed);
    }
    // A legacy-encoded wrapper folder passes the name checks.
    const auto zip = work.write("legacy.zip", zip_bytes({stored("Plantillas Espa\xA4" "a/ROST0123456789ABCDEF/SAVE.dat", "x")}));
    CHECK(roster_saves::install(work.root / "saves", zip, true).error != "unsafe");
}
