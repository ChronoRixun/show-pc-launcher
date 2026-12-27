#include "std_include.hpp"
#include "test.hpp"
#include "games/show26.hpp"
#include "games/show26_prepare_progress.hpp"

#include <versions/records.hpp>

#include <fstream>

namespace
{
    namespace fs = std::filesystem;
    using show26::prepare_position;

    prepare_position at(const std::optional<prepare_position>& position) { return position.value_or(prepare_position{777, 777}); }

    // Written as the launcher does it: one handle that stays open while others may read.
    struct growing_log
    {
        fs::path file = fs::temp_directory_path() / ("show26-prepare-" + versions::request_id() + ".log");
        HANDLE handle{INVALID_HANDLE_VALUE};

        void open()
        {
            handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(handle != INVALID_HANDLE_VALUE);
        }
        void add(const std::string_view text) const
        {
            DWORD written{};
            CHECK(WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size());
        }
        ~growing_log()
        {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
            std::error_code ignored;
            fs::remove(file, ignored);
        }
    };
}

TEST(show26_prepare_line_gives_percent_and_step)
{
    using show26::parse_prepare_line;
    CHECK(at(parse_prepare_line("prepare: progress 0 check")) == (prepare_position{0, 1}));
    CHECK(at(parse_prepare_line("prepare: progress 12 cards 30/3375")) == (prepare_position{12, 1}));
    CHECK(at(parse_prepare_line("prepare: progress 24 files 449/449\r")) == (prepare_position{24, 2}));
    CHECK(at(parse_prepare_line("prepare: progress 48 images")) == (prepare_position{48, 3}));
    CHECK(at(parse_prepare_line("prepare: progress 73 verify")) == (prepare_position{73, 4}));
    CHECK(at(parse_prepare_line("prepare: progress 100 finish")) == (prepare_position{100, 4}));
    for (const auto line : {"", "prepare: progress", "prepare: progress ", "prepare: progress 5", "prepare: progress 5 ",
        "prepare: progress x check", "prepare: progress -1 check", "prepare: progress 101 check", "prepare: progress 5% check",
        "prepare: progress 99999999999999999999999 check", "prepare: progress 5 Check", "prepare: progress 5 checks",
        "prepare: progress 5 pictures", "prepare: progress  5 check", "prepare: progress 5 check ", "prepare: progress 5 files 3",
        "prepare: progress 5 files 3/", "prepare: progress 5 files /3", "prepare: progress 5 files a/b", "prepare: progress 5 files 1/2 3",
        " prepare: progress 5 check", "Prepare: progress 5 check", "prepare: time images 17.7 s", "prepare: time total 36.6 s",
        "Prepare failed: progress 5 check"})
        CHECK(!parse_prepare_line(line));
}

TEST(show26_prepare_progress_never_goes_back_and_is_100_only_after_success)
{
    show26::prepare_progress progress;
    CHECK(!progress.position());
    progress.append("prepare: progress 50 images\nprepare: progress 20 files 1/2\nprepare: progress 51 check\n");
    CHECK(at(progress.position()) == (prepare_position{51, 3}));
    progress.append("prepare: progress 100 finish\n");
    CHECK(at(progress.position()) == (prepare_position{99, 4}));
    progress.succeeded();
    CHECK(at(progress.position()) == (prepare_position{100, 4}));
}

TEST(show26_prepare_without_progress_lines_gives_no_number_even_at_the_end)
{
    show26::prepare_progress progress;
    progress.append("Checked the game folder.\nrelinker: 50%\nPrepared.\n");
    progress.succeeded();
    CHECK(!progress.position());
}

TEST(show26_prepare_log_is_read_as_it_grows)
{
    growing_log log;
    show26::prepare_log reader(log.file);
    reader.poll(); // not there yet
    CHECK(!reader.position());
    log.open();
    reader.poll();
    CHECK(!reader.position());
    log.add("prepare: progress 10 check\nprepare: progress 2");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{10, 1})); // half a line says nothing
    // The first half is gone from the file now, so only a reader that kept it can put the line together.
    const auto read = SetFilePointer(log.handle, 0, nullptr, FILE_CURRENT);
    SetFilePointer(log.handle, 0, nullptr, FILE_BEGIN);
    log.add(std::string(read, '#'));
    log.add("4 ima");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{10, 1}));
    log.add("ges\r\n");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{24, 3}));
    // Lines in the Windows code page and in UTF-16, and a line without an end.
    log.add("Q:\\Caf\xe9\\app0\n");
    log.add(std::string_view("p\0r\0e\0p\0a\0r\0e\0\n\0\r\n", 18));
    log.add("prepare: progress 72 images\n" + std::string(5000, '\xff') + "prepare: progress 90 finish\n");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{72, 3}));
    log.add("prepare: progress 74 verify\n");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{74, 4}));
}

TEST(show26_prepare_log_reads_only_what_is_new_and_a_limited_amount)
{
    growing_log log;
    log.open();
    show26::prepare_log reader(log.file);
    log.add("prepare: progress 10 check\n");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{10, 1}));
    // Another text in the place already read stays unseen.
    SetFilePointer(log.handle, 0, nullptr, FILE_BEGIN);
    log.add("prepare: progress 90 check\n");
    reader.poll();
    CHECK(at(reader.position()) == (prepare_position{10, 1}));

    std::string much;
    while (much.size() < 4 * show26::prepare_log::poll_limit) much += "copied a file that has nothing to do with the bar\n";
    log.add(much);
    log.add("prepare: progress 30 images\n");
    unsigned polls{};
    while (at(reader.position()).percent == 10 && polls < 100)
    {
        reader.poll();
        ++polls;
    }
    CHECK(polls == 5);
    CHECK(at(reader.position()) == (prepare_position{30, 3}));
}

// Whole logs of Prepare: every *.good.txt and *.refused.txt in the folder counts. Add real ones there.
TEST(show26_prepare_sample_logs)
{
    unsigned good{}, refused{};
    for (const auto& entry : fs::directory_iterator("src/tests/fixtures/show26_prepare"))
    {
        const auto name = entry.path().filename().string();
        const bool passes = name.ends_with(".good.txt");
        if (!passes && !name.ends_with(".refused.txt")) continue;
        ++(passes ? good : refused);
        std::ifstream file(entry.path(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(file), {}};
        for (const std::size_t piece : {std::size_t{1}, std::size_t{7}, std::size_t{4096}})
        {
            show26::prepare_progress progress;
            prepare_position last{};
            for (std::size_t from = 0; from < text.size(); from += piece)
            {
                progress.append(std::string_view(text).substr(from, piece));
                const auto now = progress.position().value_or(last);
                CHECK(now.percent >= last.percent && now.step >= last.step && now.percent < 100);
                last = now;
            }
            CHECK(progress.position().has_value());
            if (!passes)
            {
                // The reason stays the last line, and the launcher finds it among the others.
                const auto reason = show26::read_wrapper_diagnostic(text, true, true).message;
                CHECK(reason.starts_with("Prepare failed: ") && text.find(reason) + reason.size() + 2 >= text.size());
                continue;
            }
            CHECK(last == (prepare_position{99, 4}));
            progress.succeeded();
            CHECK(at(progress.position()) == (prepare_position{100, 4}));
        }
    }
    CHECK(good >= 2 && refused >= 2);
}
