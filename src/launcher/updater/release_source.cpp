#include "std_include.hpp"
#include "release_source.hpp"
#include "versioned_start.hpp"
#include <versions/records.hpp>
#include <versions/update_fixture.hpp>
#include "release_resolver.hpp"
#include "release_index_keys.hpp"

#include <utils/http.hpp>
#include <utils/flags.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/test_instance.hpp>

namespace release_source
{
    namespace
    {
        using release_channel::channel;
        bool write_bootstrap_channel(const std::filesystem::path& root, channel value)
        {
            const auto temp = root / "channel.txt.tmp";
            std::error_code error;
            if (versions::plain_path(temp) && std::filesystem::is_regular_file(temp, error) && !error)
                std::filesystem::remove(temp, error);
            return !error && versions::write_channel(root, value == channel::stable ?
                versions::update_channel::stable : versions::update_channel::beta);
        }

        std::string api_base()
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (const auto local = utils::http::fixture_origin(); !local.empty()) return local;
#endif
            return "https://api.github.com";
        }

        release_resolver::http_answer get(const std::string& url)
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (utils::test_instance::active() && utils::http::fixture_origin().empty())
                return {false, "no loopback fixture configured"};
#endif
            const utils::http::headers headers{
                {"Accept", "application/vnd.github+json"},
                {"User-Agent", brand::user_agent},
                {"X-GitHub-Api-Version", "2022-11-28"},
            };
            const auto result = utils::http::get_data(url, {}, headers, {}, 15, 0);
            release_resolver::http_answer answer{};
            if (!result || result->code != CURLE_OK)
            {
                answer.reach_error = result ? curl_easy_strerror(result->code) : "no connection";
                return answer;
            }
            answer.reached = true;
            answer.status = result->response_code;
            answer.body = result->buffer;
            return answer;
        }

        // The signed release index's folder (docs/release-index.md). A fixture build's test instance reads
        // it from its loopback fixture; any other test instance never contacts the index host.
        std::string index_base()
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (const auto local = utils::http::fixture_origin(); !local.empty()) return local + "/releases/v1";
#endif
            if (utils::test_instance::active()) return {};
            return release_index_keys::base_url;
        }

        release_resolver::http_answer get_index_file(const std::string& url)
        {
            std::string origin = release_index_keys::origin;
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (const auto local = utils::http::fixture_origin(); !local.empty()) origin = local;
#endif
            const auto result = utils::http::get_small(url, origin, release_index::max_index_bytes, 10);
            release_resolver::http_answer answer{};
            if (!result || result->code != CURLE_OK)
            {
                answer.reach_error = !result ? "address refused" : result->code == CURLE_FILESIZE_EXCEEDED ?
                    "larger than allowed" : curl_easy_strerror(result->code);
                return answer;
            }
            answer.reached = true;
            answer.status = result->response_code;
            answer.body = result->buffer;
            return answer;
        }

        std::vector<release_index::public_key> index_keys()
        {
            std::vector<release_index::public_key> keys{release_index_keys::current, release_index_keys::next};
#ifdef LAUNCHER_UPDATE_FIXTURE
            if (!utils::http::fixture_origin().empty()) keys.push_back(release_index_keys::fixture);
#endif
            return keys;
        }

        const release_resolver::io& sources()
        {
            static release_index::seen_sequences seen{{
                [](const std::string& key) { return utils::properties::load(key); },
                [](const std::string& key, const std::uint64_t value)
                {
                    utils::properties::store_if_higher(key, value, release_index::max_sequence);
                },
                utils::properties::readable,
                [](const std::string& line) { utils::logger::write("{}", line); },
            }};
            static const release_resolver::io io{
                get,
                [](const std::string& key)
                {
                    return utils::properties::load(key);
                },
                [](const std::string& key, const std::string& value)
                {
                    utils::properties::store(key, value);
                },
                []
                {
                    return std::chrono::steady_clock::now();
                },
                api_base,
                get_index_file,
                index_base,
                []
                {
                    return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
                },
                index_keys,
                [](const std::string_view url, const std::string_view repo)
                {
                    return allowed_download_url(url, repo);
                },
                [](const std::string& line)
                {
                    utils::logger::write("{}", line);
                },
                &seen,
            };
            return io;
        }

        release_resolver::resolver& shared()
        {
            static release_resolver::resolver resolver{sources()};
            return resolver;
        }
    }

    channel current_channel()
    {
        const auto& layout = versioned_start::layout();
        if (!layout)
            return release_channel::parse_channel(utils::properties::load(property_keys::UPDATE_CHANNEL).value_or(""));
        const auto choice = versions::read_channel(layout.versions);
        if (choice) return *choice == versions::update_channel::beta ? channel::beta : channel::stable;
        return release_channel::is_prerelease(versions::folder_version(layout.folder)) ? channel::beta : channel::stable;
    }

    bool set_channel(const channel value)
    {
        const auto previous = current_channel();
        const auto& layout = versioned_start::layout();
        if (layout)
        {
            if (!write_bootstrap_channel(layout.versions, value)) return false;
            versions::fixture::kill_at(layout.versions.parent_path(), "channel-written");
        }
        else if (!utils::properties::store(property_keys::UPDATE_CHANNEL, release_channel::channel_name(value)))
            return false;
        if (previous != value) shared().invalidate();
        return true;
    }

    release_channel::outcome resolve(const std::string& repo, const channel value, const std::vector<std::string>& required, const bool force)
    {
        auto outcome = shared().resolve(repo, value, required, force, utils::flags::has_flag("offline"));
        if (!outcome.chosen || outcome.from_cache)
        {
            utils::logger::write("release channel: {} ({}): {}{}", repo, release_channel::channel_name(value), outcome.error,
                                 outcome.from_cache ? " - using the last release found, " + outcome.chosen->version : std::string{});
        }
        return outcome;
    }

    std::optional<release_channel::outcome> last(const std::string& repo, const channel value)
    {
        return shared().last(repo, value);
    }

    release_channel::outcome resolve_set(const std::string& repo, const channel selected)
    {
        release_channel::outcome outcome;
        if (utils::flags::has_flag("offline"))
        {
            outcome.error = "Offline mode.";
            return outcome;
        }
        if (const auto listed = release_resolver::index_releases(sources(), repo, set_tag_prefix))
        {
            outcome = release_resolver::select_from_list(*listed, selected, {set_file});
        }
        else
        {
            const auto reply = get(api_base() + "/repos/" + repo + "/releases?per_page=30");
            outcome = release_resolver::select_from_feed(reply, selected, {set_file}, set_tag_prefix);
        }
        if (!outcome.chosen)
            utils::logger::write("runtime set: {} ({}): {}", repo, release_channel::channel_name(selected), outcome.error);
        return outcome;
    }

    release_channel::outcome resolve_show26(const channel selected, const bool multipart)
    {
        release_channel::outcome outcome;
        if (utils::flags::has_flag("offline"))
        {
            outcome.error = "Offline mode.";
            return outcome;
        }
        constexpr auto repo = "ChronoRixun/show26-pc";
        std::vector<release_channel::release> releases;
        if (auto listed = release_resolver::index_releases(sources(), repo))
        {
            releases = std::move(*listed);
        }
        else
        {
            const auto reply = get(api_base() + "/repos/" + repo + "/releases?per_page=30");
            outcome.error = release_resolver::describe_failure(reply);
            outcome.unpublished = reply.reached && reply.status == 404;
            if (!outcome.error.empty()) return outcome;
            releases = release_channel::parse_releases_json(reply.body, outcome.error);
            if (!outcome.error.empty()) return outcome;
        }
        for (const auto& candidate : releases)
        {
            if (candidate.draft || candidate.tag != "v" + candidate.version ||
                (selected == channel::stable && (candidate.prerelease || release_channel::is_prerelease(candidate.version))) ||
                (!candidate.find("show26-set.json") && !(multipart && candidate.find(set_file)))) continue;
            if (!outcome.chosen || release_channel::compare(candidate.version, outcome.chosen->version) > 0)
                outcome.chosen = candidate;
        }
        outcome.unpublished = !outcome.chosen;
        return outcome;
    }

    bool allowed_download_url(const std::string_view url)
    {
        return allowed_download_url(url, launcher_repo);
    }

    bool allowed_download_url(const std::string_view url, const std::string_view repo)
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (const auto local = utils::http::fixture_origin(); !local.empty())
            return release_channel::is_download_url(url, repo, local);
#endif
        return release_channel::is_download_url(url, repo, "https://github.com");
    }

    std::string file_url(const std::string& repo, const release_channel::release& chosen, const std::string& file)
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (const auto local = utils::http::fixture_origin(); !local.empty())
            return local + "/" + repo + "/releases/download/" + chosen.tag + "/" + file;
#endif
        return release_channel::download_url(repo, chosen.tag, file);
    }
}
