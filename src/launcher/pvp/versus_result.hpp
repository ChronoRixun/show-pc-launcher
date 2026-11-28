#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// The result file the game engine writes for a head-to-head match (--show23-versus-result): JSON,
// replaced whole about once a second, and a last time with "final": true when the game's window is
// closed or its process exits. A process that is killed leaves "final": false.
namespace pvp
{
    struct versus_result
    {
        bool read{};
        std::string state;       // starting, running, window closed, exited
        bool final{};
        bool connected{};        // connection_established
        std::string end_reason;  // none, FINISHED, QUIT_ON, QUIT, DISCONNECTED_ON, DIVERGENCE, FORFEIT_ON, unknown
        std::string role, peer;
        std::uint64_t packets_in{}, packets_out{};
    };

    inline constexpr std::uintmax_t versus_result_limit = 64 * 1024;

    versus_result parse_versus_result(std::string_view json);
    versus_result read_versus_result(const std::filesystem::path& file);

    // What the match came to, in the words the page shows (a key under versus.outcome):
    // finished, opponentQuit, youQuit, connectionLost, divergence, opponentForfeit, closed (the game
    // was closed before the match ended) or noResult (the game ended without a final result).
    const char* outcome(const versus_result& result);
}
