#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace show23
{
    inline constexpr std::size_t sfo_limit = 64 * 1024;

    struct sfo_metadata
    {
        std::string title;
        std::string content_id;
        std::string category;
        std::string version;
    };

    // Malformed data returns nullopt. An absent key is left empty so its check can report it.
    std::optional<sfo_metadata> read_sfo(std::string_view bytes);

    // One text field; empty when it is absent. nullopt for a malformed file, or when the field is there
    // twice, is a number or holds anything but plain characters.
    std::optional<std::string> sfo_text(std::string_view bytes, std::string_view name);

    // What the launcher, the preparation scripts and the engine read from a game's param.sfo.
    struct sfo_reference
    {
        std::string_view title_id, content_id, category, version, title;
        std::uint32_t attribute{};
    };

    // Empty when every field the runtime reads has the reference's value. Otherwise the first field that is
    // missing, repeated or different, or "PSF" for a malformed file. Extraction tools may drop or rewrite
    // fields that only describe the package (PUBTOOLINFO, PUBTOOLVER), so those are not compared.
    std::string sfo_difference(std::string_view bytes, const sfo_reference& expected);
}
