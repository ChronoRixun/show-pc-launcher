#pragma once

#include "updater/release_index.hpp"
#include "updater/seen_sequences.hpp"

#include <rapidjson/document.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The signed list of outside games (docs/outside-games.md): games made and published by other
// authors, which the launcher only lists, checks and starts. One file names, for each game, the exact
// versions the maintainer has checked. Unlike the release index (updater/release_index.hpp):
//
//   - the size and SHA-256 in this list are the binding ones: the authors' releases have no set.json;
//   - there is no fallback. When the list can't be fetched or is refused, nothing new is offered.
//     GitHub's release list is never asked, because it would name versions nobody checked;
//   - which repository a game comes from is compiled in (games.hpp). The list can only pick versions.
//
// The signature covers `domain` and the file's bytes, so no other signed file can pass as this list.
//
// No network, files or Windows here (list_source.cpp fetches): the unit tests build it.
namespace outside
{
    inline constexpr std::string_view domain = "show-pc-outside-games-v1\n";
    inline constexpr auto file_name = "outside-games.json";
    inline constexpr auto sequence_key = "outside-games-sequence";
    inline constexpr std::size_t max_list_bytes = 64 * 1024;
    inline constexpr std::size_t max_games = 32;
    inline constexpr std::size_t max_releases = 10;
    inline constexpr std::size_t max_withdrawn = 100;
    inline constexpr std::size_t max_needs = 8;
    inline constexpr std::uint64_t max_package_bytes = 2ull * 1024 * 1024 * 1024;

    // A game this launcher knows, and the only repository its downloads may come from.
    struct source
    {
        std::string_view game; // "show16"
        std::string_view repo; // "owner/name"
    };

    // Stands in `from_image` for the launcher's own reader of a disc image (games.hpp), which the list can't change.
    inline constexpr std::string_view read_image_word = "{read_image}";

    // A server that runs beside the game, from the same ZIP (local_server.hpp). The words in braces are filled in
    // at the start. Fields this launcher doesn't know are ignored, so that a later one can add some.
    struct local_server
    {
        std::string program;                     // in the ZIP: "server/python/python.exe"
        std::vector<std::string> arguments;      // of the server
        std::string ready;                       // the address that answers when it can be used: "/health"
        std::vector<std::string> game_arguments; // what the game gets in addition
        // The files it needs from the player's copy, and how the same program reads them from a folder or a
        // disc image. Without a way to read them the game starts without the server.
        std::vector<std::string> content, from_folder, from_image;
        bool operator==(const local_server&) const = default;
    };
    // nullopt when it breaks a rule. As JSON it is a part of the list and of an installed version's record.
    std::optional<local_server> parse_server(const rapidjson::Value& value);
    std::string to_json(const local_server& value);

    // One checked version: exactly one ZIP of the author's release.
    struct release
    {
        std::string tag, version, name, sha256, min_launcher;
        std::uint64_t size{};
        std::vector<std::string> needs; // what the PC must have (machine.hpp); also words this launcher doesn't know
        std::optional<local_server> server;
        // Whether its first start copies the game's two large files from a folder beside the saves (launch.hpp).
        bool copies_data = true;
        bool operator==(const release&) const = default;
    };

    // A listed release this launcher can't read. "" for what can't even be named.
    struct unreadable_release
    {
        std::string version, min_launcher;
    };

    struct listing
    {
        std::string game, repo;
        bool offered{};                     // false: switched off, nothing is offered
        std::vector<release> releases;
        std::vector<std::string> withdrawn; // versions that must not be installed or recommended
        std::vector<unreadable_release> left_out;
    };

    struct document
    {
        std::uint64_t sequence{};
        std::int64_t generated{}, expires{}; // Unix seconds
        std::vector<listing> games;

        const listing* find(const source& game) const; // key and repository must both match
    };

    // Three numbers without leading zeros ("0.5.0"). Test versions are never listed.
    bool is_version(std::string_view text);

    // Strict: schema 1, every known field exactly once and nothing else, and the caps above.
    std::optional<document> parse(std::string_view json, std::string& error);

    // The whole check, in this order: sizes, signature, parse, validity (`now` in Unix seconds), then
    // the sequence against `highest_seen` (equal is fine). nullopt with `error` when refused.
    std::optional<document> check(std::string_view body, std::string_view signature, std::int64_t now,
                                  std::optional<std::uint64_t> highest_seen,
                                  std::span<const release_index::public_key> keys, std::string& error);

    enum class status
    {
        off,         // this build doesn't list outside games
        unavailable, // the list can't be used: nothing new is offered
        not_offered, // the list doesn't have the game, or switched it off
        needs_launcher,
        up_to_date,
        available,
    };

    struct offer
    {
        status state{status::unavailable};
        std::optional<release> found; // only with `available`
        std::optional<release> same;  // the installed version as the list describes it now, for launchers new enough for it
        std::string needs_launcher, needs_version;
        bool withdrawn{}; // the installed version was withdrawn
        // Every withdrawn version of the game, for the launcher to remember; only when the list has the game.
        bool listed{};
        std::vector<std::string> withdrawn_versions;
        std::string error; // technical, for the log
    };

    // What to offer for `game` with `installed` ("" when none). The newest listed version, when it is
    // newer than the installed one, or when the installed one was withdrawn: then also an older one.
    offer choose(const document& list, const source& game, std::string_view installed, std::string_view launcher);

    // What this run knows about withdrawn versions. A launcher can stay open for days, so an answer gets old.
    struct withdrawal_news
    {
        std::vector<std::string> versions; // of the last usable answer that had the game
        std::optional<std::chrono::steady_clock::time_point> asked;

        // Call with every answer. One from an unusable list changes nothing.
        void learn(const offer& answer, std::chrono::steady_clock::time_point now);
        // Whether to ask the list again before a start.
        bool is_old(std::chrono::steady_clock::time_point now, std::chrono::seconds limit = std::chrono::hours(1)) const;
        // Together with the remembered ones, which count without a connection and after a restart. The ones
        // from this run count even when they couldn't be saved.
        std::vector<std::string> with(std::vector<std::string> remembered) const;
    };

    // Whether a new answer still offers exactly what the player was shown: the same file in every detail.
    bool still_offers(const offer& answer, const release& shown);

    // The withdrawn versions as one setting ("0.4.9,0.5.0") and back. Anything that isn't a version is dropped.
    std::string join_versions(const std::vector<std::string>& versions);
    std::vector<std::string> split_versions(std::string_view text);

    // GitHub's address of a listed file, made from the compiled-in repository.
    std::string download_url(const source& game, const release& value, std::string_view origin = "https://github.com");

    struct http_answer
    {
        bool reached{};
        std::string reach_error;
        unsigned status{};
        std::string body;
    };

    struct io
    {
        std::function<http_answer(const std::string& url)> get;
        std::function<std::string()> base; // "https://releases.aethyrion.org/v1"; empty: none
        std::function<std::int64_t()> wall_clock;
        std::function<std::vector<release_index::public_key>()> keys;
        release_index::seen_sequences* seen{};
        std::function<void(const std::string& line)> note;
    };

    // Fetches and checks the list. Asks for the list and its signature, and for nothing else.
    std::optional<document> fetch(const io& io, std::string& error);
}
