#include "std_include.hpp"
#include "show26_preview.hpp"

#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "games/show26.hpp"
#include "games/show26_card_progress.hpp"
#include "show23/child_process.hpp"
#include "show23/player_name.hpp"
#include "tools/checked_download.hpp"
#include "updater/game_channel.hpp"
#include "updater/launcher_update.hpp"
#include "updater/release_source.hpp"
#include "updater/show26_packages.hpp"
#include "versioned_start.hpp"

#include <utils/flags.hpp>
#include <utils/http.hpp>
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
        namespace packages = show26_packages;
        using release_channel::channel;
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

        enum class task { none, setup, verify, cards, play, check, download };
        enum class step { check, download, verify, prepare, carry, finish };
        struct outcome
        {
            std::string message{}, log{}, confirm_fresh{}, previous_version{};
            bool cards_complete{};
        };
        struct selection
        {
            fs::path dump, runtime;
            std::string run_id, version, fingerprint;

            fs::path run() const { return runtime / "out" / ("launcher-" + run_id); }
        };

        std::mutex mutex;
        task active{};
        std::array<outcome, 7> results;
        const char* phase = "idle";
        step setup_step{};
        bool setup_done{}, setup_cancelled{}, setup_carry{};
        const char* cards_result = "";
        show23::card_progress cards_progress;
        std::optional<std::uint64_t> pictures_saved;
        std::chrono::steady_clock::time_point cards_started;
        std::uint64_t bytes_done{}, bytes_total{};
        std::optional<std::uint64_t> kept_bytes;
        std::optional<channel> checked_channel;
        std::optional<packages::offer> offered_package;
        std::string channel_error;
        bool unpublished{};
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
        fs::path cache_root() { return game_channel::packages_root(); }
        std::string launcher_version() { return launcher_update::running_version(); }

        bool offline()
        {
            return utils::flags::has_flag("offline") || utils::properties::load(property_keys::OFFLINE_MODE) == "true";
        }

        constexpr auto channel_property = "show26-runtime-channel";

        std::string channel_setting()
        {
            const auto value = utils::properties::load(channel_property).value_or("");
            return value == "stable" || value == "beta" ? value : std::string{};
        }

        channel selected_channel()
        {
            const auto setting = channel_setting();
            return setting.empty() ? release_source::current_channel() : release_channel::parse_channel(setting);
        }

        struct feed_result
        {
            std::optional<packages::offer> offer;
            std::string error;
            bool unpublished{};
        };

        feed_result check_feed(const channel selected, const std::stop_token stop)
        {
            if (offline() || stop.stop_requested()) return {};
            const std::string repo = "ChronoRixun/show26-pc";
            const auto release = release_source::resolve_asset(repo, selected, packages::set_file);
            if (!release.chosen) return {{}, release.error, release.unpublished};
            const auto& chosen = *release.chosen;
            const auto url_for = [&](const std::string& name, const std::uint64_t limit)
            {
                const auto* asset = chosen.find(name);
                if (!asset || !asset->size || asset->size > limit || !release_source::allowed_download_url(asset->url, repo))
                    return std::string{};
                return release_source::file_url(repo, chosen, name);
            };
            const auto index_url = url_for(packages::set_file, packages::manifest_limit);
            if (index_url.empty()) return {{}, "The release has no usable show26-set.json."};
            std::string json;
            const auto response = utils::http::get_data_stream(index_url, {}, {}, {},
                [&](const char* bytes, std::size_t count)
                {
                    if (count > packages::manifest_limit - json.size()) return false;
                    json.append(bytes, count);
                    return true;
                }, [&] { return stop.stop_requested(); }, 20, 0);
            if (!response || response->code != CURLE_OK || response->response_code != 200 ||
                json.size() != chosen.find(packages::set_file)->size)
                return {{}, "Could not download show26-set.json."};
            auto set = packages::parse(json);
            if (!set) return {{}, "Expected a schema 1 show26-set.json with unique, known fields."};
            if (auto error = packages::offer_error(*set, chosen, selected, launcher_version()); !error.empty())
                return {{}, std::move(error)};
            auto zip = url_for(set->name, set->size);
            if (zip.empty()) return {{}, "The Show 26 ZIP URL does not match the release repository."};
            return {packages::offer{std::move(*set), std::move(json), std::move(zip)}};
        }

        void store_check(channel selected, feed_result result)
        {
            std::lock_guard lock(mutex);
            checked_channel = selected;
            offered_package = std::move(result.offer);
            channel_error = std::move(result.error);
            unpublished = result.unpublished;
        }

        void advance(step next)
        {
            std::lock_guard lock(mutex);
            setup_step = next;
        }

        packages::result fetch_package(const packages::offer& offer, const fs::path& current, const std::stop_token stop,
                                       const bool setup)
        {
            if (setup) advance(step::download);
            const auto result = packages::fetch(cache_root(), offer, offline(), current, {
                [](const auto done, const auto total)
                {
                    std::lock_guard lock(mutex);
                    bytes_done = done;
                    bytes_total = total;
                }, [&] { return stop.stop_requested() || offline(); },
                [setup] { if (setup) advance(step::verify); }
            }, checked_download::download_file);
            const auto used = packages::kept_bytes(cache_root());
            std::lock_guard lock(mutex);
            kept_bytes = used;
            return result;
        }

        rapidjson::Document selection_record()
        {
            const auto bytes = versions::read_record(data_root() / "user" / "show26.json", 1024 * 1024);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            return doc;
        }

        selection selection_from(const rapidjson::Value& value)
        {
            const auto id = field(value, "run");
            if (id.size() != 16 || id.find_first_not_of("0123456789abcdef") != id.npos) return {};
            return {utf8_to_path(field(value, "dump")), utf8_to_path(field(value, "runtime")), id,
                field(value, "version"), field(value, "fingerprint")};
        }

        selection read_selection() { return selection_from(selection_record()); }

        selection read_previous(const std::string& version)
        {
            const auto doc = selection_record();
            if (!doc.IsObject() || !doc.HasMember("history") || !doc["history"].IsObject()) return {};
            const auto entry = doc["history"].FindMember(version.c_str());
            return entry == doc["history"].MemberEnd() ? selection{} : selection_from(entry->value);
        }

        bool save_selection(const selection& value)
        {
            const auto parent = paths::ensure_directory(data_root() / "user");
            rapidjson::Document doc(rapidjson::kObjectType);
            auto& a = doc.GetAllocator();
            const auto write = [&](rapidjson::Value& object, const selection& selected)
            {
                add_text(object, "dump", path_to_utf8(selected.dump), a);
                add_text(object, "runtime", path_to_utf8(selected.runtime), a);
                add_text(object, "run", selected.run_id, a);
                add_text(object, "version", selected.version, a);
                add_text(object, "fingerprint", selected.fingerprint, a);
            };
            auto previous = selection_record();
            rapidjson::Value history(rapidjson::kObjectType);
            if (previous.IsObject() && previous.HasMember("history") && previous["history"].IsObject())
                history.CopyFrom(previous["history"], a);
            const auto prior = selection_from(previous);
            if (!prior.run_id.empty() && versions::valid_version(prior.version) && prior.version != value.version)
            {
                history.RemoveMember(prior.version.c_str());
                rapidjson::Value item(rapidjson::kObjectType);
                write(item, prior);
                rapidjson::Value key(prior.version.c_str(), a);
                history.AddMember(key, item, a);
            }
            history.RemoveMember(value.version.c_str());
            doc.AddMember("history", history, a);
            write(doc, value);
            rapidjson::StringBuffer output;
            rapidjson::Writer<rapidjson::StringBuffer> writer(output);
            doc.Accept(writer);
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

        bool managed_package(const fs::path& root, std::string_view version)
        {
            return !root.empty() && packages::cached(cache_root(), version).has_value() &&
                same_path(root, packages::folder(cache_root(), version));
        }

        std::string check_dump(const fs::path& dump)
        {
            auto metadata = versions::read_record(dump / "sce_sys" / "param.json", 1024 * 1024);
            if (metadata.starts_with("\xef\xbb\xbf")) metadata.erase(0, 3);
            rapidjson::Document doc;
            doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(metadata.data(), metadata.size());
            if (field(doc, "titleId") != show26::title_id || field(doc, "contentVersion") != show26::game_version)
                return "Choose the PS5 app0 folder for PPSA30630, version 01.018.000 (see sce_sys/param.json).";
            const auto executable = paths::inspect(dump / "eboot.bin");
            if (executable.error != paths::path_error::none || !executable.present || executable.directory)
                return "The PS5 app0 folder is missing eboot.bin.";
            return {};
        }

        packages::result setup_package(const selection& current, const fs::path& requested,
                                       const std::string& version, const std::stop_token stop)
        {
            if (!requested.empty()) return {requested, {}};
            const auto root = cache_root();
            const auto channel = selected_channel();
            const auto launcher = launcher_version();
            if (!version.empty())
            {
                const auto cached = packages::cached(root, version);
                if (!cached || (channel == release_channel::channel::stable && cached->set.channel != channel) ||
                    release_channel::compare(launcher, cached->set.min_launcher) < 0)
                    return {{}, "The selected Show 26 package is no longer available on this channel."};
                return {packages::folder(root, version), {}};
            }
            if (!current.runtime.empty() && show26::read_package(current.runtime).error.empty())
                return {current.runtime, {}};
            if (const auto cached = packages::newest(root, channel, launcher))
                return {packages::folder(root, cached->set.version), {}};
            if (offline())
                return {{}, "No Show 26 package is available offline. Choose an extracted package folder."};
            advance(step::download);
            auto checked = check_feed(channel, stop);
            auto offer = checked.offer;
            auto error = checked.error;
            store_check(channel, std::move(checked));
            if (stop.stop_requested()) return {{}, "cancelled"};
            if (!offer)
                return {{}, error.empty() ? "No Show 26 package is published for this channel." : std::move(error)};
            return fetch_package(*offer, current.runtime, stop, true);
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

        bool carried(const fs::path& run)
        {
            const auto bytes = versions::read_record(run / "carry-over.json", 1024 * 1024);
            rapidjson::Document receipt;
            receipt.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
            return receipt.IsObject() && field(receipt, "result") == "ok" &&
                std::count_if(receipt.MemberBegin(), receipt.MemberEnd(), [](const auto& member)
                {
                    return std::string_view(member.name.GetString(), member.name.GetStringLength()) == "result";
                }) == 1;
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
            std::span<const std::wstring> args, std::stop_token stop_token, task operation = task::none,
            bool keep_log = false)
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
            std::optional<show26::card_download_progress> progress;
            paths::handle reader;
            if (operation == task::cards && output)
            {
                progress.emplace(runtime.root);
                reader = paths::handle(CreateFileW(paths::extended(log).c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            }
            std::vector<std::wstring> command{L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", script.native()};
            command.insert(command.end(), args.begin(), args.end());
            std::vector<show23::environment_entry> environment;
            for (const auto& [name, value] : server_environment) environment.emplace_back(name, value);
            if (operation == task::play)
                environment.push_back(show26::player_name_environment(show23::load_player_name().name));
            // Keep script scratch files on the validated launcher side of the dump boundary.
            environment.emplace_back(L"TEMP", logs.path.native());
            environment.emplace_back(L"TMP", logs.path.native());
            show23::child_process child;
            const auto log_path = path_to_utf8(log);
            if (!input || !output || !child.start(runtime.python, runtime.root, command, input.get(), output.get(),
                true, environment, server_ignored_prefix)) return {"Could not start the Show 26 package's bundled Python.", log_path};

            if (operation == task::play)
            {
                std::lock_guard lock(mutex);
                if (!stop_token.stop_requested()) phase = "playing";
            }
            const auto follow_cards = [&](bool finished)
            {
                if (!progress) return;
                if (reader)
                {
                    // Read new bytes only. Keep each poll bounded even if a package logs verbosely.
                    std::array<char, 4096> bytes{};
                    DWORD count{};
                    for (unsigned block = 0; block < 32 &&
                        ReadFile(reader.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count; ++block)
                        progress->append({bytes.data(), count});
                }
                if (finished) progress->finish();
                else progress->sample();
                std::lock_guard lock(mutex);
                cards_progress = progress->contract();
                pictures_saved = progress->pictures_saved();
            };
            while (child.running() && !stop_token.stop_requested())
            {
                follow_cards(false);
                std::this_thread::sleep_for(100ms);
            }
            if (stop_token.stop_requested())
            {
                child.stop();
                return {};
            }
            follow_cards(true);
            if (child.exit_code() == 0) return {{}, keep_log ? log_path : ""};
            const auto detail = diagnostic(log, script == runtime.prepare ? "Prepare failed:" : "Play failed:");
            return {detail.empty() ? "The Show 26 preview command failed. See its log." : detail, log_path};
        }

        outcome perform(task operation, const fs::path& requested_dump, const fs::path& requested_runtime,
            const std::wstring& mode, bool fresh_run, const std::string& version, const std::string& consent,
            std::stop_token stop_token)
        {
            if (operation == task::check)
            {
                const auto selected = selected_channel();
                store_check(selected, check_feed(selected, stop_token));
                return {};
            }
            // A preview package can be shared by launcher installs. Serialize operations that use
            // its cache, prepared runs or the preview server's fixed loopback ports.
            static utils::named_mutex lease("show26-preview-activity");
            std::unique_lock activity(lease, std::try_to_lock);
            if (!activity) return {"Show 26 is already in use."};

            auto selected = read_selection();
            if (operation == task::download)
            {
                std::optional<packages::offer> offer;
                {
                    std::lock_guard lock(mutex);
                    offer = offered_package;
                }
                return {fetch_package(*offer, selected.runtime, stop_token, false).error};
            }
            const auto dump = paths::inspect(operation == task::setup ? requested_dump : selected.dump);
            if (!dump.directory || dump.error != paths::path_error::none) return {"Choose the PS5 app0 folder."};
            const auto data = paths::inspect(data_root());
            if (data.error != paths::path_error::none || overlaps(dump.path, data.path))
                return {"Choose a PS5 app0 folder outside the launcher data folder."};
            auto runtime_path = selected.runtime;
            if (operation == task::setup)
            {
                if (auto error = check_dump(dump.path); !error.empty()) return {std::move(error)};
                const auto source = setup_package(selected, requested_runtime, version, stop_token);
                if (!source.error.empty()) return {source.error};
                runtime_path = source.package;
                advance(step::verify);
            }
            const auto runtime = show26::read_package(runtime_path);
            if (!runtime.error.empty()) return {runtime.error};
            const auto root = paths::inspect(runtime.root);
            if (root.error != paths::path_error::none || overlaps(dump.path, root.path) ||
                (overlaps(data.path, root.path) && !managed_package(root.path, runtime.version)))
                return {"Choose a Show 26 package folder outside the PS5 app0 and launcher data folders."};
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
            fs::path carry_from;
            if (operation == task::setup)
            {
                advance(step::prepare);
                const auto matches = [&](const selection& previous)
                {
                    return !previous.run_id.empty() && same_path(previous.runtime, runtime.root) &&
                        previous.fingerprint == runtime.fingerprint;
                };
                if (fresh_run || !matches(selected) || !same_path(selected.dump, dump.path))
                {
                    const auto previous = read_previous(runtime.version);
                    const bool changing_version = !selected.run_id.empty() && runtime.version != selected.version;
                    if (!fresh_run && changing_version && matches(previous))
                    {
                        if (!same_path(previous.dump, dump.path))
                            return {"Choose the PS5 app0 folder previously used with this package: " + path_to_utf8(previous.dump)};
                        if (!prepared(previous) || !prepared_images(previous))
                            return {"This version's previous run is unavailable. Use Start a fresh run to prepare a new one."};
                        selected = previous;
                    }
                    else
                    {
                        if (!fresh_run && changing_version)
                        {
                            const bool forward = release_channel::compare(runtime.version, selected.version) > 0;
                            if (forward && runtime.carry_over)
                            {
                                if (!prepared(selected) || !prepared_images(selected))
                                    return {"The previous run could not be validated for save carry-over."};
                                carry_from = selected.run();
                                std::lock_guard lock(mutex);
                                setup_carry = true;
                            }
                            else
                            {
                                const auto token = versions::sha256(selected.run_id + "\n" + selected.fingerprint + "\n" +
                                    runtime.fingerprint + "\n" + path_to_utf8(runtime.root) + "\n" + path_to_utf8(dump.path));
                                if (consent != token)
                                    return {{}, {}, token, selected.version};
                            }
                        }
                        selected = {dump.path, runtime.root, versions::request_id(), runtime.version, runtime.fingerprint};
                    }
                }
            }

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
                if (!carry_from.empty())
                {
                    args.emplace_back(L"--carry-from");
                    args.push_back(carry_from.native());
                    advance(step::carry);
                }
                const auto result = invoke(runtime, runtime.prepare, args, stop_token, operation,
                    operation == task::cards || !carry_from.empty());
                if (!result.message.empty() || stop_token.stop_requested()) return result;
                if (!prepared(selected) || !prepared_images(selected))
                    return {"Preparation did not produce a valid Show 26 run.", result.log};
                if (!carry_from.empty() && !carried(run))
                    return {"The prepared Show 26 run has no successful carry-over.json receipt.", result.log};
                if (operation == task::cards) return {{}, {}, {}, {}, true};
                if (operation == task::setup)
                {
                    advance(step::finish);
                    if (!save_selection(selected)) return {"The preview was prepared, but its location could not be saved."};
                    const auto used = packages::kept_bytes(cache_root());
                    std::lock_guard lock(mutex);
                    kept_bytes = used;
                    return {};
                }
                return {"The Show 26 package and prepared files verified."};
            }

            const std::array check{std::wstring(L"--dry-run"), std::wstring(L"--run"), run.native(), mode};
            const auto validated = invoke(runtime, runtime.play, check, stop_token);
            if (!validated.message.empty() || stop_token.stop_requested()) return validated;
            const std::array args{std::wstring(L"--run"), run.native(), mode};
            return invoke(runtime, runtime.play, args, stop_token, task::play);
        }

        bool begin(task operation, fs::path dump = {}, fs::path runtime = {}, std::wstring mode = {},
            bool fresh_run = false, std::string version = {}, std::string consent = {})
        {
            if (active != task::none || !versioned_start::unlocked()) return false;
            if (worker.joinable()) worker.join();
            worker = std::jthread([operation, dump = std::move(dump), runtime = std::move(runtime),
                mode = std::move(mode), fresh_run, version = std::move(version), consent = std::move(consent)]
                (const std::stop_token stop_token)
            {
                outcome completed;
                try { completed = perform(operation, dump, runtime, mode, fresh_run, version, consent, stop_token); }
                catch (const std::exception&) { completed.message = "Could not complete the Show 26 preview operation."; }

                std::lock_guard lock(mutex);
                if (operation == task::setup)
                {
                    setup_done = setup_step == step::finish && completed.message.empty();
                    setup_cancelled = !setup_done && (stop_token.stop_requested() || completed.message == "cancelled");
                }
                if (operation == task::download)
                {
                    channel_error = completed.message == "cancelled" ? "" : completed.message;
                }
                if (operation == task::cards)
                    cards_result = completed.cards_complete ? "complete" : stop_token.stop_requested() ? "canceled" : "failed";
                if (operation == task::check && !completed.message.empty()) channel_error = completed.message;
                results[static_cast<std::size_t>(operation)] = std::move(completed);
                active = task::none;
                phase = "idle";
            });
            active = operation;
            results[static_cast<std::size_t>(operation)] = {};
            if (operation == task::setup)
            {
                setup_step = step::check;
                setup_done = setup_cancelled = setup_carry = false;
            }
            if (operation == task::cards)
            {
                cards_started = std::chrono::steady_clock::now();
                cards_progress = {};
                pictures_saved.reset();
                cards_result = "";
            }
            if (operation == task::setup || operation == task::download)
            {
                bytes_done = 0;
                bytes_total = operation == task::download ? offered_package->set.size : 0;
            }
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
            if (operation == task::cards)
            {
                const bool running = refusal.empty() && active == task::cards;
                add_text(response, "result", refusal.empty() ? cards_result : "failed", a);
                if (running)
                {
                    response.AddMember("page", cards_progress.page, a);
                    response.AddMember("total", cards_progress.total, a);
                    if (cards_progress.counted)
                    {
                        response.AddMember("pictures", cards_progress.pictures, a);
                        response.AddMember("pictureTotal", cards_progress.picture_total, a);
                    }
                    if (!cards_progress.total && !cards_progress.counted && !cards_progress.done)
                    {
                        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::steady_clock::now() - cards_started).count();
                        response.AddMember("elapsedSeconds", static_cast<std::uint64_t>(elapsed), a);
                        if (pictures_saved) response.AddMember("picturesSaved", *pictures_saved, a);
                    }
                }
                if (refusal.empty() && report.cards_complete && cards_progress.done)
                    response.AddMember("cards", cards_progress.cards, a);
            }
            if (operation == task::setup)
            {
                response.AddMember("step", refusal.empty() ? static_cast<unsigned>(setup_step) : 0, a);
                response.AddMember("succeeded", refusal.empty() && setup_done, a);
                response.AddMember("canceled", refusal.empty() && setup_cancelled, a);
                response.AddMember("carrying", refusal.empty() && setup_carry, a);
                add_text(response, "confirmFresh", refusal.empty() ? report.confirm_fresh : "", a);
                add_text(response, "previousVersion", refusal.empty() ? report.previous_version : "", a);
                response.AddMember("canCancel", refusal.empty() && active == task::setup && setup_step < step::finish, a);
                response.AddMember("done", bytes_done, a);
                response.AddMember("total", bytes_total, a);
            }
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
            response.AddMember("manualPackage", !selected.runtime.empty() && !paths::contains(cache_root(), selected.runtime), a);
            response.AddMember("busy", active != task::none, a);
            add_text(response, "version", show26::game_version, a);
            add_text(response, "runtimeVersion", selected.version, a);
            add_text(response, "runtimePath", path_to_utf8(selected.runtime), a);
            add_text(response, "sourcePath", path_to_utf8(selected.dump), a);
            if (ready && active != task::cards)
            {
                const auto content = show26::read_card_content(runtime.root, selected.run());
                rapidjson::Value cards(rapidjson::kObjectType);
                cards.AddMember("catalogue", content.catalogue, a);
                cards.AddMember("pictures", content.pictures, a);
                response.AddMember("cardContent", cards, a);
            }
            if (ready_marker && !ready)
                add_text(response, "runtimeError", runtime.error.empty() ? "Run Verify Files or Set up again." : runtime.error, a);
        }
    }

    bool busy() { std::lock_guard lock(mutex); return active != task::none; }
    bool playing() { std::lock_guard lock(mutex); return active == task::play; }

    void channel_command(const char* command, const rapidjson::Value& request, rapidjson::Document& response)
    {
        const std::string_view action(command);
        std::lock_guard lock(mutex);
        const auto selected = selected_channel();
        if (active == task::none && checked_channel && *checked_channel != selected)
        {
            checked_channel.reset();
            offered_package.reset();
            channel_error.clear();
            unpublished = false;
        }
        const auto is_offline = offline();
        if (action == "set")
        {
            const auto value = field(request, "channel");
            const bool valid = value.empty() || value == "stable" || value == "beta";
            if (valid && active == task::none) utils::properties::store(channel_property, value);
            response.SetBool(valid && active == task::none && channel_setting() == value);
            return;
        }
        if (action == "check")
        {
            response.SetBool(!is_offline && (active == task::check || begin(task::check)));
            return;
        }
        if (action == "cancel")
        {
            response.SetBool(active == task::download);
            if (active == task::download) worker.request_stop();
            return;
        }
        const auto launcher = launcher_version();
        const auto root = cache_root();
        const auto installed = read_selection();
        const auto newer = [&](std::string_view version)
        {
            return installed.version.empty() || release_channel::compare(version, installed.version) > 0;
        };
        const auto cached = packages::newest(root, selected, launcher);
        const auto available = offered_package && newer(offered_package->set.version) &&
            (!cached || release_channel::compare(offered_package->set.version, cached->set.version) > 0);
        if (action == "download")
        {
            response.SetBool(!is_offline && available && field(request, "version") == offered_package->set.version &&
                begin(task::download));
            return;
        }
        const auto previous = cached && installed.version != cached->set.version
            ? read_previous(cached->set.version) : selection{};
        const auto reopen = cached && !previous.run_id.empty() && previous.fingerprint == cached->fingerprint &&
            same_path(previous.runtime, packages::folder(root, cached->set.version));
        const auto downloaded = cached && (newer(cached->set.version) || reopen);
        const bool transferring = active == task::download || (active == task::setup && offered_package &&
            setup_step >= step::download && setup_step < step::prepare);
        const bool checking = active == task::check;
        const auto channel_phase = transferring ? "downloading" : checking ? "checking" :
            !is_offline && !channel_error.empty() ? "error" : !is_offline && available ? "available" :
            downloaded ? "ready" : is_offline ? "offline" : unpublished ? "unpublished" :
            offered_package ? "up-to-date" : "idle";
        const auto latest = (available || transferring) && offered_package ? offered_package->set.version :
            cached ? cached->set.version : installed.version;
        if (!kept_bytes) kept_bytes = packages::kept_bytes(root);
        response.SetObject();
        auto& a = response.GetAllocator();
        add_text(response, "game", show26::key, a);
        add_text(response, "setting", channel_setting(), a);
        add_text(response, "channel", release_channel::channel_name(selected), a);
        add_text(response, "installed", installed.version, a);
        add_text(response, "bundled", cached ? cached->set.version : "", a);
        add_text(response, "latest", latest, a);
        add_text(response, "phase", channel_phase, a);
        add_text(response, "error", channel_error, a);
        response.AddMember("busy", checking || transferring, a);
        response.AddMember("blocked", active != task::none, a);
        response.AddMember("downloadCancelable", active == task::download, a);
        response.AddMember("hasRun", !installed.run_id.empty(), a);
        response.AddMember("reopen", reopen, a);
        response.AddMember("carryOver", downloaded && cached->carry_over && !reopen, a);
        response.AddMember("missing", available ? packages::missing_bytes(root, offered_package->set) : 0, a);
        response.AddMember("done", transferring ? bytes_done : 0, a);
        response.AddMember("total", transferring ? bytes_total : 0, a);
        response.AddMember("keptBytes", *kept_bytes, a);
    }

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
        features.AddMember("runtimeChannel", true, a);
        features.AddMember("versus", false, a);
        tile.AddMember("features", features, a);

        rapidjson::Value commands(rapidjson::kObjectType);
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const char*>>{
            {"status", "get-show26"}, {"setup", "setup-show26"}, {"setupStatus", "get-show26-setup"},
            {"cancelSetup", "cancel-show26-setup"},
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
                utf8_to_path(field(request, "runtime")), {}, fresh, field(request, "packageVersion"),
                field(request, "confirmFresh"));
            reply(task::setup, response, started ? "" : blocked);
        });
        ui.add_command("cancel-show26-setup", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            const bool can_cancel = active == task::setup && setup_step < step::finish;
            if (can_cancel) worker.request_stop();
            response.SetBool(can_cancel);
        });
        ui.add_command("verify-show26", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            reply(task::verify, response, begin(task::verify) ? "" : blocked);
        });
        ui.add_command("fetch-show26-cards", [](const auto&, auto& response)
        {
            std::lock_guard lock(mutex);
            if (offline())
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
