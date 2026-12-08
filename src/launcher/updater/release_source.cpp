#include "std_include.hpp"
#include "release_source.hpp"
#include "versioned_start.hpp"
#include <versions/records.hpp>
#include <versions/update_fixture.hpp>
#include "release_resolver.hpp"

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

        release_resolver::resolver& shared()
        {
            static release_resolver::resolver resolver{{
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
            }};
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

    void set_channel(const channel value)
    {
        const auto previous = current_channel();
        const auto& layout = versioned_start::layout();
        if (layout)
        {
            if (!write_bootstrap_channel(layout.versions, value)) return;
            versions::fixture::kill_at(layout.versions.parent_path(), "channel-written");
        }
        else
        {
            utils::properties::store(property_keys::UPDATE_CHANNEL, release_channel::channel_name(value));
        }
        if (previous != value) shared().invalidate();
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
        const auto reply = get(api_base() + "/repos/" + repo + "/releases?per_page=30");
        outcome = release_resolver::select_from_feed(reply, selected, {set_file}, set_tag_prefix);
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
        const auto reply = get(api_base() + "/repos/ChronoRixun/show26-pc/releases?per_page=30");
        outcome.error = release_resolver::describe_failure(reply);
        outcome.unpublished = reply.reached && reply.status == 404;
        if (!outcome.error.empty()) return outcome;
        const auto releases = release_channel::parse_releases_json(reply.body, outcome.error);
        if (!outcome.error.empty()) return outcome;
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
        if (repo.empty() || repo.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-/") != repo.npos ||
            std::ranges::count(repo, '/') != 1 || repo.front() == '/' || repo.back() == '/') return false;
        const auto path = "/" + std::string(repo) + "/releases/download/";
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (const auto local = utils::http::fixture_origin(); !local.empty())
            return url.starts_with(local + path);
#endif
        return url.starts_with("https://github.com" + path);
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
