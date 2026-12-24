#include "rapidjson_config.hpp"
#include <brand.hpp>
#include "properties.hpp"

#include "finally.hpp"

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "logger.hpp"
#include "nt.hpp"
#include "flags.hpp"
#include <ShlObj.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace utils::properties
{
    namespace
    {
        namespace fs = std::filesystem;
        using clock = std::chrono::steady_clock;
        using namespace std::chrono_literals;
        // Another process or thread may be flushing its own save to a slow disk: giving up on the mutex would
        // lose this one. Once we hold it, a program that has the file open gets a much shorter wait.
        constexpr auto lock_wait = 2s;
        constexpr auto access_wait = 250ms;
        constexpr std::wstring_view damaged_prefix = L"properties.damaged-";

        const fs::path& get_properties_file()
        {
            static const auto props = []
            {
                auto path = (get_appdata_path() / "user" / "properties.json").lexically_normal().make_preferred();
                const auto& name = path.native();
                if (name.starts_with(LR"(\\?\)") || name.starts_with(LR"(\\.\)") || !path.is_absolute())
                    return path;
                if (name.starts_with(LR"(\\)")) return fs::path(LR"(\\?\UNC\)" + name.substr(2));
                return fs::path(LR"(\\?\)" + name);
            }();
            return props;
        }

        named_mutex& settings_mutex()
        {
            static named_mutex mutex{brand::properties_mutex};
            return mutex;
        }

        std::unique_lock<named_mutex> lock_until(clock::time_point deadline)
        {
            auto& mutex = settings_mutex();
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - clock::now());
            if (mutex.try_lock((std::max)(0ms, remaining))) return {mutex, std::adopt_lock};
            return {};
        }

        // Every read and replacement in a transaction shares one deadline.
        template <typename Operation>
        DWORD retry_access(clock::time_point deadline, Operation operation)
        {
            for (;;)
            {
                const auto error = operation();
                if (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION &&
                    error != ERROR_ACCESS_DENIED) return error;
                const auto now = clock::now();
                if (now >= deadline) return error;
                std::this_thread::sleep_until((std::min)(deadline, now + 25ms));
            }
        }

        DWORD read_bytes(const fs::path& path, std::string& bytes, bool& missing)
        {
            missing = false;
            const auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
            {
                const auto error = GetLastError();
                missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
                return error;
            }
            const auto close = finally([file] { CloseHandle(file); });

            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file, &size)) return GetLastError();
            if (size.QuadPart < 0 || size.QuadPart > MAXDWORD) return ERROR_FILE_TOO_LARGE;
            bytes.resize(static_cast<std::size_t>(size.QuadPart));
            DWORD got{};
            if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr)) return GetLastError();
            return got == bytes.size() ? ERROR_SUCCESS : ERROR_READ_FAULT;
        }

        enum class read_state { missing, unreadable, damaged, valid };

        // Keep the last valid object even when we cannot acquire the settings mutex.
        std::atomic<std::shared_ptr<const std::string>> last_good;

        read_state read_settings(clock::time_point deadline, std::string& bytes, rapidjson::Document& doc)
        {
            bool missing{};
            const auto error = retry_access(deadline, [&] { return read_bytes(get_properties_file(), bytes, missing); });
            if (missing) return read_state::missing;
            if (error != ERROR_SUCCESS) return read_state::unreadable;
            if (bytes.find('\0') != bytes.npos) return read_state::damaged;
            doc.Parse<rapidjson::kParseValidateEncodingFlag>(bytes.data(), bytes.size());
            if (doc.HasParseError() || !doc.IsObject()) return read_state::damaged;
            last_good.store(std::make_shared<const std::string>(bytes));
            return read_state::valid;
        }

        void read_last_good(rapidjson::Document& doc)
        {
            const auto snapshot = last_good.load();
            if (snapshot) doc.Parse(snapshot->data(), snapshot->size());
            else doc.SetObject();
        }

        // As with version records, stage beside the destination and publish with a same-volume rename.
        DWORD publish(const fs::path& path, std::string_view text, bool replace, clock::time_point deadline)
        {
            if (text.size() > MAXDWORD) return ERROR_FILE_TOO_LARGE;
            static std::atomic_uint serial{};
            const auto temp = path.parent_path() / std::format(L".properties-{}-{}-{}.tmp",
                GetCurrentProcessId(), GetTickCount64(), ++serial);
            const auto file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return GetLastError();

            DWORD error{};
            const auto length = static_cast<DWORD>(text.size());
            DWORD written{};
            if (!WriteFile(file, text.data(), length, &written, nullptr)) error = GetLastError();
            else if (written != length) error = ERROR_WRITE_FAULT;
            else if (!FlushFileBuffers(file)) error = GetLastError();
            if (!CloseHandle(file) && !error) error = GetLastError();
            if (!error)
            {
                const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
                error = retry_access(deadline, [&]() -> DWORD
                {
                    return MoveFileExW(temp.c_str(), path.c_str(), flags) ? ERROR_SUCCESS : GetLastError();
                });
                if (!error) return ERROR_SUCCESS;
            }
            const auto cleanup = retry_access(deadline, [&]() -> DWORD
            {
                return DeleteFileW(temp.c_str()) ? ERROR_SUCCESS : GetLastError();
            });
            if (cleanup && cleanup != ERROR_FILE_NOT_FOUND)
                logger::write("Could not remove staged launcher settings.");
            return error;
        }

        bool keep_damaged(const fs::path& folder, std::string_view bytes, clock::time_point deadline)
        {
            std::vector<fs::path> earlier;
            std::error_code error;
            for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
            {
                const auto name = it->path().filename().native();
                if (!name.starts_with(damaged_prefix) || !name.ends_with(L"Z.json")) continue;
                const auto timestamp = std::wstring_view(name).substr(damaged_prefix.size());
                if (timestamp.size() == std::wstring_view(L"20000101T000000-0000000Z.json").size() &&
                    timestamp[8] == L'T' && timestamp[15] == L'-' &&
                    timestamp.substr(0, 8).find_first_not_of(L"0123456789") == timestamp.npos &&
                    timestamp.substr(9, 6).find_first_not_of(L"0123456789") == timestamp.npos &&
                    timestamp.substr(16, 7).find_first_not_of(L"0123456789") == timestamp.npos)
                {
                    if (fs::is_regular_file(it->symlink_status(error))) earlier.push_back(it->path());
                    if (error) return false;
                }
            }
            if (error) return false;
            std::ranges::sort(earlier);

            FILETIME time{};
            GetSystemTimePreciseAsFileTime(&time);
            auto ticks = (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            fs::path backup;
            DWORD result{};
            do
            {
                time = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
                SYSTEMTIME utc{};
                if (!FileTimeToSystemTime(&time, &utc)) return false;
                backup = folder / std::format(L"{}{:04}{:02}{:02}T{:02}{:02}{:02}-{:07}Z.json",
                    damaged_prefix, utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                    ticks % 10000000);
                result = publish(backup, bytes, false, deadline);
                ++ticks;
            }
            while ((result == ERROR_ALREADY_EXISTS || result == ERROR_FILE_EXISTS) && clock::now() < deadline);
            if (result) return false;

            // An old copy that can't be removed now is no reason to refuse every save.
            for (std::size_t i = 0; i + 2 < earlier.size(); ++i) DeleteFileW(earlier[i].c_str());
            return true;
        }
    }

    namespace
    {
        std::filesystem::path& portable_root()
        {
            static auto portable = nt::library{}.get_folder() / brand::portable_root;
            return portable;
        }
    }

    std::filesystem::path get_portable_root() { return portable_root(); }

    void set_portable_root(std::filesystem::path path) { portable_root() = std::move(path); }

    std::filesystem::path get_portable_marker()
    {
        return get_portable_root() / brand::portable_marker;
    }

    std::filesystem::path get_move_marker(const std::filesystem::path& root)
    {
        return root / "user" / "data-moved.marker";
    }

    std::filesystem::path get_local_root()
    {
        PWSTR path;
        if (!SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path)))
        {
            throw std::runtime_error("Failed to read APPDATA path!");
        }

        auto _ = finally([&path]
        {
            CoTaskMemFree(path);
        });

#ifdef DEBUG
        static auto appdata = std::filesystem::path(path) / brand::appdata_folder;
#else
        static auto appdata = std::filesystem::path(path) / brand::appdata_folder;
#endif
        return appdata;
    }

    bool is_portable()
    {
        // Decided once: the data root must not move mid-process.
        static const bool portable = []
        {
            if (flags::has_flag("portable")) return true;
            std::error_code ec;
            return std::filesystem::exists(get_portable_marker(), ec);
        }();
        return portable;
    }

    std::filesystem::path get_appdata_path()
    {
        // Portable writes launcher data next to the exe instead of %LOCALAPPDATA%
        return is_portable() ? get_portable_root() : get_local_root();
    }

    std::unique_lock<named_mutex> lock()
    {
        return lock_until(clock::now() + lock_wait);
    }

    namespace
    {
        rapidjson::Document load_snapshot()
        {
            const auto guard = lock_until(clock::now() + lock_wait);
            const auto deadline = clock::now() + access_wait;
            std::string bytes;
            rapidjson::Document doc;
            const auto state = guard ? read_settings(deadline, bytes, doc) : read_state::unreadable;
            if (state == read_state::missing) doc.SetObject();
            else if (state != read_state::valid)
            {
                // Once: a locked or damaged file is read again and again.
                static std::atomic_flag reported;
                if (!reported.test_and_set())
                    logger::write("Could not read launcher settings ({}).",
                        state == read_state::damaged ? "damaged" : "in use or not accessible");
                read_last_good(doc);
            }
            return doc;
        }

        std::optional<std::string> string_setting(const rapidjson::Document& doc, std::string_view name)
        {
            const rapidjson::Value key(rapidjson::StringRef(name.data(), static_cast<rapidjson::SizeType>(name.size())));
            const auto member = doc.FindMember(key);
            if (member == doc.MemberEnd() || !member->value.IsString()) return {};
            return std::string(member->value.GetString(), member->value.GetStringLength());
        }
    }

    std::optional<std::string> load(const std::string& name)
    {
        return string_setting(load_snapshot(), name);
    }

    bool readable()
    {
        const auto guard = lock_until(clock::now() + lock_wait);
        std::string bytes;
        rapidjson::Document doc;
        const auto state = guard ? read_settings(clock::now() + access_wait, bytes, doc) : read_state::unreadable;
        return state == read_state::missing || state == read_state::valid;
    }

    std::vector<std::optional<std::string>> load_many(std::initializer_list<std::string_view> names)
    {
        const auto doc = load_snapshot();
        std::vector<std::optional<std::string>> values;
        values.reserve(names.size());
        for (const auto name : names) values.push_back(string_setting(doc, name));
        return values;
    }

    std::vector<std::optional<std::string>> load_list(const std::vector<std::string>& names)
    {
        const auto doc = load_snapshot();
        std::vector<std::optional<std::string>> values;
        values.reserve(names.size());
        for (const auto& name : names) values.push_back(string_setting(doc, name));
        return values;
    }

    bool store(const std::string& name, const std::string& value)
    {
        return store_many({{name, value}});
    }

    // `wanted` sees the current settings inside the lock and can leave them as they are.
    static bool store_entries(std::initializer_list<std::pair<std::string_view, std::string_view>> entries,
                              const std::function<bool(const rapidjson::Document&)>& wanted)
    {
        const auto guard = lock_until(clock::now() + lock_wait);
        const auto deadline = clock::now() + access_wait;
        std::string bytes;
        rapidjson::Document doc;
        const auto state = guard ? read_settings(deadline, bytes, doc) : read_state::unreadable;
        if (state == read_state::unreadable)
        {
            logger::write("Could not read launcher settings. Save skipped.");
            return false;
        }

        const auto& path = get_properties_file();
        if (state == read_state::damaged)
        {
            if (!keep_damaged(path.parent_path(), bytes, deadline))
            {
                logger::write("Could not preserve damaged launcher settings. Save skipped.");
                return false;
            }
            logger::write("Preserved damaged launcher settings.");
            read_last_good(doc);
        }
        else if (state == read_state::missing)
        {
            doc.SetObject();
            std::error_code error;
            fs::create_directories(path.parent_path(), error);
            if (error) return false;
        }
        if (wanted && !wanted(doc)) return true;

        auto& allocator = doc.GetAllocator();
        for (const auto& [name, value] : entries)
        {
            rapidjson::Value key(name.data(), static_cast<rapidjson::SizeType>(name.size()), allocator);
            while (doc.RemoveMember(key)) {}
            rapidjson::Value member(value.data(), static_cast<rapidjson::SizeType>(value.size()), allocator);
            doc.AddMember(key, member, allocator);
        }

        rapidjson::StringBuffer buffer;
        rapidjson::PrettyWriter<rapidjson::StringBuffer, rapidjson::Document::EncodingType, rapidjson::ASCII<>>
            writer(buffer);
        if (!doc.Accept(writer)) return false;
        auto saved = std::make_shared<const std::string>(buffer.GetString(), buffer.GetLength());
        if (const auto error = publish(path, *saved, state != read_state::missing, deadline))
        {
            logger::write("Could not save launcher settings (Windows error {}).", error);
            return false;
        }

        last_good.store(std::move(saved));
        return true;
    }

    bool store_many(std::initializer_list<std::pair<std::string_view, std::string_view>> entries)
    {
        return store_entries(entries, {});
    }

    bool store_if_higher(const std::string& name, const std::uint64_t value, const std::uint64_t limit)
    {
        if (value > limit) return false;
        const auto text = std::to_string(value);
        return store_entries({{name, text}}, [&](const rapidjson::Document& doc)
        {
            const auto current = string_setting(doc, name);
            std::uint64_t number{};
            if (!current || current->empty()) return true;
            const auto [end, error] = std::from_chars(current->data(), current->data() + current->size(), number);
            // Anything that isn't a whole number up to the limit is replaced.
            return error != std::errc{} || end != current->data() + current->size() || number > limit || value > number;
        });
    }
}
