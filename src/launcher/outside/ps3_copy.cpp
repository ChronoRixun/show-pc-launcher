#include "std_include.hpp"
#include "ps3_copy.hpp"

#include "show23/input_bytes.hpp"
#include "show23/input_paths.hpp"
#include "show23/sfo.hpp"

namespace outside
{
    namespace
    {
        namespace paths = show23::input_paths;
        using show23::input_bytes::integer;

        constexpr std::size_t max_path_length = 180; // leaves room for the game's own folders below 260

        std::string read_start(const paths::location& file, const std::size_t size)
        {
            std::string bytes(static_cast<std::size_t>((std::min)(static_cast<std::uint64_t>(size), file.length)), '\0');
            return !bytes.empty() && paths::read_at(file.pins.back().get(), 0, bytes) ? bytes : std::string{};
        }

        bool usable(const paths::location& place, const bool directory)
        {
            return place.error == paths::path_error::none && place.present && place.directory == directory;
        }

        // A 64-bit big-endian PowerPC executable's entry and loaded parts; nullopt for anything else.
        std::optional<elf_layout> read_layout(const paths::location& file)
        {
            const auto header = read_start(file, 4096);
            constexpr std::size_t header_size = 64, entry_size = 56;
            if (header.size() < header_size || !header.starts_with("\x7f" "ELF") || header[4] != 2 || header[5] != 2 ||
                integer(header, 18, 2, true) != 21 || integer(header, 54, 2, true) != entry_size) return std::nullopt;
            const auto table = integer(header, 32, 8, true);
            const auto count = integer(header, 56, 2, true);
            if (count > 32 || !show23::input_bytes::range(table, count * entry_size, header.size())) return std::nullopt;
            elf_layout result{integer(header, 24, 8, true), {}};
            std::size_t loaded{};
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto at = static_cast<std::size_t>(table) + i * entry_size;
                if (integer(header, at, 4, true) != 1) continue; // PT_LOAD
                const elf_segment segment{integer(header, at + 16, 8, true), integer(header, at + 32, 8, true), integer(header, at + 40, 8, true)};
                // The PS3's executables also have empty parts; they load nothing.
                if (!segment.memory_size) continue;
                if (loaded == result.segments.size() ||
                    !show23::input_bytes::range(integer(header, at + 8, 8, true), segment.file_size, file.length)) return std::nullopt;
                result.segments[loaded++] = segment;
            }
            return loaded == result.segments.size() ? std::optional(result) : std::nullopt;
        }

        // An image is encrypted unless its first sector starts with four zero bytes: otherwise the list of
        // its unencrypted areas is there.
        const char* image_problem(const paths::location& file)
        {
            const auto start = read_start(file, 4);
            return start == std::string(4, '\0') ? "image" : "encryptedImage";
        }
    }

    unsigned system_code_page()
    {
        // What Windows itself starts with, also with its own UTF-8 option turned on.
        wchar_t text[16]{};
        DWORD size = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Nls\\CodePage", L"ACP", RRF_RT_REG_SZ, nullptr, text,
                         &size) == ERROR_SUCCESS)
            if (const auto value = std::wcstoul(text, nullptr, 10); value && IsValidCodePage(value)) return value;
        DWORD value{};
        if (GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                            reinterpret_cast<wchar_t*>(&value), sizeof(value) / sizeof(wchar_t)) && value && IsValidCodePage(value)) return value;
        return 1252;
    }

    bool passable_path(const fs::path& path, const unsigned code_page)
    {
        const auto& text = path.native();
        if (text.empty() || text.size() > max_path_length || text.find(L'"') != text.npos) return false;
        const auto length = static_cast<int>(text.size());
        std::string bytes(max_path_length + 1, '\0');
        // Fails for a text that gets too long.
        const auto size = WideCharToMultiByte(code_page, 0, text.data(), length, bytes.data(), static_cast<int>(bytes.size()), nullptr, nullptr);
        if (size <= 0 || static_cast<std::size_t>(size) > max_path_length) return false;
        bytes.resize(static_cast<std::size_t>(size));
        // The way back shows whether anything was lost or replaced by a similar character.
        std::wstring back(text.size() + 1, L'\0');
        const auto returned = MultiByteToWideChar(code_page, 0, bytes.data(), size, back.data(), static_cast<int>(back.size()));
        if (returned != length || back.compare(0, text.size(), text) != 0) return false;
        // In some East Asian code pages the second half of a character is the byte of a backslash, and the
        // programs would take it for a folder.
        return std::ranges::count(bytes, '\\') == std::ranges::count(text, L'\\');
    }

    copy_result check_copy(const fs::path& folder, const fs::path& eboot, const copy_reference& expected)
    {
        copy_result result;
        const auto fail = [&](const char* problem, std::string found = {})
        {
            result.problem = problem;
            result.found = std::move(found);
            return result;
        };
        const auto chosen = paths::inspect(folder, true, true);
        if (usable(chosen, false)) return fail(image_problem(chosen));
        if (!usable(chosen, true)) return fail("folder");
        result.folder = chosen.path;
        if (CompareStringOrdinal(result.folder.filename().c_str(), -1, L"PS3_GAME", -1, TRUE) == CSTR_EQUAL)
            result.folder = result.folder.parent_path();

        const auto game = result.folder / "PS3_GAME";
        if (!usable(paths::inspect(game, true), true)) return fail("noGame");
        const auto info = paths::inspect(game / "PARAM.SFO", true, true);
        if (!usable(info, false)) return fail("noGame");
        if (info.length > show23::sfo_limit) return fail("damaged");
        const auto bytes = read_start(info, show23::sfo_limit);
        const auto title = show23::sfo_text(bytes, "TITLE_ID");
        if (!title) return fail("damaged");
        if (*title != expected.title_id) return fail("otherGame", *title);
        // Discs name their version in VERSION and in APP_VER. Each one that is there has to fit.
        bool named{};
        for (const auto* field : {"VERSION", "APP_VER"})
        {
            const auto version = show23::sfo_text(bytes, field);
            if (!version) return fail("damaged");
            if (version->empty()) continue;
            if (*version != expected.version) return fail("otherVersion", *version);
            named = true;
        }
        if (!named) return fail("damaged");
        if (!usable(paths::inspect(game / "USRDIR", true), true)) return fail("incomplete", "USRDIR");
        for (const auto* name : {"SPECIALWAD.SDAT", "SPECIALWADHDR.SDAT"})
            if (!usable(paths::inspect(game / "USRDIR" / name, true), false)) return fail("incomplete", name);
        if (!passable_path(result.folder)) return fail("path");

        const auto file = paths::inspect(eboot.empty() ? game / "USRDIR" / "EBOOT.ELF" : eboot, true, true);
        if (!usable(file, false)) return fail("eboot");
        result.eboot = file.path;
        if (read_start(file, 4) == std::string_view("SCE\0", 4)) return fail("ebootEncrypted");
        const auto layout = read_layout(file);
        if (!layout) return fail("ebootFormat");
        if (*layout != expected.executable) return fail("ebootOther");
        if (!passable_path(result.eboot)) return fail("path");
        return result;
    }
}
