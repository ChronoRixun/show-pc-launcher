#pragma once

#include "release_channel.hpp"
#include "release_index.hpp"
#include "seen_sequences.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// The update channel's discovery for one repository and channel, shared by the launcher and emulator
// (release_source.hpp gives it the real network and the launcher's properties; the unit tests give it
// doubles):
//
//   first   the repository's signed release index (release_index.hpp), when `io` has one and it is
//           usable: Stable takes its newest final release, which must have every `required` file;
//           Beta release_channel::pick over it
//   else    Stable GET <api>/repos/<repo>/releases/latest - a release with every `required` file
//           Beta   GET <api>/repos/<repo>/releases?per_page=30 - release_channel::pick
//
// A valid choice is kept per repository and channel (`store`); when GitHub can't be asked or gives no
// usable answer (no connection, its rate limit, an error, a latest release still uploading its files),
// the last valid choice of the same repository and channel is used and the outcome says why
// (from_cache, error). `cache_only` never calls HTTP.
// The other channel's choice never is. A cached choice is only metadata: what it
// names is downloaded and checked like any other. An answer is reused for a few minutes unless `force`.
namespace release_resolver
{
    struct http_answer
    {
        bool reached{};           // false: no connection (`reach_error` says why)
        std::string reach_error;
        unsigned status{};        // the HTTP status when reached
        std::string body;
    };

    struct io
    {
        std::function<http_answer(const std::string& url)> get;
        std::function<std::optional<std::string>(const std::string& key)> load;
        std::function<void(const std::string& key, const std::string& value)> store;
        std::function<std::chrono::steady_clock::time_point()> now;
        std::function<std::string()> api_base; // "https://api.github.com"

        // The signed release index (docs/release-index.md); without `index_get` it is never asked.
        std::function<http_answer(const std::string& url)> index_get;
        std::function<std::string()> index_base;      // "https://releases.aethyrion.org/v1"; empty: none
        std::function<std::int64_t()> wall_clock;     // Unix seconds, for `expires`
        std::function<std::vector<release_index::public_key>()> keys;
        std::function<bool(std::string_view url, std::string_view repo)> allowed; // release_source::allowed_download_url
        std::function<void(const std::string& line)> note; // one log line per index check
        release_index::seen_sequences* seen{}; // the highest sequences; an index is only used with it
    };

    // The property a channel's last valid choice of `repo` is kept under.
    std::string cache_key(const std::string& repo, release_channel::channel channel);

    // Why GitHub's answer can't be used, for the player ("" when it can: HTTP 200).
    std::string describe_failure(const http_answer& answer);

    // The releases of `repo` from its signed index, as a GitHub list read with `tag_prefix` would give
    // them; nullopt when the index can't be used (not configured, unreachable, unsigned, for another
    // repository, expired, older than one already seen, too large or malformed), and the caller asks
    // GitHub's API. Notes one line either way; a usable index's higher sequence is stored.
    std::optional<std::vector<release_channel::release>> index_releases(const io& io, const std::string& repo,
                                                                        std::string_view tag_prefix = {});

    // select_from_feed's choice over a list already read (the index's).
    release_channel::outcome select_from_list(const std::vector<release_channel::release>& releases, release_channel::channel channel,
                                              const std::vector<std::string>& required);

    release_channel::outcome select_from_feed(const http_answer& answer, release_channel::channel channel,
        const std::vector<std::string>& required, std::string_view tag_prefix = {}, bool strict = true);

    class resolver
    {
    public:
        explicit resolver(io io);

        release_channel::outcome resolve(const std::string& repo, release_channel::channel channel, const std::vector<std::string>& required,
                                         bool force = false, bool cache_only = false, bool strict = false);

        // The last outcome for `repo` and `channel` this run, without asking GitHub.
        std::optional<release_channel::outcome> last(const std::string& repo, release_channel::channel channel);

        // Discard short-lived answers; retain the per-channel persisted fallback.
        void invalidate();

    private:
        struct kept_answer
        {
            release_channel::outcome outcome;
            std::chrono::steady_clock::time_point at;
        };

        release_channel::outcome fetch(const std::string& repo, release_channel::channel channel,
                                                      const std::vector<std::string>& required, bool strict) const;

        io io_;
        std::mutex mutex_;
        std::uint64_t generation_{};
        std::map<std::string, kept_answer> answers_; // by "<repo>|<channel>"
    };
}
