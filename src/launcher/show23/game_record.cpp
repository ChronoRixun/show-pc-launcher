#include "std_include.hpp"
#include "game_record.hpp"
#include "input_paths.hpp"

#include <utils/string.hpp>
#include <rapidjson/document.h>
#include <rapidjson/writer.h>

namespace show23
{
    namespace
    {
        using rapidjson::Value;
        using writer = rapidjson::Writer<rapidjson::StringBuffer>;

        void text(writer& out, const std::string& value)
        {
            out.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
        }

        void write_folder(writer& out, const game_folder& folder, const games::game_descriptor& game)
        {
            out.StartObject();
            out.Key("path"); text(out, utils::string::path_to_utf8(folder.path));
            out.Key("version"); text(out, folder.version);
            out.Key("executable"); out.StartObject();
            out.Key("sha256"); text(out, folder.executable_sha256);
            out.Key("size"); out.Uint64(folder.executable_size);
            out.EndObject();
            out.Key("directory_bytes"); out.StartObject();
            for (std::size_t i = 0; i < game.directory_names.size() && i < folder.directories.size(); ++i)
            {
                out.Key(game.directory_names[i]); out.Uint64(folder.directories[i]);
            }
            out.EndObject();
            out.EndObject();
        }

        const Value& field(const Value& object, const char* name)
        {
            static const Value absent;
            if (!object.IsObject()) return absent;
            const auto found = object.FindMember(name);
            if (found == object.MemberEnd()) return absent;
            for (auto it = std::next(found); it != object.MemberEnd(); ++it)
                if (std::string_view(it->name.GetString(), it->name.GetStringLength()) == name) return absent;
            return found->value;
        }

        std::string_view string(const Value& value)
        {
            return value.IsString() ? std::string_view(value.GetString(), value.GetStringLength()) : std::string_view{};
        }

        fs::path read_path(const Value& value, bool moving = false)
        {
            const auto raw = string(value);
            if (raw.empty() || raw.find('\0') != raw.npos) return {};
            auto path = utils::string::utf8_to_path(std::string(raw));
            if (moving) path = move_path(path);
            return is_local_path(path) ? path : fs::path{};
        }

        std::optional<game_folder> read_folder(const Value& value, const bool update, const games::game_descriptor& game,
                                              bool moving)
        {
            if (!value.IsObject() || value.MemberCount() != 4) return std::nullopt;
            const auto path = read_path(field(value, "path"), moving);
            const auto version = string(field(value, "version"));
            if (path.empty() || version != (update ? game.update.version : game.base.version)) return std::nullopt;
            const auto& executable = field(value, "executable");
            if (!executable.IsObject() || executable.MemberCount() != 2) return std::nullopt;
            const auto digest = string(field(executable, "sha256"));
            const auto& size = field(executable, "size");
            if (!size.IsUint64() || !size.GetUint64() || digest.size() != 64 ||
                digest.find_first_not_of("0123456789abcdef") != digest.npos) return std::nullopt;
            const auto& totals = field(value, "directory_bytes");
            if (!totals.IsObject() || totals.MemberCount() != game.directory_names.size()) return std::nullopt;
            game_folder folder{path, std::string(version), size.GetUint64(), std::string(digest)};
            if (game.directory_names.size() > folder.directories.size()) return std::nullopt;
            for (std::size_t i = 0; i < game.directory_names.size(); ++i)
            {
                const auto& total = field(totals, game.directory_names[i]);
                if (!total.IsUint64()) return std::nullopt;
                folder.directories[i] = total.GetUint64();
            }
            return folder;
        }

        bool utc(const std::string_view value)
        {
            if (value.size() != 20) return false;
            constexpr std::string_view format = "0000-00-00T00:00:00Z";
            for (std::size_t i = 0; i < format.size(); ++i)
            {
                if (format[i] == '0' ? value[i] < '0' || value[i] > '9' : value[i] != format[i]) return false;
            }
            return true;
        }

        std::optional<std::string> read_small(const fs::path& path, const std::size_t limit)
        {
            const auto file = input_paths::inspect(path, false, true);
            if (file.error != input_paths::path_error::none || file.directory || file.length > limit) return std::nullopt;
            std::string bytes(static_cast<std::size_t>(file.length), '\0');
            if (!input_paths::read_at(file.pins.back().get(), 0, bytes)) return std::nullopt;
            return bytes;
        }

        std::optional<game_record> marked_record(const fs::path& install, const games::game_descriptor& game,
                                                 fs::path& source_path, std::string* original = nullptr)
        {
            auto bytes = read_small(game_directory(install, game) / game.record_file, 256 * 1024);
            if (!bytes) return std::nullopt;
            auto record = decode_game(*bytes, source_path, game, original != nullptr);
            const auto marker = read_small(install / game.ready_marker, 32);
            if (!marker || *marker != game.ready_text) return std::nullopt;
            if (original) *original = std::move(*bytes);
            return record;
        }

        bool same_previous_folder(const fs::path& recorded, const fs::path& expected)
        {
            // Never equate drives by suffix. Resolve short names only on a live, plain path.
            if (!input_paths::contains(expected.root_path(), recorded)) return false;
            const auto a = input_paths::inspect(recorded);
            const auto b = input_paths::inspect(expected);
            if (a.present || b.present)
            {
                std::error_code error;
                return a.directory && b.directory && a.error == input_paths::path_error::none &&
                    b.error == input_paths::path_error::none &&
                    fs::equivalent(input_paths::extended(a.path), input_paths::extended(b.path), error) && !error;
            }
            const auto gone = [](const input_paths::location& path)
            {
                return path.error == input_paths::path_error::missing || path.windows_error == ERROR_INVALID_DRIVE ||
                    path.windows_error == ERROR_NOT_READY;
            };
            if (!gone(a) || !gone(b)) return false;
            const auto& name = recorded.native();
            for (auto i = name.find(L'~'); i != name.npos; i = name.find(L'~', i + 1))
                if (name[i + 1] >= L'0' && name[i + 1] <= L'9') return false;
            return input_paths::contains(recorded, expected) && input_paths::contains(expected, recorded);
        }

        bool executable_present(const game_folder& folder, const games::game_descriptor& game, bool single_link = false)
        {
            const auto executable = input_paths::inspect(folder.path / game.source_executable);
            return executable.present && executable.error == input_paths::path_error::none &&
                !executable.directory && (!single_link || executable.links == 1) && executable.length == folder.executable_size;
        }
    }

    std::string encode_game(const game_record& record, const games::game_descriptor& game)
    {
        rapidjson::StringBuffer buffer;
        writer out(buffer);
        out.StartObject();
        out.Key("schema"); out.Int(1);
        out.Key("title_id"); out.String(game.title_id);
        out.Key("mode"); out.String(record.installed ? "installed" : "in_place");
        out.Key("base"); write_folder(out, record.base, game);
        if (record.update) { out.Key("update"); write_folder(out, *record.update, game); }
        out.Key("created_utc"); text(out, record.created_utc);
        out.EndObject();
        return std::string(buffer.GetString(), buffer.GetSize()) + '\n';
    }

    std::optional<game_record> decode_game(const std::string_view bytes, fs::path& source_path,
                                           const games::game_descriptor& game, bool moving)
    {
        rapidjson::Document doc;
        if (bytes.find('\0') != bytes.npos || doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size()).HasParseError() ||
            !doc.IsObject()) return std::nullopt;
        source_path = read_path(field(field(doc, "base"), "path"));
        const auto& schema = field(doc, "schema");
        const bool updated = doc.HasMember("update");
        if (updated && !*game.update.version) return std::nullopt;
        const auto mode = string(field(doc, "mode"));
        const auto created = string(field(doc, "created_utc"));
        if (doc.MemberCount() != (updated ? 6u : 5u) || !schema.IsInt() || schema.GetInt() != 1 ||
            (mode != "in_place" && mode != "installed") || string(field(doc, "title_id")) != game.title_id || !utc(created))
            return std::nullopt;
        auto base = read_folder(field(doc, "base"), false, game, moving);
        if (!base) return std::nullopt;
        auto update = updated ? read_folder(field(doc, "update"), true, game, moving) : std::nullopt;
        if (updated && !update) return std::nullopt;
        return game_record{std::move(*base), std::move(update), std::string(created), mode == "installed"};
    }

    fs::path game_directory(const fs::path& install, const games::game_descriptor& game)
    {
        return install / game.game_directory;
    }

    bool installed_paths_match(const game_record& record, const fs::path& install, const games::game_descriptor& game)
    {
        const auto root = game_directory(install, game);
        const auto same = [](const fs::path& a, const fs::path& b)
        {
            return input_paths::contains(a, b) && input_paths::contains(b, a);
        };
        return record.installed && same(record.base.path, root / "base") &&
            (!record.update || same(record.update->path, root / "update"));
    }

    fs::path move_path(fs::path path)
    {
        path.make_preferred();
        if (path.native().starts_with(L"\\\\?\\")) path = path.native().substr(4);
        if (path.has_relative_path() && !path.has_filename()) path = path.parent_path();
        return path;
    }

    std::optional<game_record> package_copy(const fs::path& install, const fs::path& previous,
                                            const games::game_descriptor& game, std::string& original)
    {
        if (!game.setup_packages) return std::nullopt;
        fs::path source;
        auto record = marked_record(install, game, source, &original);
        const auto old = game_directory(move_path(previous), game);
        if (!record || !record->installed || !same_previous_folder(record->base.path, old / "base") ||
            (record->update && !same_previous_folder(record->update->path, old / "update"))) return std::nullopt;

        // Status polls must not walk or hash the game. Inspect only the local executable paths.
        const auto root = game_directory(install, game);
        record->base.path = root / "base";
        if (record->update) record->update->path = root / "update";
        if (!executable_present(record->base, game, true) ||
            (record->update && !executable_present(*record->update, game, true))) return std::nullopt;
        return record;
    }

    bool verify_package_copy(const game_record& record, const games::game_descriptor& game,
                             const std::function<bool()>& cancel)
    {
        const auto matches = [&](const game_folder& folder, bool update)
        {
            const auto& expected = update ? game.update : game.base;
            std::vector<finding> findings;
            const auto actual = verify_folder(folder.path, update, expected.executable, expected.folder, findings, game, cancel);
            // Verify Files accepts extra files such as desktop.ini and rejects short directories.
            return findings_pass(findings) && actual.executable_size == folder.executable_size &&
                actual.executable_sha256 == folder.executable_sha256;
        };
        return matches(record.base, false) && (!record.update || matches(*record.update, true));
    }

    game_presence inspect_game(const fs::path& install)
    {
        return inspect_game(install, games::show23);
    }

    game_presence inspect_game(const fs::path& install, const games::game_descriptor& game)
    {
        game_presence result;
        const auto marker_path = install / game.ready_marker;
        if (input_paths::inspect(marker_path).error == input_paths::path_error::missing) return result;
        result.state = record_state::invalid;
        result.record = marked_record(install, game, result.source_path);
        if (result.record && result.record->installed && !installed_paths_match(*result.record, install, game))
            result.record.reset();
        if (!result.record || !executable_present(result.record->base, game)) return result;
        if (result.record->update && !executable_present(*result.record->update, game))
        {
            result.source_path = result.record->update->path;
            return result;
        }
        result.state = record_state::ready;
        return result;
    }
}
