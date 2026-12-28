#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

// Checks the player's own copy of a PS3 game for an outside game's program
// (docs/outside-games.md#the-players-copy): an unpacked game folder or a plain disc image, and the
// decrypted EBOOT.ELF. Read only: nothing is written, moved or renamed. Keys play no part: an encrypted
// executable or disc image is refused, and no key file is looked for.
namespace outside
{
    namespace fs = std::filesystem;

    // One loaded part of the executable, as its program headers describe it.
    struct elf_segment
    {
        std::uint64_t address, file_size, memory_size;
        bool operator==(const elf_segment&) const = default;
    };

    // The layout of the one build the author's program was made from. Another version of the game has
    // another layout, so this tells 01.00 from an updated executable.
    struct elf_layout
    {
        std::uint64_t entry;
        std::array<elf_segment, 2> segments;
        bool operator==(const elf_layout&) const = default;
    };

    struct copy_reference
    {
        std::string_view title_id; // "BCUS01089"
        std::string_view version;  // "01.00"
        elf_layout executable;
    };

    // `problem` is empty when the copy fits, else one of: folder, image, encryptedImage, noGame, damaged,
    // otherGame, otherVersion, incomplete, path, eboot, ebootEncrypted, ebootFormat, ebootOther.
    // `found` is what was there instead (a title ID, a version or a file name).
    struct copy_result
    {
        std::string problem, found;
        fs::path folder; // the folder that holds PS3_GAME, or the disc image
        fs::path eboot;
        bool image{};    // `folder` is a disc image
    };

    // `folder` holds PS3_GAME, is PS3_GAME itself, or is a disc image. An empty `eboot` means
    // PS3_GAME/USRDIR/EBOOT.ELF in that folder, or EBOOT.ELF beside the image.
    copy_result check_copy(const fs::path& folder, const fs::path& eboot, const copy_reference& expected);

    // The code page Windows gives to programs that don't choose one. This launcher chose UTF-8 for itself
    // (resource/app.manifest), so GetACP() answers for the launcher only and is no help here.
    unsigned system_code_page();

    // The authors' programs read their arguments in the system's code page and into short buffers. A path
    // that would arrive changed or cut off is refused here instead of failing in the program.
    bool passable_path(const fs::path& path, unsigned code_page = system_code_page());
}
