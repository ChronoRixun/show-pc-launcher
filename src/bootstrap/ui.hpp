#pragma once

#include <versions/records.hpp>

namespace bootstrap
{
    void log(const versions::fs::path& root, std::string_view line);
    enum class answer { close, wait, previous, retry };
    answer dialog(const versions::fs::path& root, std::wstring title, std::wstring detail, std::string_view newest,
        bool can_wait = false, std::string_view previous = {}, bool can_retry = false, bool release_page = true);
    struct file_check_cancelled {};
    versions::verification check_trial(const versions::fs::path& folder, versions::trial_snapshot& snapshot,
        bool quiet, bool interrupted);
    bool print_folder(std::string_view folder);
}
