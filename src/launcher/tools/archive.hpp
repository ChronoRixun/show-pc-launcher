#pragma once

#include "show23/input_paths.hpp"
#include <miniz.h>

#include <cstdio>
#include <functional>

namespace archive
{
    struct zip_entry
    {
        std::string name;
        std::filesystem::path relative;
        std::uint64_t size;
        bool directory;
        std::uint64_t compressed_size;
    };

    struct zip_limits
    {
        mz_uint entries = 32768;
        std::uint64_t file_bytes = 4ull * 1024 * 1024 * 1024;
        std::uint64_t total_bytes = 16ull * 1024 * 1024 * 1024;
        std::uint64_t reserve_bytes = 1024ull * 1024 * 1024;
        unsigned reserve_percent{};
        std::uint64_t metadata_bytes = 16ull * 1024 * 1024;
    };

    enum class zip_open { success, invalid, too_many_entries, metadata_limit };

    class zip_reader
    {
    public:
        zip_reader() = default;
        zip_reader(const zip_reader&) = delete;
        zip_reader& operator=(const zip_reader&) = delete;
        ~zip_reader();

        zip_open open(const std::filesystem::path& source, const zip_limits& limits = {});
        mz_uint count();
        std::optional<zip_entry> entry(mz_uint index, bool plain_files_only = false);
        bool extract(mz_uint index, mz_file_write_func callback, void* state, const std::function<bool()>& cancelled = {});

    private:
        FILE* file_{};
        mz_zip_archive zip_{};
        bool opened_{};
    };

    struct output_file
    {
        show23::input_paths::location parent;
        show23::input_paths::handle file;

        bool write(const void* bytes, std::size_t size) const;
    };

    // Creates a new file below root and keeps the checked ancestors pinned while it is open.
    output_file create_output(const std::filesystem::path& root, const std::filesystem::path& relative);

    // Creates a fresh staging directory for an archive and removes it on failure.
    std::string extract_zip(const std::filesystem::path& source, const std::filesystem::path& into,
                            const zip_limits& limits = {}, std::string_view label = "mod ZIP",
                            const std::function<bool()>& cancelled = {});
}
