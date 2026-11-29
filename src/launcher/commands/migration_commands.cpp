#include "std_include.hpp"
#include "migration_commands.hpp"
#include "cef/cef_ui.hpp"
#include "migration/import.hpp"
#include "updater/launcher_update.hpp"
#include "updater/release_source.hpp"

#include <utils/logger.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <chrono>
#include <thread>

namespace commands::migration_commands
{
    namespace
    {
        using namespace std::chrono_literals;
        // The bridge release starts this launcher and then closes: an import it asked for waits this
        // long for the show23-pc launcher to end before it reports that it is still running.
        constexpr auto old_launcher_wait = 60s;

        struct import_state
        {
            hooks game;
            std::mutex mutex;
            bool busy{}, waiting{};
            std::string last; // the last report, as JSON
            std::vector<migration::source_choice> candidates; // the last look for show23-pc folders
            std::atomic_bool active{}, stop{};
            std::jthread worker;
        };

        import_state& state()
        {
            static import_state value;
            return value;
        }

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            return field != value.MemberEnd() && field->value.IsString() ?
                std::string(field->value.GetString(), field->value.GetStringLength()) : std::string{};
        }

        bool flag(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return false;
            const auto field = value.FindMember(key);
            return field != value.MemberEnd() && field->value.IsTrue();
        }

        rapidjson::Value text(const std::string& value, rapidjson::Document::AllocatorType& allocator)
        {
            return rapidjson::Value(value.data(), static_cast<rapidjson::SizeType>(value.size()), allocator);
        }

        std::filesystem::path root() { return utils::properties::get_appdata_path(); }

        // %LOCALAPPDATA%, where a non-portable show23-pc keeps its data. A test instance never looks at
        // the real one; a fixture build can point it at a test folder.
        std::optional<std::filesystem::path> local_base()
        {
            if (utils::test_instance::active())
            {
#ifdef LAUNCHER_UPDATE_FIXTURE
                wchar_t buffer[MAX_PATH]{};
                const auto size = GetEnvironmentVariableW(L"LAUNCHER_FIXTURE_LOCALAPPDATA", buffer, MAX_PATH);
                if (size && size < MAX_PATH) return std::filesystem::path(buffer);
#endif
                return std::nullopt;
            }
            try { return utils::properties::get_local_root().parent_path(); }
            catch (...) { return std::nullopt; }
        }

        // Every show23-pc data folder there is, each checked: Import without a chosen folder takes the
        // first one that can be imported (migration::pick_source).
        std::vector<migration::source_choice> candidates()
        {
            return migration::source_candidates(root(), utils::properties::get_portable_root(),
                                                std::string(migration::old_root_name) + utils::test_instance::suffix(),
                                                local_base(), launcher_update::running_version());
        }

        migration::target target()
        {
            migration::target into;
            into.root = root();
            into.load = [](const std::string& key) { return utils::properties::load(key); };
            into.store = [](const std::string& key, const std::string& value)
            {
                utils::properties::store(key, value);
                return utils::properties::load(key) == value;
            };
            into.channel = [] { return std::string(release_channel::channel_name(release_source::current_channel())); };
            into.set_channel = [](const std::string& value)
            {
                return launcher_update::channel_changed(release_channel::parse_channel(value));
            };
            return into;
        }

        void start(std::filesystem::path source, const bool automatic, const bool replace)
        {
            auto& s = state();
            s.busy = true;
            s.waiting = automatic;
            s.worker = std::jthread([source = std::move(source), automatic, replace]
            {
                auto& s = state();
                migration::report result;
                try
                {
                    const auto until = std::chrono::steady_clock::now() + old_launcher_wait;
                    while (automatic && !s.stop && migration::old_launcher_running() &&
                           std::chrono::steady_clock::now() < until)
                        std::this_thread::sleep_for(250ms);
                    {
                        std::lock_guard lock(s.mutex);
                        s.waiting = false;
                    }
                    // Set before the tile is asked: a Play or Setup that starts after this sees it.
                    s.active = true;
                    if (s.stop || !s.game.idle || !s.game.idle())
                    {
                        result.source = source;
                        result.problem = "busy";
                    }
                    else
                    {
                        migration::options how;
                        how.launcher_version = launcher_update::running_version();
                        how.replace_install = replace;
                        result = migration::run(source, target(), how);
                    }
                }
                catch (const std::exception& error)
                {
                    result.source = source;
                    result.problem = "write";
                    result.detail = error.what();
                }
                s.active = false;
                utils::logger::write("import from show23-pc: {} {}", result.problem.empty() ? "done" : result.problem,
                                     result.detail);
                if (result && s.game.changed) s.game.changed();
                std::lock_guard lock(s.mutex);
                s.last = migration::to_json(result);
                s.busy = false;
            });
        }
    }

    bool active() { return state().active.load(); }

    void stop_workers()
    {
        auto& s = state();
        s.stop = true;
        if (s.worker.joinable()) s.worker.join();
    }

    void register_commands(cef::cef_ui& cef_ui, hooks game)
    {
        state().game = std::move(game);

        cef_ui.add_command("get-import-show23-pc", [](const auto&, rapidjson::Document& response)
        {
            auto& s = state();
            const auto here = root();
            const auto requested = migration::read_request(here);
            // Looked at again whenever no import runs; while one does, the page polls and the last look stands.
            std::vector<migration::source_choice> all;
            {
                std::unique_lock lock(s.mutex);
                if (s.busy) all = s.candidates;
                else
                {
                    lock.unlock();
                    all = candidates();
                    lock.lock();
                    s.candidates = all;
                }
            }
            const auto found = migration::pick_source(all);
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto path = [&](const std::filesystem::path& value) { return text(utils::string::path_to_utf8(value), a); };
            std::lock_guard lock(s.mutex);
            response.AddMember("busy", s.busy, a);
            response.AddMember("waiting", s.waiting, a);
            response.AddMember("requested", requested.has_value(), a);
            const auto done = migration::imported(here);
            response.AddMember("imported", done, a);
            response.AddMember("pending", requested.has_value() && !done, a);
            // The folder Import would use, the install it names, and what an import of it would refuse.
            response.AddMember("source", path(found ? found->root : std::filesystem::path{}), a);
            response.AddMember("origin", text(found ? found->origin : std::string{}, a), a);
            response.AddMember("install", path(found ? found->install : std::filesystem::path{}), a);
            response.AddMember("problem", text(found ? found->problem : std::string{}, a), a);
            response.AddMember("detail", text(found ? found->detail : std::string{}, a), a);
            rapidjson::Value list(rapidjson::kArrayType);
            for (const auto& candidate : all)
            {
                rapidjson::Value row(rapidjson::kObjectType);
                row.AddMember("source", path(candidate.root), a);
                row.AddMember("origin", text(candidate.origin, a), a);
                row.AddMember("install", path(candidate.install), a);
                row.AddMember("problem", text(candidate.problem, a), a);
                row.AddMember("detail", text(candidate.detail, a), a);
                list.PushBack(row, a);
            }
            response.AddMember("candidates", list, a);
            response.AddMember("oldLauncher", migration::old_launcher_running(), a);
            rapidjson::Document last;
            if (!s.last.empty() && !last.Parse(s.last).HasParseError())
                response.AddMember("result", rapidjson::Value(last, a), a);
            else
                response.AddMember("result", rapidjson::Value(rapidjson::kNullType), a);
        });

        cef_ui.add_command("import-show23-pc", [](const rapidjson::Value& request, rapidjson::Document& response)
        {
            auto& s = state();
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto refuse = [&](const char* reason)
            {
                response.AddMember("started", false, a);
                response.AddMember("blocked", rapidjson::StringRef(reason), a);
            };
            std::lock_guard lock(s.mutex);
            if (s.busy) return refuse("busy");
            const auto automatic = flag(request, "automatic");
            const auto folder = string(request, "folder");
            std::filesystem::path source;
            if (automatic)
            {
                // Only what migrate-from.txt names, and only once.
                const auto requested = migration::read_request(root());
                if (!requested || migration::imported(root())) return refuse("done");
                source = *requested;
            }
            else if (!folder.empty())
            {
                const auto picked = migration::data_root(utils::string::utf8_to_path(folder));
                if (!picked) return refuse("source");
                source = *picked;
            }
            else if (const auto found = migration::pick_source(candidates())) source = found->root;
            else return refuse("source");
            if (s.worker.joinable()) s.worker.join();
            try { start(std::move(source), automatic, flag(request, "replace")); }
            catch (...)
            {
                s.busy = s.waiting = false;
                return refuse("busy");
            }
            response.AddMember("started", true, a);
        });
    }
}
