#pragma once

#include "show23/input_paths.hpp"

namespace show26
{
    namespace fs = std::filesystem;

    // The first byte of a file, locked against every other process, also in another Windows session.
    class byte_lock
    {
    public:
        explicit byte_lock(const fs::path& path, const unsigned tries = 1)
            : file_(CreateFileW(show23::input_paths::extended(path).c_str(), GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr))
        {
            for (unsigned i = 0; file_ && !locked_ && i < tries; ++i)
            {
                if (i) Sleep(100);
                locked_ = LockFile(file_.get(), 0, 0, 1, 0) != FALSE;
            }
        }
        ~byte_lock()
        {
            if (locked_) UnlockFile(file_.get(), 0, 0, 1, 0);
        }
        byte_lock(const byte_lock&) = delete;
        byte_lock& operator=(const byte_lock&) = delete;
        explicit operator bool() const { return locked_; }

    private:
        show23::input_paths::handle file_;
        bool locked_{};
    };

    // play26.py and carry26.py lock this for as long as they use the run.
    inline fs::path run_lock(const fs::path& run) { return run / ".play26.lock"; }
}
