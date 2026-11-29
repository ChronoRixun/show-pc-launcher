#pragma once

#include <filesystem>

namespace commands
{
    // Returns a settings error code on failure. The caller restarts only after success.
    const char* switch_data_root(const std::filesystem::path& source, const std::filesystem::path& destination,
                                 bool to_portable, bool versioned);
}
