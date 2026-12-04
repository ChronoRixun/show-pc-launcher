#include "std_include.hpp"
#include "test.hpp"
#include "updater/downloaded_zip.hpp"

#include <Windows.h>
#include <utils/finally.hpp>
#include <versions/records.hpp>

#include <array>
#include <fstream>

namespace
{
    namespace fs = std::filesystem;

    downloaded_zip::asset asset(std::string name, const std::string& bytes)
    {
        return {std::move(name), versions::sha256(bytes), bytes.size()};
    }

    void write(const fs::path& path, const std::string& bytes)
    {
        CHECK(static_cast<bool>(std::ofstream(path, std::ios::binary) << bytes));
    }

    std::string read(const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) return {};
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }
}

TEST(downloaded_zip_matches_equal_size_parts_by_hash_and_keeps_independent_cache_files)
{
    const auto root = fs::temp_directory_path() / ("downloaded-zip-" + versions::request_id());
    const auto clean = utils::finally([&] { std::error_code error; fs::remove_all(root, error); });
    fs::create_directories(root);
    const auto cache = root / "packages" / "downloads";
    const auto first = root / "renamed.zip";
    const auto second = root / "wrong-order.zip";
    const auto wanted = std::array{asset("engine.zip", "ABCD"), asset("server.zip", "DCBA")};
    write(first, "DCBA");
    write(second, "ABCD");

    CHECK(downloaded_zip::import(cache, wanted, std::array{first}) == downloaded_zip::result::missing);
    CHECK(read(cache / (wanted[1].sha256 + ".zip")) == "DCBA");
    CHECK(!fs::exists(cache / (wanted[0].sha256 + ".zip")));
    CHECK(downloaded_zip::import(cache, wanted, std::array{second}) == downloaded_zip::result::ok);
    write(first, "zzzz");
    fs::remove(second);
    CHECK(read(cache / (wanted[1].sha256 + ".zip")) == "DCBA");
    CHECK(read(cache / (wanted[0].sha256 + ".zip")) == "ABCD");
    CHECK(fs::hard_link_count(cache / (wanted[1].sha256 + ".zip")) == 1);
}

TEST(downloaded_zip_rejects_matching_filename_with_wrong_size_or_hash)
{
    const auto root = fs::temp_directory_path() / ("downloaded-zip-" + versions::request_id());
    const auto clean = utils::finally([&] { std::error_code error; fs::remove_all(root, error); });
    fs::create_directories(root);
    const auto cache = root / "cache";
    const auto selected = root / "package.zip";
    const auto wanted = std::array{asset("package.zip", "ABCD")};
    for (const auto* wrong : {"XYZ", "WXYZ"})
    {
        write(selected, wrong);
        CHECK(downloaded_zip::import(cache, wanted, std::array{selected}) == downloaded_zip::result::mismatch);
        CHECK(!fs::exists(cache / (wanted[0].sha256 + ".zip")));
    }
}

TEST(downloaded_zip_copies_between_volumes_when_cross_volume_root_is_provided)
{
    std::array<wchar_t, 32768> other_volume{};
    const auto length = GetEnvironmentVariableW(L"LAUNCHER_TEST_IMPORT_OTHER_VOLUME", other_volume.data(),
        static_cast<DWORD>(other_volume.size()));
    if (!length) return;
    CHECK(length < other_volume.size());
    const auto name = "downloaded-zip-" + versions::request_id();
    const auto root = fs::temp_directory_path() / name;
    const auto cache = fs::path(other_volume.data()) / name;
    const auto clean = utils::finally([&] {
        std::error_code error;
        fs::remove_all(root, error);
        fs::remove_all(cache, error);
    });
    CHECK(root.root_name() != cache.root_name());
    fs::create_directories(root);
    const auto selected = root / "download.zip";
    write(selected, "downloaded bytes");
    const auto wanted = std::array{asset("launcher.zip", "downloaded bytes")};
    CHECK(downloaded_zip::import(cache, wanted, std::array{selected}) == downloaded_zip::result::ok);
    CHECK(read(cache / (wanted[0].sha256 + ".zip")) == "downloaded bytes");
    CHECK(fs::hard_link_count(cache / (wanted[0].sha256 + ".zip")) == 1);
}
