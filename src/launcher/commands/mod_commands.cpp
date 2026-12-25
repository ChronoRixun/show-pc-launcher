#include "std_include.hpp"
#include "mod_commands.hpp"
#include "roster_commands.hpp"
#include "show26_preview.hpp"
#include "cef/cef_ui.hpp"
#include "mods/game_mods.hpp"
#include "mods/korean_pack.hpp"
#include "games/game.hpp"
#include "games/show26.hpp"
#include "games/show24/faces.hpp"
#include "games/show24/edition.hpp"
#include "mods/pack_order.hpp"
#include "show23/input_paths.hpp"
#include "show23/game_record.hpp"
#include "updater/part_store.hpp"
#include "show23/setup.hpp"
#include "tools/archive.hpp"

#include <utils/com.hpp>
#include <utils/io.hpp>
#include <utils/logger.hpp>
#include <utils/nt.hpp>
#include <utils/properties.hpp>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>
#include <versions/update_fixture.hpp>

#include <thread>

namespace commands::mod_commands
{
    namespace
    {
        // Folder entries in a player pack: Show 24 only, with a runtime that reads them. Before the
        // first Play installs a runtime there is nothing to check yet, so install and the list
        // accept the pack; Play checks the installed runtime and skips the pack if it can't.
        bool folder_entries_allowed(const games::game_descriptor& game, const std::filesystem::path& install)
        {
            if (&game != &games::show24) return false;
            const auto runtime = parts::read_runtime(install);
            return parts::supports_mod_folder_files(runtime) ||
                (runtime.error.empty() && !runtime.manifests[parts::index(parts::id::emulator)]);
        }

        // One import at a time per game; the UI polls get-mod-import.
        struct import_job
        {
            bool active{};
            bool finished{};
            std::string name;
            std::string error;
            game_mods::error_detail detail;
            std::optional<unsigned> korean; // making the Korean translation: percent done
            std::uint64_t done{}, total{}; // bytes unpacked or copied so far, and of the whole pack
        };

        std::mutex jobs_mutex_;
        std::unordered_map<std::string, import_job> jobs_;

        // Show 24's face import: one at a time; the page polls get-mods.
        struct face_job
        {
            bool active{};
            bool finished{};
            std::shared_ptr<std::atomic_bool> cancel = std::make_shared<std::atomic_bool>();
            show24::faces::progress progress;
            std::string status;
            std::string reason;
            game_mods::error_detail detail;
        };
        face_job faces_;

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

        // Where a mods command acts: the install root (packs are in its data/mods), the playable base
        // for validation, and the tile's rules. Show 26 has its own preview tile, not a descriptor.
        struct mods_target
        {
            std::string key;
            std::filesystem::path install, base;
            bool folder_files{};
        };

        std::optional<mods_target> target_from_request(const command_context& ctx, const rapidjson::Value& value,
            rapidjson::Document& response)
        {
            const auto key = json_string(value, "game");
            if (key == show26::key)
            {
                const auto location = show26_preview::mods_place();
                if (!location.installed)
                {
                    set_result(response, false, "Set up the game first.");
                    return std::nullopt;
                }
                if (play_active())
                {
                    set_result(response, false, "Close the game before changing its packs.");
                    return std::nullopt;
                }
                return mods_target{key, location.install, location.base, false};
            }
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
            return mods_target{key, *path, game_base(*config, *path),
                folder_entries_allowed(config->descriptor, *path)};
        }

        // An import that was cut off (the launcher closed) leaves a hidden folder of up to a few GB.
        void remove_unfinished_imports(const std::string& game, const std::filesystem::path& install)
        {
            std::lock_guard lock(jobs_mutex_); // an import marks its job under this lock before it starts
            const auto job = jobs_.find(game);
            if (job == jobs_.end() || !job->second.active) game_mods::remove_unfinished_imports(install);
        }

        // The Korean community's own ZIP, which the installed Show 26 package turns into a pack.
        std::optional<std::string> import_korean(const mods_target& target, const std::filesystem::path& source,
                                                 std::string& error, game_mods::error_detail& detail)
        {
            const auto refuse = [&](const char* code, std::vector<std::pair<std::string, std::string>> values = {}) -> std::optional<std::string>
            {
                detail = {code, std::move(values)};
                error = "The Korean translation could not be installed.";
                return std::nullopt;
            };
            if (const auto existing = korean_pack::installed(target.install)) return refuse("koreanInstalled", {{"name", *existing}});
            const auto package = show26_preview::mods_tools();
            const auto tool = package.root.empty() ? std::nullopt : korean_pack::find_tool(package.root, package.python);
            if (!tool) return refuse("koreanNeedsPackage");
            const auto name = game_mods::import_made(target.install, korean_pack::folder_name,
                [&](const std::filesystem::path& pack, game_mods::error_detail& reason)
                {
                    return korean_pack::build(*tool, source, target.base, pack, utils::properties::get_appdata_path() / "logs" / "show26",
                        [&](const unsigned percent)
                        {
                            std::lock_guard lock(jobs_mutex_);
                            jobs_[target.key].korean = percent;
                        }, reason);
                }, error, target.base, detail, target.key);
            if (!name) error = "The Korean translation could not be installed.";
            return name;
        }

        void add_mod_rows(rapidjson::Value& mods, std::vector<game_mods::mod_info>&& list,
            rapidjson::Document::AllocatorType& allocator)
        {
            for (auto& mod : list)
            {
                rapidjson::Value item(rapidjson::kObjectType);
                item.AddMember("name", make_string(mod.name, allocator), allocator);
                item.AddMember("enabled", mod.enabled, allocator);
                item.AddMember("files", mod.files, allocator);
                item.AddMember("folders", mod.folders, allocator);
                item.AddMember("size", mod.size, allocator);
                if (mod.auto_mapped) item.AddMember("autoMapped", mod.auto_mapped, allocator);
                if (mod.no_op) item.AddMember("noOp", true, allocator);
                if (mod.roster_warning) item.AddMember("rosterWarning", true, allocator);
                if (mod.edition_replacements) item.AddMember("editionReplacements", mod.edition_replacements, allocator);
                if (mod.edition_menus) item.AddMember("editionMenus", mod.edition_menus, allocator);
                if (mod.builtin) item.AddMember("builtin", true, allocator);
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

        // { available, noUpdate, needsUpdate, present, broken, stale, updated, newMatched, skipped, bytes,
        //   job: { active, finished, copied, total, status, reason } }
        void add_faces(const std::filesystem::path& install, const games::game_descriptor& descriptor, rapidjson::Document& response)
        {
            auto& allocator = response.GetAllocator();
            const auto presence = descriptor.inspect(install);
            const auto runtime = parts::read_runtime(install);
            const auto& server = runtime.manifests[parts::index(parts::id::server)];
            const bool has_update = presence.record && presence.record->update;
            rapidjson::Value faces(rapidjson::kObjectType);
            faces.AddMember("available", has_update && parts::supports_face_import(runtime), allocator);
            faces.AddMember("noUpdate", !has_update, allocator);
            faces.AddMember("needsUpdate", !parts::supports_mod_folder_files(runtime), allocator);

            const auto pack = game_mods::mods_folder(install) / utils::string::utf8_to_path(std::string(pack_order::builtin_faces));
            const bool present = utils::io::directory_exists(pack);
            faces.AddMember("present", present, allocator);
            if (present)
            {
                std::string error;
                if (const auto found = show24::faces::read_report(pack, error))
                {
                    faces.AddMember("updated", found->updated, allocator);
                    faces.AddMember("newMatched", found->new_matched, allocator);
                    faces.AddMember("skipped", found->new_skipped, allocator);
                    faces.AddMember("bytes", found->bytes, allocator);
                    faces.AddMember("stale", !presence.record || show24::faces::stale(*found, *presence.record,
                        server ? server->version : std::string{}, show24::faces::roster_source(install)), allocator);
                }
                else faces.AddMember("broken", true, allocator);
            }

            rapidjson::Value job(rapidjson::kObjectType);
            {
                std::lock_guard lock(jobs_mutex_);
                job.AddMember("active", faces_.active, allocator);
                job.AddMember("finished", faces_.finished, allocator);
                job.AddMember("copied", faces_.progress.copied, allocator);
                job.AddMember("total", faces_.progress.total, allocator);
                job.AddMember("status", make_string(faces_.status, allocator), allocator);
                job.AddMember("reason", make_string(faces_.reason, allocator), allocator);
                add_detail(job, faces_.detail, allocator);
            }
            faces.AddMember("job", job, allocator);
            response.AddMember("faces", faces, allocator);
        }
    }

    bool import_active(const char* game)
    {
        std::lock_guard lock(jobs_mutex_);
        const auto job = jobs_.find(game);
        return (job != jobs_.end() && job->second.active) || (std::string_view(game) == "show24" && faces_.active);
    }

    void register_commands(cef::cef_ui& cef_ui, command_context& ctx)
    {
        // { installed, running, supported?, folder?, mods: [...] }
        // in load order, lowest priority first.
        cef_ui.add_command("get-mods", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();

            rapidjson::Value mods(rapidjson::kArrayType);
            if (json_string(value, "game") == show26::key)
            {
                const auto location = show26_preview::mods_place();
                response.AddMember("installed", location.installed, allocator);
                response.AddMember("running", play_active(), allocator);
                if (location.installed)
                {
                    remove_unfinished_imports(show26::key, location.install);
                    // The package's capability, not a version: no "mod-overlay-v1" means no page.
                    response.AddMember("supported", location.overlay, allocator);
                    response.AddMember("folder", make_string(utils::string::path_to_utf8(
                        game_mods::mods_folder(location.install)), allocator), allocator);
                    add_mod_rows(mods, game_mods::list(location.install, location.base, show26::key, false), allocator);
                }
                response.AddMember("mods", mods, allocator);
                roster_commands::add_listing(ctx, value, response);
                return;
            }

            const auto config = ctx.get_game_config_from_request(value);
            const auto path = config && config->descriptor.mods ? config->get_install_path() : std::nullopt;
            const auto installed = path && utils::io::directory_exists(*path);
            response.AddMember("installed", installed, allocator);
            response.AddMember("running", play_active(), allocator);

            if (installed)
            {
                remove_unfinished_imports(config->get_game_key(), *path);
                const auto runtime = parts::read_runtime(*path);
                const bool edition = &config->descriptor == &games::show24intl;
                const auto files = edition ? show24::edition::mod_files(*path, runtime) : game_mods::edition_files{};
                response.AddMember("supported", edition || parts::supports_mod_overlay(runtime), allocator);
                response.AddMember("folder", make_string(utils::string::path_to_utf8(game_mods::mods_folder(*path)), allocator), allocator);
                add_mod_rows(mods, game_mods::list(*path, game_base(*config, *path), config->descriptor.key,
                    folder_entries_allowed(config->descriptor, *path), edition ? &files : nullptr), allocator);
            }
            response.AddMember("mods", mods, allocator);
            if (installed && &config->descriptor == &games::show24) add_faces(*path, config->descriptor, response);
            roster_commands::add_listing(ctx, value, response);
        });

        cef_ui.add_command("set-mod-enabled", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto target = target_from_request(ctx, value, response);
            if (!target)
            {
                return;
            }

            if (!value.HasMember("enabled") || !value["enabled"].IsBool())
            {
                set_result(response, false, "Choose whether the pack is enabled.");
                return;
            }
            const auto enabled = value["enabled"].GetBool();
            std::string error;
            const auto ok = game_mods::set_enabled(target->install, json_string(value, "name"), enabled, error,
                enabled ? target->base : std::filesystem::path{}, target->folder_files, target->key);
            set_result(response, ok, error);
        });

        cef_ui.add_command("prepare-mods-folder", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto target = target_from_request(ctx, value, response);
            if (!target) return;
            const auto directory = show23::input_paths::ensure_directory(game_mods::mods_folder(target->install));
            const bool ready = directory.directory && directory.error == show23::input_paths::path_error::none;
            set_result(response, ready, ready ? "" : "Could not open the mods folder.");
        });

        // { game, names: [...] }: the complete order, lowest priority first.
        cef_ui.add_command("set-mod-order", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto target = target_from_request(ctx, value, response);
            if (!target)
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
            const auto ok = game_mods::set_order(target->install, names, error);
            set_result(response, ok, error);
        });

        // { game, path, kind: "zip" | "folder", password? }: starts the import; poll get-mod-import.
        // The password is used for this import only: never stored, logged or returned.
        cef_ui.add_command("import-mod", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            auto password = take_password(value);
            const auto target = target_from_request(ctx, value, response);
            if (!target)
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
                auto& job = jobs_[target->key];
                if (job.active)
                {
                    set_result(response, false, "A mod is already being installed for this game.");
                    return;
                }
                job = {.active = true};
            }

            std::thread([target = *target, source, is_zip, password = std::move(password)]
            {
                const auto& game = target.key;
                std::string error;
                game_mods::error_detail detail;
                std::optional<std::string> name;
                try
                {
                    std::string pinned(korean_pack::manifest_sha256);
#ifdef LAUNCHER_UPDATE_FIXTURE
                    if (const auto fixture = versions::fixture::setting("LAUNCHER_FIXTURE_KOREAN_MANIFEST"); !fixture.empty()) pinned = fixture;
#endif
                    const auto korean = is_zip && game == show26::key ? korean_pack::identify(source, pinned) : korean_pack::archive_kind::unrelated;
                    if (korean == korean_pack::archive_kind::supported)
                    {
                        {
                            std::lock_guard lock(jobs_mutex_);
                            jobs_[game].korean = 0;
                        }
                        name = import_korean(target, source, error, detail);
                    }
                    else if (korean == korean_pack::archive_kind::other_version)
                    {
                        error = "This version of the Korean translation is not supported.";
                        detail = {"koreanVersion", {}};
                    }
                    else name = game_mods::import(target.install, source, is_zip, error, target.base,
                        password.empty() ? nullptr : &password, &detail, target.folder_files, game,
                        {.progress = [&](const std::uint64_t done, const std::uint64_t total)
                        {
                            std::lock_guard lock(jobs_mutex_);
                            jobs_[game].done = done;
                            jobs_[game].total = total;
                        }});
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

        // { active, finished, name, error, koreanPercent?, done?, total? }
        cef_ui.add_command("get-mod-import", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            response.SetObject();
            auto& allocator = response.GetAllocator();

            std::string key;
            if (const auto config = ctx.get_game_config_from_request(value)) key = config->get_game_key();
            else if (json_string(value, "game") == show26::key) key = show26::key;
            import_job job{};
            if (!key.empty())
            {
                std::lock_guard lock(jobs_mutex_);
                job = jobs_[key];
            }
            response.AddMember("active", job.active, allocator);
            response.AddMember("finished", job.finished, allocator);
            response.AddMember("name", make_string(job.name, allocator), allocator);
            response.AddMember("error", make_string(job.error, allocator), allocator);
            if (job.korean) response.AddMember("koreanPercent", *job.korean, allocator);
            if (job.active && job.total)
            {
                response.AddMember("done", job.done, allocator);
                response.AddMember("total", job.total, allocator);
            }
            add_detail(response, job.detail, allocator);
        });

        // Show 24: generate the built-in face pack from the recorded 1.21 update. Progress is in get-mods.
        cef_ui.add_command("start-face-import", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto config = ctx.get_game_config_from_request(value);
            const auto target = target_from_request(ctx, value, response);
            if (!config || !target) return;
            const auto path = std::optional<std::filesystem::path>(target->install);
            const auto presence = config->descriptor.inspect(*path);
            if (&config->descriptor != &games::show24 || !presence.record || !presence.record->update)
            {
                set_result(response, false, "Set up the game with its 1.21 update first.");
                response.AddMember("errorCode", "needsUpdate", response.GetAllocator());
                return;
            }
            std::shared_ptr<std::atomic_bool> cancel;
            {
                std::lock_guard lock(jobs_mutex_);
                if (play_active() || faces_.active || jobs_[config->get_game_key()].active)
                {
                    set_result(response, false, "Wait until the game and other imports have finished.");
                    return;
                }
                faces_ = {};
                faces_.active = true;
                cancel = faces_.cancel;
            }

            std::thread([install = *path, record = *presence.record, cancel]
            {
                show24::faces::run_result outcome{"runtime"};
                try
                {
                    const auto stop = [cancel] { return cancel->load(); };
                    const parts::runtime_lease lease(install, false, "face import", stop);
                    const auto runtime = lease ? parts::read_runtime(install) : parts::installed_runtime{};
                    const auto& server = runtime.manifests[parts::index(parts::id::server)];
                    if (lease && server && parts::supports_face_import(runtime))
                        outcome = show24::faces::run(install, parts::component_folder(runtime, parts::id::server),
                            server->version, record, stop,
                            [](const show24::faces::progress& next)
                            {
                                std::lock_guard lock(jobs_mutex_);
                                faces_.progress = next;
                            });
                    else if (stop()) outcome = {"canceled"};
                }
                catch (const std::exception& e)
                {
                    outcome = {"failed", e.what()};
                }
                if (!outcome.log.empty())
                    utils::logger::write("show24: face import {} ({})", outcome.status, utils::string::path_to_utf8(outcome.log));
                std::lock_guard lock(jobs_mutex_);
                faces_.active = false;
                faces_.finished = true;
                faces_.status = std::move(outcome.status);
                faces_.reason = std::move(outcome.reason);
                faces_.detail = {std::move(outcome.code), std::move(outcome.values)};
            }).detach();
            set_result(response, true);
        });

        cef_ui.add_command("cancel-face-import", [](const rapidjson::Value&, rapidjson::Document& response)
        {
            std::lock_guard lock(jobs_mutex_);
            faces_.cancel->store(true);
            set_result(response, true);
        });

        cef_ui.add_command("remove-face-import", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto target = target_from_request(ctx, value, response);
            if (!target) return;
            {
                std::lock_guard lock(jobs_mutex_);
                if (faces_.active)
                {
                    set_result(response, false, "Wait until the face import has finished.");
                    return;
                }
            }
            std::string error;
            const auto ok = game_mods::remove_builtin(target->install, error);
            set_result(response, ok, error);
        });

        cef_ui.add_command("uninstall-mod", [&ctx](const rapidjson::Value& value, rapidjson::Document& response)
        {
            const auto target = target_from_request(ctx, value, response);
            if (!target)
            {
                return;
            }

            std::string error;
            const auto ok = game_mods::uninstall(target->install, json_string(value, "name"), error);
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
