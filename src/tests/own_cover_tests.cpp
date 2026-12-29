#include "test.hpp"
#include "games/own_cover.hpp"
#include "show23/input_paths.hpp"

#include <versions/records.hpp>
#include <Windows.h>

namespace
{
    namespace fs = std::filesystem;

    struct cover_folder
    {
        fs::path root = fs::temp_directory_path() / ("own cover " + versions::request_id());
        cover_folder() { CHECK(fs::create_directory(root)); }
        ~cover_folder()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }
    };

    // Synthetic frame and scan headers for the file rules, without a real image.
    std::string jpeg(unsigned width, unsigned height)
    {
        const unsigned char bytes[] = {
            0xff, 0xd8, 0xff, 0xe0, 0, 4, 0, 0,
            0xff, 0xc0, 0, 17, 8, static_cast<unsigned char>(height >> 8), static_cast<unsigned char>(height),
            static_cast<unsigned char>(width >> 8), static_cast<unsigned char>(width), 3,
            1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1,
            0xff, 0xda, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0, 0, 0xff, 0xd9
        };
        return {reinterpret_cast<const char*>(bytes), sizeof(bytes)};
    }
}

TEST(own_cover_checks_jpeg_signature_frame_and_limits)
{
    auto image = jpeg(1024, 1536);
    CHECK(own_cover::valid_jpeg(image));
    CHECK(!own_cover::valid_jpeg(jpeg(1026, 1539)));
    CHECK(!own_cover::valid_jpeg(jpeg(0, 0)));
    CHECK(!own_cover::valid_jpeg(jpeg(100, 151)));
    CHECK(!own_cover::valid_jpeg(image.substr(1)));
    CHECK(!own_cover::valid_jpeg(image.substr(0, image.size() - 2)));
    auto broken = image;
    broken[5] = 127;
    CHECK(!own_cover::valid_jpeg(broken));
    image.insert(image.size() - 2, own_cover::max_bytes - image.size(), 'x');
    CHECK(own_cover::valid_jpeg(image));
    image.insert(image.size() - 2, 1, 'x');
    CHECK(!own_cover::valid_jpeg(image));
}

TEST(own_cover_only_serves_exact_own_game_paths)
{
    CHECK(own_cover::route_key("/covers/show23.jpg") == "show23");
    CHECK(own_cover::route_key("/covers/show26.jpg") == "show26");
    for (const auto path : {"/covers/unknown.jpg", "/covers/../show23.jpg", "/covers/show23.jpg.tmp",
                            "/covers/show23.jpg/..", "/covers/%2e%2e/show23.jpg", "covers/show23.jpg",
                            "/covers/show23.JPG", "/covers/show23.jpg?1", "/assets/show23.jpg", "/covers/.jpg"})
        CHECK(own_cover::route_key(path).empty());
    cover_folder folder;
    for (const auto key : {"unknown", "..", "../show23", "show23/..", "show23:other", "show23.jpg"})
    {
        CHECK(!own_cover::save(folder.root, key, jpeg(2, 3)));
        CHECK(own_cover::read(folder.root, key).empty());
        CHECK(!own_cover::remove(folder.root, key));
    }
    CHECK(fs::is_empty(folder.root));
}

TEST(own_cover_replacement_survives_failed_write_and_fresh_reads)
{
    cover_folder folder;
    const auto first = jpeg(200, 300);
    const auto second = jpeg(400, 600);
    const auto target = folder.root / "user" / "covers" / "show23.jpg";
    CHECK(own_cover::save(folder.root, "show23", first));
    CHECK(own_cover::read(folder.root, "show23") == first);
    CHECK(!own_cover::save(folder.root, "show23", "broken"));
    const auto locked = CreateFileW(show23::input_paths::extended(target).c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(locked != INVALID_HANDLE_VALUE);
    const auto replaced = own_cover::save(folder.root, "show23", second);
    CloseHandle(locked);
    CHECK(!replaced);
    CHECK(own_cover::read(folder.root, "show23") == first);
    CHECK(own_cover::save(folder.root, "show23", second));
    CHECK(own_cover::read(folder.root, "show23") == second);
    CHECK(own_cover::read(folder.root, "show26").empty());
    auto damaged = versions::read_record(target);
    damaged[second.size() - 3] ^= 1;
    CHECK(versions::write_record(target, damaged));
    CHECK(own_cover::read(folder.root, "show23").empty());
    CHECK(own_cover::remove(folder.root, "show23"));
    CHECK(own_cover::read(folder.root, "show23").empty());
    CHECK(!fs::exists(target));
}
