#include "std_include.hpp"
#include "downloaded_zip.hpp"
#include "show23/input_paths.hpp"
#include "updater/versioned_update_files.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <versions/records.hpp>

namespace downloaded_zip
{
    namespace
    {
        namespace paths = show23::input_paths;

        bool valid(const asset& entry)
        {
            return entry.size && entry.sha256.size() == 64 &&
                entry.sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
        }

        result write_failure(DWORD error)
        {
            return error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL ? result::space : result::io;
        }

        template <typename Read>
        bool stream(const paths::location& source, const checked_download::cancel_check& stopped, Read read)
        {
            std::vector<char> buffer(256 * 1024);
            for (std::uint64_t offset = 0; offset < source.length;)
            {
                const auto count = static_cast<DWORD>(std::min<std::uint64_t>(buffer.size(), source.length - offset));
                if (stopped() || !paths::read_at(source.pins.back().get(), offset, std::span(buffer).first(count)) ||
                    !read(buffer.data(), count)) return false;
                offset += count;
            }
            return !stopped();
        }

        std::string hash(const paths::location& source, const checked_download::cancel_check& stopped)
        {
            utils::cryptography::sha256::stream digest;
            const auto read = stream(source, stopped, [&](const char* data, DWORD count)
            {
                digest.update(data, count);
                return true;
            });
            return read ? digest.finish_hex() : std::string{};
        }

        result keep(const fs::path& target, const paths::location& source, const asset& expected,
                    const checked_download::cancel_check& stopped)
        {
            {
                const auto cached = paths::inspect(target, true, true);
                if (cached.error != paths::path_error::none || (cached.present && (cached.directory || cached.links != 1)))
                    return result::io;
                if (cached.present && cached.length == expected.size && hash(cached, stopped) == expected.sha256)
                    return result::ok;
            }
            if (stopped()) return result::cancelled;
            const auto free = paths::free_space(target.parent_path());
            if (!free) return result::io;
            if (!versioned_update_files::has_space(*free, expected.size, 0)) return result::space;
            const auto temp = paths::extended(target.parent_path() / (".partial-" + versions::request_id()));
            const auto dest = paths::extended(target);
            paths::handle output(CreateFileW(temp.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!output) return write_failure(GetLastError());
            const auto clean = utils::finally([&]
            {
                if (!output) return;
                FILE_DISPOSITION_INFO remove{TRUE};
                SetFileInformationByHandle(output.get(), FileDispositionInfo, &remove, sizeof(remove));
            });
            utils::cryptography::sha256::stream digest;
            auto failure = result::io;
            const auto copied = stream(source, stopped, [&](const char* data, DWORD count)
            {
                DWORD written{};
                digest.update(data, count);
                if (!WriteFile(output.get(), data, count, &written, nullptr))
                {
                    failure = write_failure(GetLastError());
                    return false;
                }
                return written == count;
            });
            if (!copied) return stopped() ? result::cancelled : failure;
            if (digest.finish_hex() != expected.sha256) return result::mismatch;
            if (!FlushFileBuffers(output.get())) return write_failure(GetLastError());
            if (stopped()) return result::cancelled;

            // Publish the exact file held open above. The pinned parent cannot be renamed.
            const auto bytes = dest.size() * sizeof(wchar_t);
            std::vector<std::byte> record(sizeof(FILE_RENAME_INFO) + bytes);
            auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(record.data());
            rename->ReplaceIfExists = TRUE;
            rename->FileNameLength = static_cast<DWORD>(bytes);
            std::memcpy(rename->FileName, dest.data(), bytes);
            if (!SetFileInformationByHandle(output.get(), FileRenameInfo, rename, static_cast<DWORD>(record.size())))
                return result::io;
            output = {};
            return result::ok;
        }
    }

    std::string_view code(const result failure)
    {
        switch (failure)
        {
        case result::mismatch: return "mismatch";
        case result::missing: return "missing";
        case result::space: return "space";
        case result::io: return "io";
        case result::cancelled: return "cancelled";
        default: return {};
        }
    }

    fs::path cache_file(const fs::path& directory, const asset& expected)
    {
        return directory / (expected.sha256 + ".zip");
    }

    result import(const fs::path& directory, const std::span<const asset> expected,
                  const std::span<const fs::path> selected, const checked_download::cancel_check& cancelled)
    {
        const auto stopped = [&] { return cancelled && cancelled(); };
        if (expected.empty() || selected.empty() || !std::ranges::all_of(expected, valid)) return result::io;
        const auto cache = paths::ensure_directory(directory);
        if (!cache.directory || cache.error != paths::path_error::none) return result::io;
        std::vector<bool> held(expected.size());
        for (const auto& path : selected)
        {
            if (stopped()) return result::cancelled;
            const auto source = paths::inspect(path, false, true);
            if (source.error != paths::path_error::none || !source.present || source.directory) return result::io;
            if (std::ranges::none_of(expected, [&](const auto& entry) { return source.length == entry.size; }))
                return result::mismatch;
            const auto digest = hash(source, stopped);
            if (digest.empty()) return stopped() ? result::cancelled : result::io;
            bool matched{};
            for (std::size_t i = 0; i < expected.size(); ++i)
            {
                const auto& entry = expected[i];
                if (source.length != entry.size || digest != entry.sha256) continue;
                matched = true;
                if (held[i]) continue;
                const auto failure = keep(cache_file(cache.path, entry), source, entry, stopped);
                if (failure != result::ok) return failure;
                held[i] = true;
            }
            if (!matched) return result::mismatch;
        }
        for (std::size_t i = 0; i < expected.size(); ++i)
        {
            if (held[i]) continue;
            const auto& entry = expected[i];
            const auto cached = paths::inspect(cache_file(cache.path, entry), true, true);
            if (!cached.present || cached.directory || cached.links != 1 || cached.length != entry.size ||
                hash(cached, stopped) != entry.sha256)
                return stopped() ? result::cancelled : result::missing;
        }
        return result::ok;
    }
}
