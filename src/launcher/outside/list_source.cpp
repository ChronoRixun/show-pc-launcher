#include "std_include.hpp"
#include "list_source.hpp"

#include "updater/release_index_keys.hpp"

#include <utils/flags.hpp>
#include <utils/http.hpp>
#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/test_instance.hpp>

namespace outside
{
    namespace
    {
        // A fixture build's test instance reads the list from its loopback fixture; any other test
        // instance never contacts the list host.
        std::string fixture_origin()
        {
#ifdef LAUNCHER_UPDATE_FIXTURE
            return utils::http::fixture_origin();
#else
            return {};
#endif
        }

        std::string list_base()
        {
            if (const auto local = fixture_origin(); !local.empty()) return local + "/releases/v1";
            return utils::test_instance::active() ? std::string{} : std::string(release_index_keys::base_url);
        }

        http_answer get(const std::string& url, const long seconds)
        {
            const auto local = fixture_origin();
            const auto result = utils::http::get_small(url, local.empty() ? std::string(release_index_keys::origin) : local, max_list_bytes, seconds);
            http_answer answer;
            if (!result || result->code != CURLE_OK)
            {
                answer.reach_error = !result ? "address refused" : result->code == CURLE_FILESIZE_EXCEEDED ?
                    "larger than allowed" : curl_easy_strerror(result->code);
                return answer;
            }
            answer.reached = true;
            answer.status = static_cast<unsigned>(result->response_code);
            answer.body = result->buffer;
            return answer;
        }

        const io& sources()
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
            static const io value{
                {}, // look_up() adds the request with its time limit
                list_base,
                []
                {
                    return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count());
                },
                []
                {
                    std::vector<release_index::public_key> keys{release_index_keys::current, release_index_keys::next};
#ifdef LAUNCHER_UPDATE_FIXTURE
                    if (!utils::http::fixture_origin().empty()) keys.push_back(release_index_keys::fixture);
#endif
                    return keys;
                },
                &seen,
                [](const std::string& line) { utils::logger::write("{}", line); },
            };
            return value;
        }
    }

    bool all_games()
    {
#ifdef LAUNCHER_OUTSIDE_ALL
        return true;
#else
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::test_instance::active()) return true;
#endif
        return false;
#endif
    }

    bool enabled()
    {
#ifdef LAUNCHER_UPDATE_FIXTURE
        if (utils::test_instance::active()) return true;
#endif
        return built_in();
    }

    offer look_up(const source& game, const std::string_view installed, const std::string_view launcher, const long seconds)
    {
        offer result;
        if (!enabled())
        {
            result.state = status::off;
            return result;
        }
        if (utils::flags::has_flag("offline"))
        {
            result.error = "Offline mode.";
            return result;
        }
        auto access = sources();
        access.get = [seconds](const std::string& url) { return get(url, seconds); };
        const auto list = fetch(access, result.error);
        return list ? choose(*list, game, installed, launcher) : result;
    }

    std::string file_url(const source& game, const release& value)
    {
        const auto local = fixture_origin();
        return download_url(game, value, local.empty() ? std::string_view("https://github.com") : std::string_view(local));
    }

    bool allowed_url(const source& game, const std::string_view url)
    {
        const auto local = fixture_origin();
        return release_channel::is_download_url(url, game.repo, local.empty() ? "https://github.com" : local);
    }
}
