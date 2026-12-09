#pragma once

#include "release_channel.hpp"
#include <brand.hpp>

#include <array>

#include <string>
#include <vector>

// Asks which release of a repository the update channel takes: the signed release index first
// (release_index.hpp, docs/release-index.md), else GitHub (release_resolver.hpp: Stable releases/latest,
// Beta the releases list). Downloads are pinned to the selected tag.
// Unauthenticated GitHub API calls are limited (60 an hour per address), so an answer is reused for a
// few minutes, and each channel's last valid choice per repository is kept in the launcher's properties
// for when GitHub can't be asked: then that release is used and the outcome says why (from_cache,
// error). Never called with -offline.
namespace release_source
{
    constexpr auto launcher_repo = brand::launcher_repository;

    // The setting (launcher-update-channel): Stable unless the player chose Beta.
    release_channel::channel current_channel();
    void set_channel(release_channel::channel value);

    // With -offline this reads only that repository/channel's persisted metadata, without HTTP.
    // The release of `repo` for `channel` with every file in `required` (a release still uploading them
    // isn't one yet). `force` asks GitHub even when a recent answer is at hand (Check for updates).
    release_channel::outcome resolve(const std::string& repo, release_channel::channel channel, const std::vector<std::string>& required,
                                     bool force = false);

    // The last outcome for `repo` and `channel` this run, without asking GitHub (nullopt: none yet).
    std::optional<release_channel::outcome> last(const std::string& repo, release_channel::channel channel);

    // A game's runtime sets (docs/game-channel.md): the newest `set-v<version>` release of `repo` with a
    // set.json, from the release list on both channels. Not cached; never called with -offline.
    inline constexpr auto set_tag_prefix = "set-";
    inline constexpr auto set_file = "set.json";
    release_channel::outcome resolve_set(const std::string& repo, release_channel::channel channel);
    release_channel::outcome resolve_show26(release_channel::channel channel, bool multipart);

    // Where a file of `chosen` is: by its tag (never releases/latest). Only the launcher's own
    // repository, or for a game's runtime set exactly that game's repository.
    bool allowed_download_url(std::string_view url);
    bool allowed_download_url(std::string_view url, std::string_view repo);
    std::string file_url(const std::string& repo, const release_channel::release& chosen, const std::string& file);
}
