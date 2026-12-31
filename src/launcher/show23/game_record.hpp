#pragma once

#include "setup_verification.hpp"

namespace show23
{
    enum class record_state { absent, invalid, ready };
    struct game_presence
    {
        record_state state{record_state::absent};
        fs::path source_path;
        std::optional<game_record> record;
    };

    // The game record and ready marker of `game` (Show 23 unless named) in an install folder.
    fs::path game_directory(const fs::path& install, const games::game_descriptor& game = games::show23);
    bool installed_paths_match(const game_record& record, const fs::path& install,
                               const games::game_descriptor& game = games::show23);
    fs::path move_path(fs::path path);
    std::optional<game_record> package_copy(const fs::path& install, const fs::path& previous,
                                            const games::game_descriptor& game, std::string& original);
    bool verify_package_copy(const game_record& record, const games::game_descriptor& game,
                             const std::function<bool()>& cancel = {});
    game_presence inspect_game(const fs::path& install);
    game_presence inspect_game(const fs::path& install, const games::game_descriptor& game);
    std::string encode_game(const game_record& record, const games::game_descriptor& game = games::show23);
    std::optional<game_record> decode_game(std::string_view bytes, fs::path& source_path,
                                           const games::game_descriptor& game = games::show23, bool moving = false);
}
