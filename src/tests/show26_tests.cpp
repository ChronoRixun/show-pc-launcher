#include "std_include.hpp"
#include "test.hpp"

#include <fstream>

#include "games/show26.hpp"
#include <versions/records.hpp>

namespace
{
    struct preview_fixture
    {
        const std::filesystem::path root = std::filesystem::temp_directory_path() / ("show26-package-" + versions::request_id());
        std::string sums;

        preview_fixture()
        {
            std::filesystem::create_directories(root / "python");
            std::filesystem::create_directories(root / "tools");
            put("show26-package.json", R"({"format":1,"version":"0.1.0-preview.1","python":"python/python.exe","prepare":"tools/prepare26.py","play":"tools/play26.py","sums":"SHA256SUMS.txt"})");
            for (const std::string_view file : {"python/python.exe", "tools/prepare26.py", "tools/play26.py"})
            {
                put(file, file);
                sums += versions::sha256(file) + "  " + std::string(file) + "\r\n";
            }
            seal();
        }

        ~preview_fixture()
        {
            std::error_code error;
            std::filesystem::remove_all(root, error);
        }

        void put(std::string_view file, std::string_view bytes)
        {
            std::ofstream stream(root / file, std::ios::binary);
            stream << bytes;
        }

        void seal() { put("SHA256SUMS.txt", sums); }
    };
}

TEST(show26_checks_every_inventoried_file)
{
    preview_fixture fixture;
    fixture.put("tools/server.py", "server");
    fixture.sums += versions::sha256("server") + "  tools/server.py\n";
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).empty());
    fixture.put("tools/server.py", "change");
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("tools/server.py") != std::string::npos);
}

TEST(show26_refuses_a_checksum_list_without_the_play_script)
{
    preview_fixture fixture;
    fixture.sums.erase(fixture.sums.rfind('\n', fixture.sums.size() - 2) + 1);
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("omits") != std::string::npos);
}

TEST(show26_disallows_paths_that_leave_the_package)
{
    preview_fixture fixture;
    fixture.sums += versions::sha256("") + "  ../outside.txt\n";
    fixture.seal();
    CHECK(show26::verify_package(show26::read_package(fixture.root)).find("invalid") != std::string::npos);
}

TEST(show26_explains_when_the_bundle_has_no_python)
{
    preview_fixture fixture;
    std::filesystem::remove(fixture.root / "python/python.exe");
    CHECK(show26::read_package(fixture.root).error.find("Python 3.12") != std::string::npos);
}
