#pragma once

#include "log_bundle.hpp"
#include <string>
#include <rapidjson/document.h>

namespace support
{
    // Probe local system and install metadata with a shared time budget.
    bundle_system read_bundle_system(const std::filesystem::path& data, const std::filesystem::path& install,
                                    const std::filesystem::path& progress, std::wstring_view stem, bool mods,
                                    std::optional<std::string> show26_render);
    void remember_display();
    void write_diagnostics(rapidjson::Document& out);
    bool copy_text(const std::string& text, void* owner_window);
}
