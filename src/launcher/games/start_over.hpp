#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace games { struct game_descriptor; }

namespace start_over
{
    struct result
    {
        const char* status = "unconfirmed";
        std::string error{};
        std::filesystem::path folder{};
        std::string log_line{};
    };

    bool supports_game(std::string_view game);
    bool busy();
    bool busy_for(std::string_view game);
    bool begin(const char* game);
    void finish();

    std::vector<std::wstring> show20_command(const std::filesystem::path& script, const std::filesystem::path& install);
    std::vector<std::wstring> show23_command(const std::filesystem::path& script, const std::filesystem::path& install);
    std::vector<std::wstring> show24_command(const std::filesystem::path& script, const std::filesystem::path& install);
    std::vector<std::wstring> show26_command(const std::filesystem::path& script, const std::filesystem::path& run);
    std::filesystem::path progress_folder(std::string_view game, const std::filesystem::path& install);

    result parse_answer(std::string_view output, std::optional<unsigned long> exit_code, std::string_view stem);
    result run_ps4(const games::game_descriptor& game, const std::filesystem::path& install, std::stop_token stop);
    result run_show26(const std::filesystem::path& python, const std::filesystem::path& script,
                      const std::filesystem::path& root, const std::filesystem::path& run, std::stop_token stop,
                      std::chrono::milliseconds limit = std::chrono::seconds(30));
}
