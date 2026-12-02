#include "std_include.hpp"
#include "show26_preview.hpp"

#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "games/show26.hpp"
#include "show23/child_process.hpp"
#include "versioned_start.hpp"

#include <utils/flags.hpp>
#include <utils/named_mutex.hpp>
#include <utils/properties.hpp>
#include <utils/property_keys.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <thread>

namespace commands::show26_preview
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;
        using utils::string::path_to_utf8;
        using utils::string::utf8_to_path;
        using namespace std::chrono_literals;

        // The play script supplies network and input settings to its children. Ignore the caller's
        // Python configuration here, including for the server Python that the script starts.
        constexpr std::array server_environment{
            games::server_variable{L"PYTHONUTF8", L"1"},
            games::server_variable{L"PYTHONNOUSERSITE", L"1"},
            games::server_variable{L"PYTHONDONTWRITEBYTECODE", L"1"}};
        constexpr auto server_ignored_prefix = L"PYTHON";

        enum class task { none, setup, verify, cards, play };
        struct outcome
        {
            std::string message{}, log{};
        };
        struct selection
        {
            fs::path dump, runtime;
            std::string run_id, version, fingerprint;

            fs::path run() const { return runtime / "out" / ("launcher-" + run_id); }
        };

        std::mutex mutex;
        task active{};
        std::array<outcome, 5> results;
        const char* phase = "idle";
        std::jthread worker;

        std::string field(const rapidjson::Value& object, const char* key)
        {
            if (!object.IsObject()) return {};
            const auto item = object.FindMember(key);
            if (item == object.MemberEnd() || !item->value.IsString()) return {};
            return {item->value.GetString(), item->value.GetStringLength()};
        }

        void add_text(rapidjson::Value& value, const char* key, std::string_view text,
            rapidjson::Document::AllocatorType& allocator)
        {
            value.AddMember(rapidjson::StringRef(key),
                rapidjson::Value(text.data() ? text.data() : "", static_cast<rapidjson::SizeType>(text.size()), allocator),
                allocator);
        }

        fs::path data_root() { return utils::properties::get_appdata_path(); }

        selection read_selection()
        {
            const auto bytes = versions::read_record(data_root() / "user" / "show26.json");
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag>(bytes.data(), bytes.size());
            const auto id = field(doc, "run");
            if (id.size() != 16 || id.find_first_not_of("0123456789abcdef") != id.npos) return {};
            return {utf8_to_path(field(doc, "dump")), utf8_to_path(field(doc, "runtime")), id,
                field(doc, "version"), field(doc, "fingerprint")};
        }

        bool save_selection(const selection& value)
        {
            const auto parent = paths::ensure_directory(data_root() / "user");
            rapidjson::Document doc(rapidjson::kObjectType);
            auto& a = doc.GetAllocator();
            add_text(doc, "dump", path_to_utf8(value.dump), a);
            add_text(doc, "runtime", path_to_utf8(value.runtime), a);
            add_text(doc, "run", value.run_id, a);
            add_text(doc, "version", value.version, a);
            add_text(doc, "fingerprint", value.fingerprint, a);
            rapidjson::StringBuffer output;
            rapidjson::Writer<rapidjson::StringBuffer> write(output);
            doc.Accept(write);
            return paths::atomically_write(parent, "show26.json", {output.GetString(), output.GetSize()});
        }

        bool overlaps(const fs::path& a, const fs::path& b)
        {
            return paths::contains(a, b) || paths::contains(b, a);
        }

        bool same_path(const fs::path& a, const fs::path& b)
        {
            return paths::contains(a, b) && paths::contains(b, a);
        }

        bool prepared(const selection& selected)
        {
            if (selected.run_id.empty()) return false;
            const auto stamp = versions::read_record(selected.run() / "preview26.json", 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag>(stamp.data(), stamp.size());
            if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return false;
            const auto& inputs = doc["inputs"];
            const auto h2h = inputs.FindMember("h2h");
            return field(inputs, "title") == show26::title_id && field(inputs, "version") == show26::game_version &&
                h2h != inputs.MemberEnd() && h2h->value.IsFalse() &&
                same_path(utf8_to_path(field(inputs, "dump")), selected.dump);
        }

        bool regular(const fs::path& path)
        {
            const auto entry = paths::inspect(path);
            return entry.error == paths::path_error::none && entry.present && !entry.directory && entry.links == 1;
        }

        bool prepared_images(const selection& selected)
        {
            return regular(selected.run() / "app.exe") && regular(selected.run() / "app-online.exe");
        }

        std::string diagnostic(const fs::path& log, std::string_view prefix)
        {
            std::ifstream file(log, std::ios::binary | std::ios::ate);
            const auto size = file.tellg();
            if (size < 0) return {};
            file.seekg(std::max<std::streamoff>(0, static_cast<std::streamoff>(size) - 8192));
            std::string result;
            for (std::string line; std::getline(file, line);)
            {
                if (!line.starts_with(prefix)) continue;
                if (line.ends_with('\r')) line.pop_back();
                result = line;
            }
            return result;
        }

        outcome invoke(const show26::package& runtime, const fs::path& script,
            std::span<const std::wstring> args, std::stop_token stop_token, bool play = false)
        {
            if (stop_token.stop_requested()) return {};
            const auto logs = paths::ensure_directory(data_root() / "logs" / "show26");
            if (logs.error != paths::path_error::none || !logs.directory) return {"Could not create the Show 26 log folder."};
            const auto log = logs.path / (versions::request_id() + ".log");
            SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
            const paths::handle output(CreateFileW(paths::extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherited,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &inherited, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            std::vector<std::wstring> command{L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", script.native()};
            command.insert(command.end(), args.begin(), args.end());
            std::vector<show23::environment_entry> environment;
            for (const auto& [name, value] : server_environment) environment.emplace_back(name, value);
            // Keep script scratch files on the validated launcher side of the dump boundary.
            environment.emplace_back(L"TEMP", logs.path.native());
            environment.emplace_back(L"TMP", logs.path.native());
            show23::child_process child;
            const auto log_path = path_to_utf8(log);
            if (!input || !output || !child.start(runtime.python, runtime.root, command, input.get(), output.get(),
                true, environment, server_ignored_prefix)) return {"Could not start the Show 26 package's bundled Python.", log_path};

            if (play)
            {
                std::lock_guard lock(mutex);
                if (!stop_token.stop_requested()) phase = "playing";
            }
            while (child.running() && !stop_token.stop_requested()) std::this_thread::sleep_for(100ms);
            if (stop_token.stop_requested())
            {
                child.stop();
                return {};
            }
            if (child.exit_code() == 0) return {};
            const auto detail = diagnostic(log, script == runtime.prepare ? "Prepare failed:" : "Play failed:");
            return {detail.empty() ? "The Show 26 preview command failed. See its log." : detail, log_path};
        }

        outcome perform(task operation, const fs::path& requested_dump, const fs::path& requested_runtime,
            const std::wstring& mode, bool fresh_run, std::stop_token stop_token)
        {
            // A preview package can be shared by launcher installs. Serialize operations that use
            // its card cache or the preview server's fixed loopback ports.
            static utils::named_mutex lease("show26-preview-activity");
            std::unique_lock activity(lease, std::try_to_lock);
            if (!activity) return {"Show 26 is already in use."};

            auto selected = read_selection();
            const auto dump = paths::inspect(operation == task::setup ? requested_dump : selected.dump);
            if (!dump.directory || dump.error != paths::path_error::none) return {"Choose the unpacked PS5 app0 folder."};
            const auto runtime = show26::read_package(operation == task::setup ? requested_runtime : selected.runtime);
            if (!runtime.error.empty()) return {runtime.error};
            const auto root = paths::inspect(runtime.root);
            const auto data = paths::inspect(data_root());
            if (root.error != paths::path_error::none || data.error != paths::path_error::none ||
                overlaps(dump.path, root.path) || overlaps(dump.path, data.path) || overlaps(data.path, root.path))
                return {"Choose an app0 folder and a Show 26 package outside each other and outside the launcher data folder."};
            if (operation != task::setup && runtime.fingerprint != selected.fingerprint)
                return {"The Show 26 package changed. Run Set up again to use it."};

            const auto card_list = runtime.root / "server" / "card_import26.py";
            const auto card_art = runtime.root / "server" / "card_art26.py";
            const auto card_packages = runtime.root / "server" / "card_art_runtime.py";
            const auto error = operation == task::cards
                ? show26::verify_package(runtime, {card_list, card_art, card_packages})
                : show26::verify_package(runtime);
            if (!error.empty()) return {error};
            if (stop_token.stop_requested()) return {};

            if (operation == task::setup && (fresh_run || !same_path(selected.dump, dump.path) ||
                !same_path(selected.runtime, runtime.root) || selected.fingerprint != runtime.fingerprint))
                selected = {dump.path, runtime.root, versions::request_id(), runtime.version, runtime.fingerprint};

            if (selected.run_id.empty()) return {"Could not allocate a new Show 26 run folder."};
            const auto run = selected.run();
            {
                const auto output = paths::inspect(run, true);
                if (output.error != paths::path_error::none || (output.present && !output.directory))
                    return {"The preview run folder has an unexpected link or is unavailable."};
                // Preparation can replace an empty directory. Release the leaf pin before calling it.
            }
            if (operation != task::setup && !prepared(selected))
                return {"The prepared preview is missing or has changed. Run Set up again."};

            if (operation != task::play)
            {
                std::vector<std::wstring> args{dump.path.native(), run.native()};
                if (operation == task::cards) args.emplace_back(L"--fetch-card-art");
                const auto result = invoke(runtime, runtime.prepare, args, stop_token);
                if (!result.message.empty() || stop_token.stop_requested()) return result;
                if (!prepared(selected) || !prepared_images(selected))
                    return {"Preparation did not produce a valid Show 26 run."};
                if (operation == task::cards) return {"Card data and pictures are ready."};
                if (operation == task::setup)
                {
                    if (!save_selection(selected)) return {"The preview was prepared, but its location could not be saved."};
                    return {"The Show 26 preview is ready."};
                }
                return {"The Show 26 package and prepared files verified."};
            }

            const std::array check{std::wstring(L"--dry-run"), std::wstring(L"--run"), run.native(), mode};
            const auto validated = invoke(runtime, runtime.play, check, stop_token);
            if (!validated.message.empty() || stop_token.stop_requested()) return validated;
            const std::array args{std::wstring(L"--run"), run.native(), mode};
            return invoke(runtime, runtime.play, args, stop_token, true);
        }

        bool begin(task operation, fs::path dump = {}, fs::path runtime = {}, std::wstring mode = {},
            bool fresh_run = false)
        {
            if (active != task::none || !versioned_start::unlocked()) return false;
            if (worker.joinable()) worker.join();
            worker = std::jthread([operation, dump = std::move(dump), runtime = std::move(runtime),
                mode = std::move(mode), fresh_run]
                (const std::stop_token stop_token)
            {
                outcome completed;
                try { completed = perform(operation, dump, runtime, mode, fresh_run, stop_token); }
                catch (const std::exception&) { completed.message = "Could not complete the Show 26 preview operation."; }

                std::lock_guard lock(mutex);
                results[static_cast<std::size_t>(operation)] = std::move(completed);
                active = task::none;
                phase = "idle";
            });
            active = operation;
            results[static_cast<std::size_t>(operation)] = {};
            if (operation == task::play) phase = "preparing";
            return true;
        }

        void reply(task operation, rapidjson::Document& response, std::string_view refusal = {})
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            const auto& report = results[static_cast<std::size_t>(operation)];
            response.AddMember("busy", refusal.empty() && active == operation, a);
            add_text(response, "message", refusal.empty() ? report.message : refusal, a);
            add_text(response, "log", refusal.empty() ? report.log : "", a);
        }

        void status(rapidjson::Document& response)
        {
            const auto selected = read_selection();
            const auto ready_marker = prepared(selected);
            const auto runtime = ready_marker ? show26::read_package(selected.runtime) : show26::package{};
            const bool ready = ready_marker && runtime.error.empty() && runtime.fingerprint == selected.fingerprint &&
                prepared_images(selected);
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("ready", ready, a);
            response.AddMember("setUp", ready_marker, a);
            response.AddMember("gameMissing", !selected.run_id.empty() && !ready_marker, a);
            response.AddMember("busy", active != task::none, a);
            add_text(response, "version", show26::game_version, a);
            add_text(response, "runtimeVersion", selected.version, a);
            add_text(response, "runtimePath", path_to_utf8(selected.runtime), a);
            add_text(response, "sourcePath", path_to_utf8(selected.dump), a);
            if (ready_marker && !ready)
                add_text(response, "runtimeError", runtime.error.empty() ? "Run Verify Files or Set up again." : runtime.error, a);
        }
    }

    bool busy() { std::lock_guard lock(mutex); return active != task::none; }
    bool playing() { std::lock_guard lock(mutex); return active == task::play; }

    void stop()
    {
        {
            std::lock_guard lock(mutex);
            worker.request_stop();
        }
        if (worker.joinable()) worker.join();
    }

    void append_tile(rapidjson::Document& games)
    {
        std::lock_guard lock(mutex);
        auto& a = games.GetAllocator();
        rapidjson::Value tile(rapidjson::kObjectType);
        add_text(tile, "key", show26::key, a);
        add_text(tile, "displayName", show26::title, a);
        add_text(tile, "titleId", show26::title_id, a);
        add_text(tile, "playableVersion", show26::game_version, a);
        const auto selected = read_selection();
        add_text(tile, "state", active == task::play ? "playing" : active == task::setup ? "settingUp" :
            prepared(selected) ? "setUp" : selected.run_id.empty() ? "notSetUp" : "missing", a);
        rapidjson::Value art(rapidjson::kObjectType);
        add_text(art, "card", "show26-card.png", a);
        add_text(art, "banner", "show23-banner.png", a);
        add_text(art, "thumb", "show26-thumb.png", a);
        tile.AddMember("art", art, a);
        rapidjson::Value features(rapidjson::kObjectType);
        features.AddMember("preview", true, a);
        features.AddMember("versus", false, a);
        tile.AddMember("features", features, a);

        rapidjson::Value commands(rapidjson::kObjectType);
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
            {"status", "get-show26"}, {"setup", "setup-show26"}, {"setupStatus", "get-show26-setup"},
            {"verify", "verify-show26"}, {"verifyStatus", "get-show26-verify"},
            {"cards", "fetch-show26-cards"}, {"cardsStatus", "get-show26-cards"},
            {"play", "play-show26"}, {"playStatus", "get-show26-play"}, {"stopPlay", "stop-show26-play"}})
            add_text(commands, name, value, a);
        tile.AddMember("commands", commands, a);
        games.PushBack(tile, a);
    }

    void register_commands(cef::cef_ui& ui)
    {
        constexpr auto blocked = "Show 26 is busy or the launcher is still starting.";
        ui.add_command("get-show26", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            status(response);
        });
        ui.add_command("setup-show26", [](const auto& request, auto& response)
        {
            std::lock_guard lock(mutex);
            const bool fresh = request.IsObject() && request.HasMember("freshRun") && request["freshRun"].IsTrue();
            const auto started = begin(task::setup, utf8_to_path(field(request, "dump")),
                utf8_to_path(field(request, "runtime")), {}, fresh);
            reply(task::setup, response, started ? "" : blocked);
        });
        ui.add_command("verify-show26", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            reply(task::verify, response, begin(task::verify) ? "" : blocked);
        });
        ui.add_command("fetch-show26-cards", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            if (utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true")
                reply(task::cards, response, "Card downloads are disabled in launcher offline mode.");
            else reply(task::cards, response, begin(task::cards) ? "" : blocked);
        });
        for (const auto& [name, operation] : {
            std::pair{"get-show26-setup", task::setup}, {"get-show26-verify", task::verify}, {"get-show26-cards", task::cards}})
        {
            ui.add_command(name, [operation](const auto&, auto& response)
            {
                std::lock_guard lock(mutex);
                reply(operation, response);
            });
        }
        ui.add_command("play-show26", [](const auto& request, auto& response)
        {
            const auto mode = field(request, "mode");
            std::lock_guard lock(mutex);
            response.SetBool((mode == "offline" || mode == "online") &&
                begin(task::play, {}, {}, utils::string::convert(mode)));
        });
        ui.add_command("get-show26-play", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            reply(task::play, response);
            add_text(response, "phase", phase, response.GetAllocator());
        });
        ui.add_command("stop-show26-play", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            response.SetBool(active == task::play);
            if (active != task::play) return;
            phase = "stopping";
            worker.request_stop();
        });
    }
}
