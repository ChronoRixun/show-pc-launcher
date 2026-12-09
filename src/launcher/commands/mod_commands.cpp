#include "std_include.hpp"
#include "mod_commands.hpp"
#include "roster_commands.hpp"
#include "cef/cef_ui.hpp"
#include "mods/game_mods.hpp"
#include "games/game.hpp"
#include "show23/input_paths.hpp"
#include "show23/game_record.hpp"
#include "updater/part_store.hpp"
#include "show23/setup.hpp"
#include "tools/archive.hpp"

#include <utils/com.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

#include <thread>

namespace commands::mod_commands
{
    namespace
    {
        // One import at a time per game; the UI polls get-mod-import.
        struct import_job
        {
            bool active{};
            bool finished{};
            std::string name;
            std::string error;
            game_mods::error_detail detail;
        };

        std::mutex jobs_mutex_;
        std::unordered_map<std::string, import_job> jobs_;

        std::string json_string(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject())
            {
                return {};
            }
            const auto member = value.FindMember(key);
            return member != value.MemberEnd() && member->value.IsString() ? member->value.GetString() : std::string{};
        }

        rapidjson::Value make_string(const std::string& text, rapidjson::Document::AllocatorType& allocator)
        {
            rapidjson::Value value{};
            value.SetString(text.data(), static_cast<rapidjson::SizeType>(text.size()), allocator);
            return value;
        }

        void add_detail(rapidjson::Value& target, const game_mods::error_detail& detail, rapidjson::Document::AllocatorType& allocator)
        {
            if (detail.code.empty()) return;
            target.AddMember("errorCode", make_string(detail.code, allocator), allocator);
            rapidjson::Value values(rapidjson::kObjectType);
            for (const auto& [key, text] : detail.values)
                values.AddMember(make_string(key, allocator), make_string(text, allocator), allocator);
            target.AddMember("errorValues", values, allocator);
        }

        // The password leaves the request: copied once into a secret, then the request's copy is
        // overwritten. CEF's own copy of the request body is outside the launcher's reach.
        archive::secret take_password(const rapidjson::Value& value)
        {
            if (!value.IsObject()) return {};
            const auto member = value.FindMember("password");
            if (member == value.MemberEnd() || !member->value.IsString()) return {};
            archive::secret password({member->value.GetString(), member->value.GetStringLength()});
            archive::wipe(const_cast<char*>(member->value.GetString()), member->value.GetStringLength());
            return password;
        }

        void set_result(rapidjson::Document& response, const bool success, const std::string& error = {})
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();
            response.AddMember("success", success, allocator);
            if (!error.empty())
            {
                response.AddMember("error", make_string(error, allocator), allocator);
            }
        }

        std::filesystem::path game_base(const game_entry& config, const std::filesystem::path& install)
        {
            const auto presence = config.descriptor.inspect(install);
            return presence.record ? presence.record->base.path : std::filesystem::path{};
        }

        // The game's install folder, or answers the request with an error.
        std::optional<std::filesystem::path> game_dir_or_fail(const command_context& ctx, const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto config = ctx.get_game_config_from_request(value);
            const auto path = config && config->descriptor.mods ? config->get_install_path() : std::nullopt;
            if (!path || !utils::io::directory_exists(*path))
            {
                set_result(response, false, "Set up the game first.");
                return std::nullopt;
            }
            if (play_active())
            {
                set_result(response, false, "Close the game before changing its packs.");
                return std::nullopt;
            }
            return path;
        }
    }

    bool import_active(const char* game)
    {
        std::lock_guard lock(jobs_mutex_);
        const auto job = jobs_.find(game);
        return job != jobs_.end() && job->second.active;
    }

    void register_commands(cef::cef_ui& cef_ui, command_context& ctx)
    {
        // { installed, running, supported?, folder?, mods: [...] }
        // in load order, lowest priority first.
        cef_ui.add_command("get-mods", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();

            const auto config = ctx.get_game_config_from_request(value);
            const auto path = config && config->descriptor.mods ? config->get_install_path() : std::nullopt;
            const auto installed = path && utils::io::directory_exists(*path);
            response.AddMember("installed", installed, allocator);
            response.AddMember("running", play_active(), allocator);

            rapidjson::Value mods(rapidjson::kArrayType);
            if (installed)
            {
                response.AddMember("supported", parts::supports_mod_overlay(parts::read_runtime(*path)), allocator);
                response.AddMember("folder", make_string(utils::string::path_to_utf8(game_mods::mods_folder(*path)), allocator), allocator);
                for (const auto& mod : game_mods::list(*path, game_base(*config, *path), config->descriptor.key))
                {
                    rapidjson::Value item(rapidjson::kObjectType);
                    item.AddMember("name", make_string(mod.name, allocator), allocator);
                    item.AddMember("enabled", mod.enabled, allocator);
                    item.AddMember("files", mod.files, allocator);
                    item.AddMember("size", mod.size, allocator);
                    if (mod.auto_mapped) item.AddMember("autoMapped", mod.auto_mapped, allocator);
                    if (mod.no_op) item.AddMember("noOp", true, allocator);
                    if (mod.roster_warning) item.AddMember("rosterWarning", true, allocator);
                    if (mod.missing_destination_count)
                    {
                        rapidjson::Value missing(rapidjson::kArrayType);
                        for (const auto& destination : mod.missing_destinations)
                            missing.PushBack(make_string(destination, allocator), allocator);
                        item.AddMember("missingDestinations", missing, allocator);
                        item.AddMember("missingDestinationCount", mod.missing_destination_count, allocator);
                    }
                    item.AddMember("title", make_string(mod.title, allocator), allocator);
                    item.AddMember("version", make_string(mod.version, allocator), allocator);
                    item.AddMember("author", make_string(mod.author, allocator), allocator);
                    item.AddMember("description", make_string(mod.description, allocator), allocator);
                    if (!mod.error.empty()) item.AddMember("error", make_string(mod.error, allocator), allocator);
                    add_detail(item, mod.detail, allocator);
                    mods.PushBack(item, allocator);
                }
            }
            response.AddMember("mods", mods, allocator);
            roster_commands::add_listing(ctx, value, response);
        });

        cef_ui.add_command("set-mod-enabled", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto path = game_dir_or_fail(ctx, value, response);
            if (!path)
            {
                return;
            }

            if (!value.HasMember("enabled") || !value["enabled"].IsBool())
            {
                set_result(response, false, "Choose whether the pack is enabled.");
                return;
            }
            const auto enabled = value["enabled"].GetBool();
            const auto config = ctx.get_game_config_from_request(value);
            std::string error;
            const auto ok = game_mods::set_enabled(*path, json_string(value, "name"), enabled, error,
                enabled ? game_base(*config, *path) : std::filesystem::path{});
            set_result(response, ok, error);
        });

        cef_ui.add_command("prepare-mods-folder", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto path = game_dir_or_fail(ctx, value, response);
            if (!path) return;
            const auto directory = show23::input_paths::ensure_directory(game_mods::mods_folder(*path));
            const bool ready = directory.directory && directory.error == show23::input_paths::path_error::none;
            set_result(response, ready, ready ? "" : "Could not open the mods folder.");
        });

        // { game, names: [...] }: the complete order, lowest priority first.
        cef_ui.add_command("set-mod-order", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto path = game_dir_or_fail(ctx, value, response);
            if (!path)
            {
                return;
            }

            std::vector<std::string> names;
            if (value.HasMember("names") && value["names"].IsArray())
            {
                for (const auto& name : value["names"].GetArray())
                {
                    if (name.IsString())
                    {
                        names.emplace_back(name.GetString());
                    }
                }
            }

            std::string error;
            const auto ok = game_mods::set_order(*path, names, error);
            set_result(response, ok, error);
        });

        // { game, path, kind: "zip" | "folder", password? }: starts the import; poll get-mod-import.
        // The password is used for this import only: never stored, logged or returned.
        cef_ui.add_command("import-mod", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto password = take_password(value);
            const auto config = ctx.get_game_config_from_request(value);
            const auto path = game_dir_or_fail(ctx, value, response);
            if (!config || !path)
            {
                return;
            }

            const auto source = utils::string::utf8_to_path(json_string(value, "path"));
            const auto kind = json_string(value, "kind");
            if ((kind != "zip" && kind != "folder") || !parts::ordinary_path(source))
            {
                set_result(response, false, "Choose a ZIP or folder on a local drive.");
                return;
            }
            const auto is_zip = kind == "zip";
            {
                std::lock_guard lock(jobs_mutex_);
                if (play_active())
                {
                    set_result(response, false, "Close the game before importing a pack.");
                    return;
                }
                auto& job = jobs_[config->get_game_key()];
                if (job.active)
                {
                    set_result(response, false, "A mod is already being installed for this game.");
                    return;
                }
                job = {true, false, {}, {}, {}};
            }

            std::thread([game = config->get_game_key(), game_dir = *path, base = game_base(*config, *path), source, is_zip,
                         password = std::move(password)]
            {
                std::string error;
                game_mods::error_detail detail;
                std::optional<std::string> name;
                try
                {
                    name = game_mods::import(game_dir, source, is_zip, error, base, password.empty() ? nullptr : &password, &detail);
                }
                catch (const std::exception& e)
                {
                    error = std::string("The mod could not be installed: ") + e.what();
                    detail = {"failed", {}};
                }

                std::lock_guard lock(jobs_mutex_);
                auto& job = jobs_[game];
                job.active = false;
                job.finished = true;
                job.name = name.value_or(std::string{});
                job.error = name ? std::string{} : (error.empty() ? "The mod could not be installed." : error);
                job.detail = name ? game_mods::error_detail{} : (detail.code.empty() ? game_mods::error_detail{"failed", {}} : detail);
            }).detach();

            set_result(response, true);
        });

        // { active, finished, name, error }
        cef_ui.add_command("get-mod-import", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();

            const auto config = ctx.get_game_config_from_request(value);
            import_job job{};
            if (config)
            {
                std::lock_guard lock(jobs_mutex_);
                job = jobs_[config->get_game_key()];
            }
            response.AddMember("active", job.active, allocator);
            response.AddMember("finished", job.finished, allocator);
            response.AddMember("name", make_string(job.name, allocator), allocator);
            response.AddMember("error", make_string(job.error, allocator), allocator);
            add_detail(response, job.detail, allocator);
        });

        cef_ui.add_command("uninstall-mod", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto path = game_dir_or_fail(ctx, value, response);
            if (!path)
            {
                return;
            }

            std::string error;
            const auto ok = game_mods::uninstall(*path, json_string(value, "name"), error);
            set_result(response, ok, error);
        });

        // { title, filters: [{ name, pattern }] } -> path or null
        cef_ui.add_command("browse-zip-files", [](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetArray();
            if (utils::test_instance::active()) return;
            try
            {
                const auto title = json_string(value, "title");
                const std::vector<utils::com::file_filter> filters{{json_string(value, "filter"), "*.zip"}};
                const auto add = [&](const std::string& file)
                {
                    response.PushBack(rapidjson::Value(file, response.GetAllocator()), response.GetAllocator());
                };
                if (value.IsObject() && value.HasMember("multiple") && value["multiple"].IsTrue())
                {
                    for (const auto& file : utils::com::select_files(title, filters)) add(file);
                }
                else
                {
                    std::string file;
                    if (utils::com::select_file(file, title, filters)) add(file);
                }
            }
            catch (const std::exception& e)
            {
                printf("browse-zip-files failed: %s\n", e.what());
                response.SetNull();
            }
        });
        cef_ui.add_command("browse-file", [&cef_ui](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetNull();
            if (utils::test_instance::active()) return;

            std::vector<utils::com::file_filter> filters{};
            if (value.IsObject() && value.HasMember("filters") && value["filters"].IsArray())
            {
                for (const auto& filter : value["filters"].GetArray())
                {
                    const auto name = json_string(filter, "name");
                    const auto pattern = json_string(filter, "pattern");
                    if (!name.empty() && !pattern.empty())
                    {
                        filters.push_back({name, pattern});
                    }
                }
            }

            auto title = json_string(value, "title");
            if (title.empty())
            {
                title = "Select a File";
            }

            try
            {
                std::string file{};
                if (utils::com::select_file(file, title, filters))
                {
                    response.SetString(file, response.GetAllocator());
                }
            }
            catch (const std::exception& e)
            {
                printf("browse-file failed: %s\n", e.what());
                if (utils::nt::is_wine_environment())
                {
                    cef_ui.show_message_box("Browse Failed", "File browser is not available under Wine.");
                }
            }
        });
    }
}
