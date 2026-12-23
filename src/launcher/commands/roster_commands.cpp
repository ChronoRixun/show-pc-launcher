#include "std_include.hpp"
#include "roster_commands.hpp"

#include "cef/cef_ui.hpp"
#include "games/game.hpp"
#include "games/start_over.hpp"
#include "mods/roster_saves.hpp"
#include "show23/input_paths.hpp"
#include "updater/part_store.hpp"

#include <thread>
#include <atomic>
#include <utils/com.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

namespace commands::roster_commands
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace paths = show23::input_paths;

        std::string string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject()) return {};
            const auto field = value.FindMember(key);
            if (field == value.MemberEnd() || !field->value.IsString()) return {};
            return {field->value.GetString(), field->value.GetStringLength()};
        }

        void add(rapidjson::Value& value, const char* key, const std::string& item, rapidjson::Document::AllocatorType& a)
        {
            value.AddMember(rapidjson::StringRef(key), rapidjson::Value(item, a), a);
        }

        void finish(rapidjson::Document& response, const std::string& error)
        {
            response.SetObject();
            auto& a = response.GetAllocator();
            response.AddMember("success", error.empty(), a);
            if (!error.empty()) add(response, "error", error, a);
        }

        struct location
        {
            std::string game;
            fs::path install, root;
            roster_saves::library store;
        };

        std::optional<location> get_location(const command_context& ctx, const rapidjson::Value& request)
        {
            const auto config = ctx.get_roster_game_from_request(request);
            if (!config) return std::nullopt;
            const auto install = config->descriptor.install_folder();
            const auto directory = install ? paths::inspect(*install) : paths::location{};
            if (!directory.directory || directory.error != paths::path_error::none) return std::nullopt;
            return location{config->get_game_key(), directory.path, roster_saves::folder(directory.path, config->descriptor),
                roster_saves::folders(directory.path, config->descriptor)};
        }

        bool inactive_request(const rapidjson::Value& request)
        {
            const auto value = request.FindMember("inactive");
            return value != request.MemberEnd() && value->value.IsBool() && value->value.GetBool();
        }

        fs::path selected_root(const location& location, const rapidjson::Value& request)
        {
            return inactive_request(request) && !location.store.inactive.empty() ? location.store.inactive : location.root;
        }

        struct job
        {
            std::string game;
            unsigned id{};
            bool active{};
            rapidjson::Document result;
        };

        std::mutex job_mutex;
        job current;
        std::atomic_bool stopping = false;
        std::jthread worker;

        void start_job(const std::string& game, rapidjson::Document& response,
                       std::function<void(rapidjson::Document&)> work)
        {
            std::lock_guard lock(job_mutex);
            if (stopping)
            {
                finish(response, "failed");
                return;
            }
            if (current.active || start_over::busy_for(game))
            {
                finish(response, "busy");
                return;
            }
            current = {game, current.id + 1, true, {}};
            try
            {
                worker = std::jthread([work = std::move(work)]
                {
                    rapidjson::Document result;
                    try { work(result); }
                    catch (...) { finish(result, "failed"); }
                    std::lock_guard lock(job_mutex);
                    current.result = std::move(result);
                    current.active = false;
                });
            }
            catch (...)
            {
                current.active = false;
                finish(response, "failed");
                return;
            }
            response.SetObject();
            response.AddMember("pending", current.id, response.GetAllocator());
        }
    }

    void add_listing(const command_context& ctx, const rapidjson::Value& request, rapidjson::Document& response)
    {
        const auto game = ctx.get_roster_game_from_request(request);
        if (!game) return;
        const auto location = get_location(ctx, request);
        auto& a = response.GetAllocator();
        if (!game->descriptor.mods) response.AddMember("modPacks", false, a);
        rapidjson::Value listing(rapidjson::kObjectType);
        rapidjson::Value saves(rapidjson::kArrayType);
        listing.AddMember("installed", location.has_value(), a);
        if (game->descriptor.roster_saves->single_active) listing.AddMember("singleActive", true, a);
        bool running = play_active_for(game->get_game_key());
        if (location)
        {
            const auto [result, in_use] = roster_saves::list_for_install(location->install, location->store, running);
            running = in_use;
            if (!result.error.empty()) add(listing, "error", result.error, a);
            if (!result.notice.empty()) add(listing, "notice", result.notice, a);
            if (result.multiple_active) listing.AddMember("multipleActive", true, a);
            for (const auto& save : result.saves)
            {
                rapidjson::Value row(rapidjson::kObjectType);
                add(row, "name", save.name, a);
                add(row, "title", save.title, a);
                row.AddMember("mtime", save.mtime, a);
                row.AddMember("size", save.size, a);
                if (save.incomplete || save.invalid) row.AddMember("incomplete", true, a);
                if (!location->store.inactive.empty()) row.AddMember("active", save.active, a);
                saves.PushBack(row, a);
            }
        }
        listing.AddMember("running", running, a);
        listing.AddMember("saves", saves, a);
        response.AddMember("rosterSaves", listing, a);
    }

    bool active(std::string_view game)
    {
        std::lock_guard lock(job_mutex);
        return current.active && current.game == game;
    }

    void stop_worker()
    {
        std::jthread finishing;
        {
            std::lock_guard lock(job_mutex);
            stopping = true;
            finishing = std::move(worker);
        }
    }

    void register_commands(cef::cef_ui& ui, command_context& ctx)
    {
        ui.add_command("install-roster-save", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            const auto kind = string(request, "kind");
            if (kind != "folder" && kind != "zip") return finish(response, "source");
            const auto source = utils::string::utf8_to_path(string(request, "path"));
            std::vector<std::string> approved;
            if (const auto clashes = request.FindMember("approvedClashes");
                clashes != request.MemberEnd() && clashes->value.IsArray())
            {
                if (clashes->value.Size() > 4096) return finish(response, "limits");
                for (const auto& name : clashes->value.GetArray())
                    if (name.IsString()) approved.emplace_back(name.GetString(), name.GetStringLength());
            }
            const auto activation = string(request, "activation");
            if (!activation.empty() && activation != "active" && activation != "inactive") return finish(response, "source");
            const auto mode = activation == "active" ? roster_saves::install_mode::active :
                activation == "inactive" ? roster_saves::install_mode::inactive : roster_saves::install_mode::automatic;
            start_job(location->game, response, [location = *location, source, kind, mode, approved = std::move(approved)](auto& result)
            {
                std::optional<parts::runtime_lease> idle;
                bool running = play_active_for(location.game);
                idle.emplace(location.install, true, "install roster");
                if (!*idle && !idle->busy()) return finish(result, "target");
                running |= idle->busy();
                const auto installed = roster_saves::install(location.store, source, kind == "zip", approved, mode, running, [] { return stopping.load(); });
                finish(result, installed.error);
                auto& a = result.GetAllocator();
                rapidjson::Value clashes(rapidjson::kArrayType);
                for (const auto& name : installed.clashes) clashes.PushBack(rapidjson::Value(name, a), a);
                result.AddMember("clashes", clashes, a);
                result.AddMember("installed", installed.installed, a);
                if (installed.needs_choice) result.AddMember("needsChoice", true, a);
                result.AddMember("renamed", installed.renamed, a);
                result.AddMember("normalized", installed.normalized, a);
                rapidjson::Value skipped(rapidjson::kArrayType);
                for (const auto& save : installed.skipped)
                {
                    rapidjson::Value row(rapidjson::kObjectType);
                    add(row, "name", save.name, a);
                    add(row, "reason", save.reason, a);
                    skipped.PushBack(row, a);
                }
                result.AddMember("skipped", skipped, a);
            });
        });

        ui.add_command("get-roster-job", [](const rapidjson::Value& request, rapidjson::Document& response)
        {
            if (!request.IsObject()) return finish(response, "failed");
            const auto id = request.FindMember("id");
            std::lock_guard lock(job_mutex);
            if (id == request.MemberEnd() || !id->value.IsUint() || id->value.GetUint() != current.id ||
                string(request, "game") != current.game) return finish(response, "failed");
            if (current.active)
            {
                response.AddMember("pending", current.id, response.GetAllocator());
                return;
            }
            response.CopyFrom(current.result, response.GetAllocator());
        });

        ui.add_command("open-roster-folder", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            const auto path = roster_saves::payload_folder(selected_root(*location, request), string(request, "name"));
            if (path.empty()) return finish(response, "missing");
            if (utils::test_instance::active()) return finish(response, {});
            const auto directory = paths::inspect(path);
            if (!directory.directory || directory.error != paths::path_error::none) return finish(response, "missing");
            const auto name = directory.path.native() + L"\\";
            const auto opened = ShellExecuteW(nullptr, L"open", name.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            finish(response, reinterpret_cast<INT_PTR>(opened) > 32 ? "" : "open");
        });

        ui.add_command("browse-roster-export", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            finish(response, {});
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            const auto path = roster_saves::payload_folder(selected_root(*location, request), string(request, "name"));
            if (path.empty()) return finish(response, "missing");
            if (utils::test_instance::active()) return;
            try
            {
                const auto filename = utils::string::path_to_utf8(path.filename()) + ".zip";
                const auto destination = utils::com::select_zip_destination(string(request, "title"),
                    string(request, "filter"), filename);
                if (!destination.empty()) add(response, "path", destination, response.GetAllocator());
            }
            catch (...) { finish(response, "export"); }
        });

        ui.add_command("export-roster-save", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            const auto name = string(request, "name");
            const auto destination = utils::string::utf8_to_path(string(request, "path"));
            start_job(location->game, response, [store = location->store, name, destination, inactive = inactive_request(request)](auto& result)
            {
                finish(result, roster_saves::export_zip(store, name, inactive, destination));
            });
        });

        for (const bool park : {false, true})
        {
            ui.add_command(park ? "park-roster-save" : "make-roster-active", [&ctx, park](const rapidjson::Value& request, rapidjson::Document& response)
            {
                const auto location = get_location(ctx, request);
                if (!location) return finish(response, "setup");
                if (play_active_for(location->game)) return finish(response, "playing");
                const auto name = string(request, "name");
                start_job(location->game, response, [location = *location, name, park](auto& result)
                {
                    const parts::runtime_lease idle(location.install, true, park ? "park roster" : "activate roster");
                    if (idle.busy() || play_active_for(location.game)) return finish(result, "playing");
                    if (!idle) return finish(result, "target");
                    finish(result, park ? roster_saves::park(location.store, name, false) :
                        roster_saves::make_active(location.store, name, false));
                });
            });
        }

        ui.add_command("restore-roster-backup", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            if (play_active_for(location->game)) return finish(response, "playing");
            const auto journal = string(request, "journal");
            start_job(location->game, response, [location = *location, journal](auto& result)
            {
                const parts::runtime_lease idle(location.install, true, "restore roster");
                if (idle.busy() || play_active_for(location.game)) return finish(result, "playing");
                if (!idle) return finish(result, "target");
                finish(result, roster_saves::restore_backup(location.store, journal, false));
            });
        });

        ui.add_command("remove-roster-save", [&ctx](const rapidjson::Value& request, rapidjson::Document& response)
        {
            const auto location = get_location(ctx, request);
            if (!location) return finish(response, "setup");
            if (play_active_for(location->game)) return finish(response, "playing");
            const auto name = string(request, "name");
            start_job(location->game, response, [location = *location, name, inactive = inactive_request(request)](auto& result)
            {
                // The lease also covers a command-line Play from another launcher instance.
                const parts::runtime_lease idle(location.install, true, "remove roster");
                if (idle.busy() || play_active_for(location.game)) return finish(result, "playing");
                if (!idle) return finish(result, "recycle");
                finish(result, roster_saves::remove(location.store, name, inactive, false));
            });
        });
    }
}
