#include "std_include.hpp"
#include "checked_download.hpp"
#include "show23/input_paths.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>
#include <utils/http.hpp>
#include <versions/records.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdlib>
#include <future>
#include <limits>
#include <mutex>
#include <sstream>
#include <thread>

namespace checked_download
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace http = utils::http;
        using show23::input_paths::extended;
        using clock_type = std::chrono::steady_clock;
        using namespace std::chrono_literals;
        constexpr std::uint64_t parallel_threshold = 32ull * 1024 * 1024;
        constexpr unsigned max_connections = 8;
        constexpr unsigned default_connections = 4;

        struct lane
        {
            std::uint64_t first, end, next;
        };

        std::vector<lane> split(std::uint64_t size, unsigned count)
        {
            std::vector<lane> lanes;
            for (unsigned i = 0; i < count; ++i)
            {
                const auto edge = [&](unsigned index) { return size / count * index + size % count * index / count; };
                lanes.push_back({edge(i), edge(i + 1), edge(i)});
            }
            return lanes;
        }

        unsigned connection_count()
        {
            char setting[16]{};
            std::size_t length{};
            if (getenv_s(&length, setting, "SHOW_PC_DOWNLOAD_CONNECTIONS") || length < 2) return default_connections;
            unsigned count{};
            const auto last = setting + length - 1;
            const auto [end, error] = std::from_chars(setting, last, count);
            return end == last && error == std::errc{} ? std::clamp(count, 1u, max_connections) : default_connections;
        }

        fs::path sidecar(fs::path path)
        {
            path += L".resume";
            return path;
        }

        void remove_record(const fs::path& path)
        {
            if (versions::plain_path(path)) DeleteFileW(extended(path).c_str());
        }

        bool regular_single_link(HANDLE file)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            return GetFileInformationByHandle(file, &info) && info.nNumberOfLinks == 1 &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
        }

        bool seek(HANDLE file, std::uint64_t offset)
        {
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>(offset);
            return SetFilePointerEx(file, position, nullptr, FILE_BEGIN);
        }

        bool strong_etag(std::string_view etag)
        {
            if (etag.size() < 2 || etag.size() > 512 || etag.front() != '"' || etag.back() != '"') return false;
            etag.remove_prefix(1);
            etag.remove_suffix(1);
            return std::ranges::all_of(etag, [](unsigned char c) { return c == 0x21 || (c >= 0x23 && c != 0x7f); });
        }

        bool content_range(const http::asset_response& response, std::uint64_t first, std::uint64_t end, std::uint64_t size)
        {
            return response.status == 206 && response.content_range == std::format("bytes {}-{}/{}", first, end - 1, size);
        }

        http::headers range_headers(std::uint64_t first, std::uint64_t end, const std::string& etag)
        {
            http::headers headers{{"Range", std::format("bytes={}-{}", first, end - 1)}};
            if (!etag.empty()) headers.emplace("If-Range", etag);
            return headers;
        }

        struct negotiation
        {
            bool answered{};
            std::optional<std::string> range_validator;
        };

        // A 200 answers the question as soon as its first buffer arrives. Drop the body and
        // request a normal stream; a probe never writes to disk.
        negotiation probe(const std::string& url, std::uint64_t size, const cancel_check& cancelled)
        {
            std::optional<std::string> etag;
            const auto result = http::get_release_asset(url, range_headers(0, 1, {}), [&](const auto& reply, const char*, std::size_t length)
            {
                if (length != 1 || etag || !content_range(reply, 0, 1, size)) return false;
                etag = strong_etag(reply.etag) ? reply.etag : std::string{};
                return true;
            }, cancelled);
            if (result && result->code == CURLE_OK && etag) return {true, std::move(etag)};
            if (result && (result->response_code == 200 || result->response_code == 416 ||
                (result->response_code == 206 && result->code == CURLE_WRITE_ERROR))) return {true, std::nullopt};
            return {};
        }

        struct checkpoint
        {
            std::string etag;
            std::vector<lane> lanes;
        };

        checkpoint load_checkpoint(const fs::path& file, std::uint64_t size, std::string_view digest, HANDLE handle)
        {
            std::istringstream input(versions::read_record(sidecar(file), 1024));
            std::string schema, saved_digest, etag, extra;
            std::uint64_t saved_size{};
            unsigned count{};
            LARGE_INTEGER length{};
            if (!(input >> schema >> saved_size >> saved_digest >> etag >> count) ||
                schema != "release-asset-1" || saved_size != size || saved_digest != digest || !strong_etag(etag) ||
                !count || count > max_connections || count > size || !GetFileSizeEx(handle, &length) ||
                length.QuadPart < 0 || static_cast<std::uint64_t>(length.QuadPart) > size) return {};

            auto lanes = split(size, count);
            for (auto& [first, end, next] : lanes)
                if (!(input >> next) || next < first || next > end ||
                    (next != first && next > static_cast<std::uint64_t>(length.QuadPart))) return {};
            if (input >> extra) return {};
            return {std::move(etag), std::move(lanes)};
        }

        enum class outcome { complete, retry, rejected, failed };

        class transfer
        {
        public:
            transfer(const std::string& url, const fs::path& file, std::uint64_t size, std::string_view digest,
                     const progress_callback& report, const cancel_check& cancel, HANDLE handle)
                : url_(url), file_(file), size_(size), digest_(digest), report_(report), cancel_(cancel), handle_(handle) {}

            bool cancelled() const { return cancel_ && cancel_(); }

            bool reset()
            {
                forget_resume(file_);
                state_ = {};
                rejected_ = io_failed_ = false;
                transferred_ = sampled_ = reported_ = checkpointed_ = 0;
                speed_ = 0;
                sample_time_ = checkpoint_time_ = clock_type::now();
                return seek(handle_, 0) && SetEndOfFile(handle_);
            }

            void discard()
            {
                forget_resume(file_);
                FILE_DISPOSITION_INFO remove{TRUE};
                SetFileInformationByHandle(handle_, FileDispositionInfo, &remove, sizeof(remove));
            }

            std::string fetch()
            {
                auto saved = load_checkpoint(file_, size_, digest_, handle_);
                const bool large = size_ >= parallel_threshold;
                const bool negotiate = large || !saved.etag.empty();
                const auto answer = negotiate ? probe(url_, size_, cancel_) : negotiation{};
                if (cancelled()) return "cancelled";
                if (negotiate && !answer.answered)
                    return "Could not check the release asset for resume. Try the download again.";
                const auto& validator = answer.range_validator;
                if (validator && !validator->empty() && saved.etag == *validator)
                    state_ = std::move(saved);
                else
                {
                    if (!reset()) return "Could not reset the staged download.";
                    state_.etag = validator.value_or("");
                    state_.lanes = split(size_, large && validator ? connection_count() : 1);
                }
                // A small new asset can accept a whole-file 206 or 200 in the same request.
                // For a resumed asset the probe above also checks complete checkpoints.
                const bool ranged = !negotiate || validator.has_value();
                if (report_) publish_progress(true);
                auto result = fetch_lanes(ranged, !negotiate);
                if (result == outcome::rejected && !cancelled())
                {
                    if (!reset()) return "Could not reset the staged download.";
                    state_.lanes = split(size_, 1);
                    if (report_) publish_progress(true);
                    result = fetch_lanes(false, false);
                }

                if (result == outcome::complete && !cancelled())
                {
                    if (report_) report_(size_, size_, 0);
                    return {};
                }
                if (state_.etag.empty() || rejected_) discard();
                if (cancelled()) return "cancelled";
                if (io_failed_) return "Could not write the staged download or save its progress.";
                return "The release asset download failed or ended early. Try the download again.";
            }

            std::string hash()
            {
                if (!seek(handle_, 0)) return {};
                LARGE_INTEGER length{};
                if (!GetFileSizeEx(handle_, &length) || length.QuadPart != static_cast<LONGLONG>(size_)) return {};
                utils::cryptography::sha256::stream hasher;
                std::vector<char> buffer(1024 * 1024);
                std::uint64_t left = size_;
                while (left && !cancelled())
                {
                    DWORD bytes{};
                    const auto take = static_cast<DWORD>(std::min<std::uint64_t>(left, buffer.size()));
                    if (!ReadFile(handle_, buffer.data(), take, &bytes, nullptr) || bytes != take) return {};
                    hasher.update(buffer.data(), bytes);
                    left -= bytes;
                }
                return left ? std::string{} : hasher.finish_hex();
            }

        private:
            const std::string& url_;
            const fs::path& file_;
            const std::uint64_t size_;
            const std::string_view digest_;
            const progress_callback& report_;
            const cancel_check& cancel_;
            const HANDLE handle_;
            checkpoint state_;
            std::mutex mutex_; // serializes offset writes, progress and checkpoint publication
            std::atomic_bool rejected_{}, io_failed_{};
            std::uint64_t transferred_{}, sampled_{}, reported_{}, checkpointed_{};
            double speed_{};
            clock_type::time_point sample_time_ = clock_type::now(), checkpoint_time_ = sample_time_;

            bool stopped() const { return rejected_ || io_failed_ || cancelled(); }

            void publish_progress(bool force = false)
            {
                if (!report_) return;
                const auto now = clock_type::now();
                const auto elapsed = std::chrono::duration<double>(now - sample_time_).count();
                if (!force && reported_ != 0 && elapsed < 0.25) return;
                if (elapsed >= 0.25)
                {
                    const auto sample = static_cast<double>(transferred_ - sampled_) / elapsed;
                    speed_ = speed_ > 0 ? speed_ * 0.7 + sample * 0.3 : sample;
                    sampled_ = transferred_;
                    sample_time_ = now;
                }
                std::uint64_t done{};
                for (const auto& part : state_.lanes) done += part.next - part.first;
                reported_ = done;
                report_(done, size_, speed_);
            }

            void save_checkpoint()
            {
                if (state_.etag.empty() || checkpointed_ == transferred_) return;
                // Publish only after the covered writes are durable. An interrupted sidecar write
                // leaves the older record valid, and the final SHA-256 still covers every byte.
                auto record = std::format("release-asset-1\n{}\n{}\n{}\n{}\n", size_, digest_, state_.etag, state_.lanes.size());
                for (const auto& part : state_.lanes) record += std::format("{}\n", part.next);
                if (!FlushFileBuffers(handle_) || !versions::write_record(sidecar(file_), record)) io_failed_ = true;
                checkpointed_ = transferred_;
                checkpoint_time_ = clock_type::now();
            }

            outcome fetch_attempt(lane& part, bool ranged, bool accept_whole)
            {
                const auto first = part.next;
                const auto headers = ranged ? range_headers(first, part.end, state_.etag) : http::headers{};
                bool checked{}, whole{};
                const auto result = http::get_release_asset(url_, headers, [&](const auto& response, const char* bytes, std::size_t length)
                {
                    if (stopped()) return false;
                    std::lock_guard lock(mutex_);
                    if (!checked)
                    {
                        checked = true;
                        whole = response.status == 200 && (!ranged || (accept_whole && first == 0));
                        if (!whole && (!ranged || !content_range(response, first, part.end, size_) ||
                            (!state_.etag.empty() && state_.etag != response.etag)))
                        {
                            rejected_ = ranged;
                            return false;
                        }
                        if (!whole && accept_whole && strong_etag(response.etag)) state_.etag = response.etag;
                    }
                    if (length > part.end - part.next)
                    {
                        rejected_ = ranged && !whole;
                        return false;
                    }
                    DWORD written{};
                    if (!seek(handle_, part.next) || !WriteFile(handle_, bytes, static_cast<DWORD>(length), &written, nullptr) ||
                        written != length)
                    {
                        io_failed_ = true;
                        return false;
                    }
                    part.next += length;
                    transferred_ += length;
                    if (!checkpointed_ || part.next == part.end || clock_type::now() - checkpoint_time_ >= 2s) save_checkpoint();
                    publish_progress();
                    return !io_failed_;
                }, [&] { return stopped(); });

                if (stopped()) return rejected_ ? outcome::rejected : outcome::failed;
                if (result && ranged && (result->response_code == 416 || (result->response_code == 200 && !whole)))
                {
                    rejected_ = true;
                    return outcome::rejected;
                }
                if (result && result->code == CURLE_OK && checked && part.next == part.end) return outcome::complete;
                if (!ranged || whole || !result || (result->response_code >= 400 && result->response_code < 500 &&
                    result->response_code != 408 && result->response_code != 429)) return outcome::failed;
                return outcome::retry;
            }

            outcome fetch_lane(lane& part, bool ranged, bool accept_whole)
            {
                constexpr auto retries = 3u;
                for (unsigned attempt = 0; part.next < part.end && !stopped(); ++attempt)
                {
                    const auto result = fetch_attempt(part, ranged, accept_whole);
                    if (result != outcome::retry) return result;
                    if (part.next == part.end || attempt == retries) return outcome::failed;
                    const auto until = clock_type::now() + (250ms * (1u << attempt));
                    while (clock_type::now() < until && !stopped()) std::this_thread::sleep_for(25ms);
                }
                return stopped() ? outcome::failed : outcome::complete;
            }

            outcome fetch_lanes(bool ranged, bool accept_whole)
            {
                auto result = outcome::complete;
                if (state_.lanes.size() == 1)
                    result = fetch_lane(state_.lanes.front(), ranged, accept_whole);
                else
                {
                    std::vector<std::future<outcome>> workers;
                    for (auto& part : state_.lanes)
                        if (part.next != part.end)
                            workers.push_back(std::async(std::launch::async, [&, lane = &part]
                            {
                                return fetch_lane(*lane, ranged, false);
                            }));
                    for (auto& worker : workers)
                        if (worker.get() != outcome::complete) result = outcome::failed;
                }
                if (!io_failed_ && !rejected_) save_checkpoint();
                if (rejected_) return outcome::rejected;
                return io_failed_ ? outcome::failed : result;
            }
        };
    }

    std::filesystem::path staging_file(const std::filesystem::path& directory, std::string_view sha256)
    {
        return directory / std::format(".asset-{}.part", sha256);
    }

    std::uint64_t additional_disk_bytes(const std::filesystem::path& file, std::uint64_t expected_size)
    {
        if (!versions::plain_path(file)) return expected_size;
        const auto handle = CreateFileW(extended(file).c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return expected_size;
        const auto close = utils::finally([&] { CloseHandle(handle); });
        FILE_STANDARD_INFO info{};
        if (!regular_single_link(handle) || !GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info)) ||
            info.AllocationSize.QuadPart < 0) return expected_size;
        return expected_size - std::min(expected_size, static_cast<std::uint64_t>(info.AllocationSize.QuadPart));
    }

    void forget_resume(const std::filesystem::path& file)
    {
        auto record = sidecar(file);
        remove_record(record);
        record += L".tmp";
        remove_record(record);
    }

    std::string download_file(const std::string& url, const std::filesystem::path& file, const std::uint64_t size,
                              const std::string_view expected, const progress_callback& progress, const cancel_check& cancelled,
                              const verification_callback& verifying)
    {
        if (!size || size > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max()) || expected.size() != 64 ||
            expected.find_first_not_of("0123456789abcdef") != expected.npos) return "Invalid release asset size or SHA-256.";
        if (!versions::plain_path(file, true) || !versions::plain_path(sidecar(file), true))
            return "The staged download location is unsafe.";
        const auto handle = CreateFileW(extended(file).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return "Could not open the staged download.";
        const auto close = utils::finally([&] { CloseHandle(handle); });
        if (!regular_single_link(handle)) return "The staged download location is unsafe.";
        auto temporary = sidecar(file);
        temporary += L".tmp";
        remove_record(temporary); // A crash before atomic checkpoint replacement can leave this behind.

        transfer download(url, file, size, expected, progress, cancelled, handle);
        for (unsigned attempt = 0; attempt < 2; ++attempt)
        {
            if (auto failure = download.fetch(); !failure.empty()) return failure;
            if (verifying) verifying();
            const auto actual = download.hash();
            if (download.cancelled()) return "cancelled";
            if (actual == expected) return {};
            if (attempt == 0 && download.reset()) continue;
            download.discard();
            return "The downloaded ZIP does not match the release's SHA-256.";
        }
        return "Could not verify the downloaded ZIP.";
    }
}
