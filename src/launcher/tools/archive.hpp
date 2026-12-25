#pragma once

#include "show23/input_paths.hpp"
#include <miniz.h>

#include <array>
#include <cstdio>
#include <functional>

namespace archive
{
    // A WinZip AES entry (compression method 99 with a 0x9901 extra field).
    struct aes_entry
    {
        unsigned version; // 1 (AE-1, CRC checked) or 2 (AE-2, no CRC)
        unsigned strength; // 1, 2 or 3: AES-128, AES-192 or AES-256
        unsigned method; // the real compression method: 0 (stored) or 8 (deflate)
    };

    struct zip_entry
    {
        std::string name; // UTF-8, decoded and with '/' separators for player archives
        std::filesystem::path relative;
        std::uint64_t size;
        bool directory;
        std::uint64_t compressed_size;
        std::optional<aes_entry> aes{};
        unsigned method{};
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

    // Why entry() refused an entry.
    enum class entry_problem { none, unsafe, encrypted, zipcrypto, unsupported };

    struct entry_issue
    {
        entry_problem problem{};
        std::string name; // printable and length-capped, for messages
    };

    struct entry_options
    {
        // Player archives: a name without the UTF-8 flag may come from an Info-ZIP Unicode Path
        // field or the legacy code page (CP437), and '\' separates folders. Off for the launcher's
        // own downloads, which must use strict UTF-8 names with '/'.
        bool player_names{};
        // Accept WinZip AES entries (zip_entry::aes is set). Other encryption is always refused.
        bool allow_aes{};
    };

    // A password or key that is wiped when it goes away. Move-only.
    class secret
    {
    public:
        secret() = default;
        explicit secret(std::string_view value);
        ~secret();
        secret(secret&& other) noexcept;
        secret& operator=(secret&& other) noexcept;
        secret(const secret&) = delete;
        secret& operator=(const secret&) = delete;

        std::string_view view() const { return {value_.data(), value_.size()}; }
        bool empty() const { return value_.empty(); }

    private:
        void wipe();
        std::string value_;
    };

    // Overwrites memory the compiler may not optimise away.
    void wipe(void* data, std::size_t size);

    // The decryption key of one AES entry, only handed out after its password check value and
    // HMAC-SHA1 authentication code over the whole ciphertext matched.
    struct aes_key
    {
        mz_uint index{};
        unsigned length{};
        std::array<unsigned char, 32> key{};

        aes_key() = default;
        ~aes_key();
        aes_key(aes_key&& other) noexcept;
        aes_key& operator=(aes_key&& other) noexcept;
        aes_key(const aes_key&) = delete;
        aes_key& operator=(const aes_key&) = delete;
    };

    enum class aes_check { ok, wrong_password, damaged, cancelled };

    class zip_reader
    {
    public:
        zip_reader() = default;
        zip_reader(const zip_reader&) = delete;
        zip_reader& operator=(const zip_reader&) = delete;
        ~zip_reader();

        zip_open open(const std::filesystem::path& source, const zip_limits& limits = {});
        mz_uint count();
        bool has_name(const char* name);
        std::optional<zip_entry> entry(mz_uint index, bool plain_files_only = false, entry_issue* issue = nullptr,
                                       entry_options options = {});
        // Checks the password against an AES entry, then authenticates its ciphertext.
        aes_check unlock(mz_uint index, std::string_view password, aes_key& key, const std::function<bool()>& cancelled = {});
        // An AES entry needs the key unlock() produced for it.
        bool extract(mz_uint index, mz_file_write_func callback, void* state, const std::function<bool()>& cancelled = {},
                     const aes_key* key = nullptr, entry_options options = {});

    private:
        bool extract_aes(mz_uint index, const mz_zip_archive_file_stat& info, const zip_entry& item, std::string_view raw,
                         mz_file_write_func callback, void* state, const std::function<bool()>& cancelled, const aes_key& key);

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

    // A printable, length-capped form of an entry name for messages.
    std::string display_name(std::string_view name);

    // Why extract_zip stopped, for translated messages: a code and the entry it names, if any.
    struct zip_failure
    {
        std::string code;
        std::string name;
        std::uint64_t needed{}; // with "diskSpace": the free space the whole archive needs, reserve included
    };

    struct extract_options
    {
        entry_options entries{};
        const secret* password{};
        // How far the unpacking is, in bytes; called every few megabytes and at the end.
        std::function<void(std::uint64_t done, std::uint64_t total)> progress{};
    };

    // Creates a fresh staging directory for an archive and removes it on failure.
    std::string extract_zip(const std::filesystem::path& source, const std::filesystem::path& into,
                            const zip_limits& limits = {}, std::string_view label = "mod ZIP",
                            const std::function<bool()>& cancelled = {});
    std::string extract_zip(const std::filesystem::path& source, const std::filesystem::path& into,
                            const zip_limits& limits, std::string_view label, const std::function<bool()>& cancelled,
                            const extract_options& options, zip_failure* failure);
}
