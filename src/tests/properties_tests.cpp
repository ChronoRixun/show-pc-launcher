#include "std_include.hpp"
#include "test.hpp"
#include "show23/child_process.hpp"
#include "show23/setup.hpp"
#include "games/show20/show20.hpp"
#include "games/show24/show24.hpp"
#include <utils/flags.hpp>
#include <utils/io.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <versions/records.hpp>

#include <cstdio>
#include <fstream>
#include <type_traits>

namespace
{
    namespace fs = std::filesystem;
    namespace props = utils::properties;
    using show23::input_paths::handle;

    const std::string original = R"({"install":"synthetic folder","channel":"beta","player":"Test_Player"})";

    fs::path settings_file()
    {
        return props::get_appdata_path() / "user" / "properties.json";
    }

    // The older store() is void. Use the same read-back check its UI used.
    template <typename Store = decltype(&props::store)>
    bool save(const std::string& key, const std::string& value, Store store = props::store)
    {
        if constexpr (std::is_void_v<std::invoke_result_t<Store, const std::string&, const std::string&>>)
        {
            store(key, value);
            return props::load(key) == value;
        }
        else
            return store(key, value);
    }

    bool no_staged_files()
    {
        for (const auto& entry : fs::directory_iterator(settings_file().parent_path()))
        {
            const auto name = entry.path().filename().native();
            if (name != L"properties.json" && !name.starts_with(L"properties.damaged-")) return false;
        }
        return true;
    }

    bool wait_for(show23::child_process& child)
    {
        const auto deadline = GetTickCount64() + 15000;
        while (child.running() && GetTickCount64() < deadline) Sleep(10);
        if (child.running())
        {
            child.stop();
            return false;
        }
        return child.exit_code() == 0;
    }
}

void configure_properties_fixture()
{
    const auto root = fs::current_path();
    utils::flags::add_flag("portable");
    props::set_portable_root(root);
    utils::test_instance::process_object_suffix() = "-" + root.parent_path().filename().string();
}

bool run_properties_fixture(const fs::path& image, const char* test)
{
    const auto id = versions::request_id();
    if (id.empty()) return false;
    const auto work = fs::absolute("build") / ("settings-test-" + id);
    const auto root = work / L"donn\u00e9es de test";
    if (!fs::create_directories(root)) return false;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    const auto output_path = work / "test-output.txt";
    handle output(CreateFileW(output_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
        &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    show23::child_process child;
    const std::wstring arguments[]{L"--properties-fixture", utils::string::convert(std::string(test))};
    const bool passed = input && output && child.start(image, root, arguments, input.get(), output.get(), true) &&
        wait_for(child);
    output = {};
    std::ifstream lines(output_path);
    for (std::string line; std::getline(lines, line);) std::printf("%s\n", line.c_str());
    lines.close();
    std::error_code error;
    fs::remove_all(work, error);
    return passed && !error;
}

int write_properties_fixture(std::wstring_view writer)
{
    const auto prefix = utils::string::convert(std::wstring(writer));
    for (unsigned i = 0; i < 20; ++i)
    {
        const auto number = std::to_string(i);
        if (!save(prefix + number, number)) return 1;
    }
    return 0;
}

TEST(properties_missing_file_and_unicode_data_folder)
{
    CHECK(!fs::exists(settings_file()));
    CHECK(!props::load("channel"));
    CHECK(save("channel", "beta"));
    CHECK(props::load("channel") == "beta");
    const auto values = props::load_list({"missing", "channel"});
    CHECK(values.size() == 2 && !values[0] && values[1] == "beta" && props::load_list({}).empty());
    CHECK(no_staged_files());
}

TEST(properties_write_failure_preserves_original_bytes)
{
    const auto file = settings_file();
    CHECK(utils::io::write_file(file, original));
    CHECK(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY));
    CHECK(!save("channel", "stable"));
    CHECK(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL));
    CHECK(utils::io::read_file(file) == original);
    CHECK(no_staged_files());

    {
        // In-place writes can succeed, but replacing the target must fail.
        const handle held(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(held);
        if (!held) return;
        CHECK(!save("channel", "stable"));
    }
    CHECK(utils::io::read_file(file) == original);
    CHECK(no_staged_files());
}

TEST(properties_store_refuses_a_failed_read)
{
    const auto file = settings_file();
    CHECK(utils::io::write_file(file, original));
    CHECK(props::load("player") == "Test_Player");
    {
        // Refuse read opens while still allowing an in-place writer.
        const handle held(CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(held);
        if (!held) return;
        CHECK(!save("channel", "stable"));
    }
    CHECK(utils::io::read_file(file) == original);
    CHECK(props::load("install") == "synthetic folder");
    CHECK(props::load("player") == "Test_Player");
    CHECK(no_staged_files());
}

TEST(properties_store_if_higher_never_lowers_a_number)
{
    const auto file = settings_file();
    constexpr std::uint64_t limit = 9007199254740991; // the highest number a signed list can have
    CHECK(props::readable()); // nothing saved yet
    CHECK(props::store_if_higher("number", 6, limit) && props::load("number") == "6");
    const auto saved = utils::io::read_file(file);
    CHECK(props::store_if_higher("number", 5, limit) && props::store_if_higher("number", 6, limit));
    CHECK(utils::io::read_file(file) == saved);
    CHECK(props::store_if_higher("number", 10, limit) && props::load("number") == "10");
    CHECK(props::store("number", "6x") && props::store_if_higher("number", 5, limit) && props::load("number") == "5");
    // Only digits, but above the limit or too long for a number: replaced as well, else it would stay for good.
    for (const auto* large : {"9007199254740992", "99999999999999999", "99999999999999999999999"})
        CHECK(props::store("number", large) && props::store_if_higher("number", 5, limit) && props::load("number") == "5");
    CHECK(props::store("number", "9007199254740991") && props::store_if_higher("number", 5, limit) && props::load("number") == "9007199254740991");
    CHECK(!props::store_if_higher("number", limit + 1, limit) && props::store("number", "5"));
    {
        // Shares nothing, so that nobody else can read the file.
        const handle held(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(held);
        if (!held) return;
        CHECK(!props::readable() && !props::store_if_higher("number", 9, limit));
    }
    CHECK(props::readable() && props::load("number") == "5" && no_staged_files());
}

TEST(properties_load_answers_from_last_good_read_while_locked)
{
    const auto file = settings_file();
    CHECK(utils::io::write_file(file, original));
    CHECK(props::load("player") == "Test_Player");
    const handle held(CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(held);
    if (held) CHECK(props::load("player") == "Test_Player");
}

TEST(properties_damage_is_preserved_and_the_last_good_object_is_reused)
{
    const auto file = settings_file();
    CHECK(utils::io::write_file(file, original));
    CHECK(props::load("player") == "Test_Player");
    const std::string damaged = "[13]";
    CHECK(utils::io::write_file(file, damaged));
    CHECK(props::load("player") == "Test_Player");
    CHECK(utils::io::read_file(file) == damaged);
    CHECK(save("channel", "stable"));
    CHECK(props::load("install") == "synthetic folder");
    CHECK(props::load("player") == "Test_Player");
    unsigned backups = 0;
    for (const auto& entry : fs::directory_iterator(file.parent_path()))
    {
        if (!entry.path().filename().native().starts_with(L"properties.damaged-")) continue;
        CHECK(utils::io::read_file(entry.path()) == damaged);
        ++backups;
    }
    CHECK(backups == 1);
    CHECK(no_staged_files());
}

TEST(properties_damage_without_a_copy_starts_empty_and_keeps_three_backups)
{
    const auto file = settings_file();
    for (unsigned i = 0; i < 5; ++i)
    {
        CHECK(utils::io::write_file(file, "broken " + std::to_string(i)));
        CHECK(save("channel", "stable"));
    }
    CHECK(!props::load("install"));
    std::vector<std::string> backups;
    for (const auto& entry : fs::directory_iterator(file.parent_path()))
        if (entry.path().filename().native().starts_with(L"properties.damaged-"))
            backups.push_back(utils::io::read_file(entry.path()));
    std::ranges::sort(backups);
    CHECK((backups == std::vector<std::string>{"broken 2", "broken 3", "broken 4"}));
    CHECK(no_staged_files());
}

TEST(properties_damage_still_saves_when_an_old_copy_cannot_be_removed)
{
    const auto file = settings_file();
    const auto old = file.parent_path() / L"properties.damaged-20200101T000000-0000000Z.json";
    CHECK(utils::io::write_file(old, "oldest"));
    const handle held(CreateFileW(old.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr));
    CHECK(held);
    for (unsigned i = 0; i < 4; ++i)
    {
        CHECK(utils::io::write_file(file, "broken " + std::to_string(i)));
        CHECK(save("channel", i % 2 ? "stable" : "beta"));
    }
    CHECK(props::load("channel") == "stable");
    CHECK(utils::io::read_file(old) == "oldest");
}

TEST(properties_setup_remembers_the_install_of_each_game)
{
    // Setup checks the settings file before it saves: the check must not keep the file open.
    const auto file = settings_file();
    CHECK(utils::io::write_file(file, original));
    const auto install = props::get_appdata_path() / "install";
    CHECK(show23::remember_install(install));
    CHECK(show20::remember_install(install));
    CHECK(show24::remember_install(install));
    CHECK(show23::install_folder() == install);
    CHECK(props::load("player") == "Test_Player");

    // A second name for the file is still refused.
    CHECK(CreateHardLinkW((file.parent_path() / "linked.json").c_str(), file.c_str(), nullptr));
    CHECK(!show23::remember_install(install / "other"));
    CHECK(show23::install_folder() == install);
}

TEST(properties_two_processes_keep_all_writes)
{
    const auto root = props::get_appdata_path();
    std::wstring image(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    CHECK(length && length < image.size());
    if (!length || length >= image.size()) return;
    image.resize(length);
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    const handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    const handle sink(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    const std::wstring first_args[]{L"--properties-fixture", L"first"};
    const std::wstring second_args[]{L"--properties-fixture", L"second"};
    show23::child_process first, second;
    CHECK(input && sink);
    if (!input || !sink) return;
    CHECK(first.start(image, root, first_args, input.get(), sink.get(), true));
    CHECK(second.start(image, root, second_args, input.get(), sink.get(), true));
    CHECK(wait_for(first));
    CHECK(wait_for(second));
    for (unsigned i = 0; i < 20; ++i)
    {
        const auto number = std::to_string(i);
        CHECK(props::load("first" + number) == number);
        CHECK(props::load("second" + number) == number);
    }
    CHECK(no_staged_files());
}
