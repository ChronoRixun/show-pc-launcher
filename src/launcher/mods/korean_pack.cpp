#include "std_include.hpp"
#include "korean_pack.hpp"

#include "show23/child_process.hpp"
#include "show23/input_paths.hpp"
#include "tools/archive.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/logger.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

#include <array>
#include <charconv>
#include <sstream>

namespace korean_pack
{
    namespace
    {
        namespace paths = show23::input_paths;

        constexpr std::uint64_t manifest_limit = 4ull * 1024 * 1024; // version 066 has 278 KB
        constexpr std::string_view failed = "Korean translation import failed: ";
        constexpr std::string_view reason_line = "[korean26] reason=";

        std::size_t append(void* state, mz_uint64, const void* bytes, const std::size_t size)
        {
            auto& text = *static_cast<std::string*>(state);
            if (size > manifest_limit - text.size()) return 0;
            text.append(static_cast<const char*>(bytes), size);
            return size;
        }

        bool same_format(const std::string& text)
        {
            const std::string_view body = std::string_view(text).starts_with("\xef\xbb\xbf")
                ? std::string_view(text).substr(3) : std::string_view(text);
            rapidjson::Document doc;
            doc.Parse(body.data(), body.size());
            if (doc.HasParseError() || !doc.IsObject()) return false;
            const auto field = [&](const char* name) -> std::string_view
            {
                const auto member = doc.FindMember(name);
                return member != doc.MemberEnd() && member->value.IsString()
                    ? std::string_view(member->value.GetString(), member->value.GetStringLength()) : std::string_view{};
            };
            return field("title_id") == "PPSA30630" && field("schema").starts_with("mlb26-");
        }

        // The text between two parts of a message, for the values the page shows.
        std::string between(std::string_view text, std::string_view before, std::string_view after)
        {
            const auto start = text.find(before);
            if (start == text.npos) return {};
            text.remove_prefix(start + before.size());
            const auto end = after.empty() ? text.size() : text.find(after);
            return end == text.npos ? std::string{} : std::string(text.substr(0, (std::min)(end, std::size_t{260})));
        }
    }

    archive_kind identify(const fs::path& zip, const std::string_view manifest)
    {
        archive::zip_reader reader;
        if (reader.open(zip) != archive::zip_open::success) return archive_kind::unrelated;
        auto found = archive_kind::unrelated;
        for (mz_uint index = 0; index < reader.count(); ++index)
        {
            const auto entry = reader.entry(index, true);
            if (!entry || entry->size > manifest_limit) continue;
            const auto slash = entry->name.rfind('/');
            if (std::string_view(entry->name).substr(slash == std::string::npos ? 0 : slash + 1) != "manifest.json") continue;
            std::string text;
            if (!reader.extract(index, append, &text) || text.size() != entry->size) continue;
            if (versions::sha256(text) == manifest) return archive_kind::supported;
            if (same_format(text)) found = archive_kind::other_version;
        }
        return found;
    }

    std::optional<unsigned> parse_progress(std::string_view line)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
        constexpr std::string_view prefix = "Building the Korean translation: ";
        if (!line.starts_with(prefix) || !line.ends_with('%')) return std::nullopt;
        line.remove_prefix(prefix.size());
        line.remove_suffix(1);
        unsigned value{};
        const auto end = std::from_chars(line.data(), line.data() + line.size(), value);
        return end.ec == std::errc{} && end.ptr == line.data() + line.size() && value <= 100
            ? std::optional(value) : std::nullopt;
    }

    game_mods::error_detail classify(const std::string_view message, const std::string_view reason)
    {
        const auto has = [&](std::string_view part) { return message.find(part) != message.npos; };
        const auto game_file = [&]() -> game_mods::error_detail
        {
            auto file = between(message, "your game folder has no ", {});
            for (const auto* end : {" is not the original one", " is shorter than the original"})
                if (file.empty()) file = between(message, "your game file ", end);
            return {"koreanGameFile", {{"file", file.empty() ? "app0" : std::move(file)}}};
        };
        const auto space = [&]() -> game_mods::error_detail
        {
            auto size = between(message, "about ", " is needed");
            return {"koreanSpace", {{"size", size.empty() ? "3 GB" : std::move(size)}}};
        };
        if (reason == "game-not-original") return game_file();
        if (reason == "no-space") return space();
        if (reason == "game-folder") return {"koreanGameFolder", {}};
        if (reason == "zip-damaged") return {"koreanZip", {}};
        if (reason == "other-version") return {"koreanVersion", {}};
        if (!reason.empty()) return {"koreanFailed", {}}; // other, target-exists (our own folder) and later words

        if (has("your game folder has no ") || has("your game file ")) return game_file();
        if (has("choose your PS5 app0 game folder")) return {"koreanGameFolder", {}};
        if (has("not enough free space")) return space();
        for (const auto* part : {" in the ZIP is damaged", "is missing from the ZIP", " in the ZIP is too large", "the ZIP contains ",
                                 "protected with a password", "this is not the supported Korean translation", "became larger than expected",
                                 "is not a zip file", "Bad CRC-32"})
            if (has(part)) return {"koreanZip", {}};
        return {"koreanFailed", {}};
    }

    std::optional<tool> find_tool(const fs::path& package_root, const fs::path& python)
    {
        const tool found{python, package_root / "tools" / "korean26.py"};
        std::istringstream sums(versions::read_record(package_root / "SHA256SUMS.txt", 8 * 1024 * 1024));
        const auto name = [&](const fs::path& file) { return utils::string::convert(file.lexically_relative(package_root).generic_wstring()); };
        std::string script_sha, python_sha;
        for (std::string line; std::getline(sums, line);)
        {
            if (line.ends_with('\r')) line.pop_back();
            if (line.size() < 67) continue;
            const auto file = std::string_view(line).substr(66);
            if (file == name(found.script)) script_sha = line.substr(0, 64);
            else if (file == name(found.python)) python_sha = line.substr(0, 64);
        }
        const auto matches = [](const fs::path& file, const std::string& wanted)
        {
            const auto location = paths::inspect(file, false, true);
            return !wanted.empty() && location.error == paths::path_error::none && !location.directory &&
                location.links == 1 && paths::sha256(location) == wanted;
        };
        if (!matches(found.script, script_sha) || !matches(found.python, python_sha)) return std::nullopt;
        return found;
    }

    std::optional<std::string> installed(const fs::path& game_dir)
    {
        // The tool writes the same title, author and version into every pack.json, whatever the folder is called.
        for (const auto& mod : game_mods::list(game_dir, {}, "show26"))
            if (mod.name == folder_name || (mod.author == "Korean PS5 community" && mod.version == "066" &&
                mod.title.starts_with("Korean PS5 community translation"))) return mod.name;
        return std::nullopt;
    }

    bool build(const tool& tool, const fs::path& zip, const fs::path& game, const fs::path& output, const fs::path& logs,
               const std::function<void(unsigned)>& progress, game_mods::error_detail& detail)
    {
        detail = {"koreanFailed", {}};
        const auto folder = paths::ensure_directory(logs);
        if (folder.error != paths::path_error::none || !folder.directory) return false;
        const auto log = folder.path / ("korean-" + versions::request_id() + ".log");
        const paths::handle logfile(CreateFileW(paths::extended(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE read{}, write{};
        if (!logfile || !CreatePipe(&read, &write, &inherit, 0)) return false;
        const paths::handle reader(read);
        paths::handle writer(write);
        if (!SetHandleInformation(reader.get(), HANDLE_FLAG_INHERIT, 0)) return false;
        const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        const std::vector<std::wstring> args{L"-E", L"-s", L"-B", L"-u", L"-X", L"utf8", tool.script.native(),
            zip.native(), game.native(), output.native()};
        show23::child_process child;
        if (!input || !child.start(tool.python, tool.script.parent_path().parent_path(), args, input.get(), writer.get(), true))
            return false;
        writer = {};

        std::string line, last, reason;
        std::size_t logged{};
        const auto finish_line = [&]
        {
            if (const auto percent = parse_progress(line)) { if (progress) progress(*percent); }
            else if (const auto at = line.find(failed); at != line.npos) last = line.substr(at + failed.size());
            else if (line.starts_with(reason_line))
            {
                reason = line.substr(reason_line.size());
                while (reason.ends_with('\r') || reason.ends_with(' ')) reason.pop_back();
            }
            line.clear();
        };
        const auto drain = [&]
        {
            std::array<char, 4096> bytes{};
            for (;;)
            {
                DWORD pending{}, count{};
                if (!PeekNamedPipe(reader.get(), nullptr, 0, nullptr, &pending, nullptr) || !pending ||
                    !ReadFile(reader.get(), bytes.data(), (std::min)(pending, static_cast<DWORD>(bytes.size())), &count, nullptr) || !count)
                    return;
                if (logged < 256 * 1024)
                {
                    DWORD written{};
                    WriteFile(logfile.get(), bytes.data(), count, &written, nullptr);
                    logged += written;
                }
                for (const char c : std::string_view(bytes.data(), count))
                {
                    if (c == '\n') finish_line();
                    else if (line.size() < 2048) line += c;
                }
            }
        };
        while (child.running())
        {
            drain();
            Sleep(35);
        }
        const auto code = child.exit_code();
        const bool stopped = child.stop();
        drain();
        finish_line();
        utils::logger::write("show26: Korean translation {} (exit code {}, {})", code == 0u ? "made" : "not made",
            code ? std::to_string(*code) : "unknown", utils::string::path_to_utf8(log.filename()));
        if (stopped && code == 0u && fs::is_regular_file(output / "pack.json"))
        {
            detail = {};
            return true;
        }
        detail = classify(last, reason);
        return false;
    }
}
