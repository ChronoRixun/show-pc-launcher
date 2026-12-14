#pragma once

// Discord's local RPC pipe (\\.\pipe\discord-ipc-0..9), as its SDKs make one but without them: frames
// of [opcode][length][JSON], little-endian, and a HANDSHAKE (0) that Discord answers with a READY
// dispatch, then FRAME (1) commands such as SET_ACTIVITY. Every read and write has a timeout, so a
// Discord that stops answering never holds its caller: the presence worker (presence.hpp) is the only
// caller, on its own thread. Ported from the same owner's XML2 Fix (mua-controller-fix,
// src/discord_ipc.cpp), with the pipe names passed in by the caller so a test instance can never
// reach the player's Discord.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace discord_ipc
{
    enum opcode : std::uint32_t
    {
        op_handshake = 0,
        op_frame = 1,
        op_close = 2,
        op_ping = 3,
        op_pong = 4,
    };

    // Discord's frames are tiny; anything near this is not Discord.
    inline constexpr std::uint32_t max_frame = 64 * 1024;
    // Bytes waiting in the inbox for the rest of a frame: a peer more than this behind is not Discord.
    inline constexpr std::size_t max_inbox = 4 * max_frame;

    inline std::string encode(const std::uint32_t op, const std::string_view json)
    {
        std::string out(8, '\0');
        const auto length = static_cast<std::uint32_t>(json.size());
        for (int i = 0; i < 4; ++i)
        {
            out[static_cast<std::size_t>(i)] = static_cast<char>((op >> (8 * i)) & 0xff);
            out[static_cast<std::size_t>(4 + i)] = static_cast<char>((length >> (8 * i)) & 0xff);
        }
        out.append(json);
        return out;
    }

    struct message
    {
        std::uint32_t op{};
        std::string json;
    };

    // The first complete frame in `bytes`; `used` gets its size (0 while a frame is incomplete). For a
    // frame longer than max_frame, nullopt and `used` is the whole input: nothing can be trusted.
    inline std::optional<message> decode(const std::string_view bytes, std::size_t& used)
    {
        used = 0;
        if (bytes.size() < 8)
        {
            return std::nullopt;
        }
        const auto u32 = [&](const std::size_t at)
        {
            std::uint32_t value = 0;
            for (int i = 3; i >= 0; --i)
            {
                value = (value << 8) | static_cast<unsigned char>(bytes[at + static_cast<std::size_t>(i)]);
            }
            return value;
        };
        const auto length = u32(4);
        if (length > max_frame)
        {
            used = bytes.size();
            return std::nullopt;
        }
        if (bytes.size() < 8 + static_cast<std::size_t>(length))
        {
            return std::nullopt;
        }
        message m{u32(0), std::string(bytes.substr(8, length))};
        used = 8 + static_cast<std::size_t>(length);
        return m;
    }

    // The first value of `key` in Discord's JSON: a string unescaped, anything else as written (null,
    // numbers). Enough for evt, cmd, code and message; not a JSON parser.
    inline std::optional<std::string> json_value(const std::string_view json, const std::string_view key)
    {
        const std::string quoted = "\"" + std::string(key) + "\"";
        std::size_t at = 0;
        while ((at = json.find(quoted, at)) != std::string_view::npos)
        {
            auto i = at + quoted.size();
            while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
            if (i >= json.size() || json[i] != ':')
            {
                at = i; // "key" was a value, not a key
                continue;
            }
            ++i;
            while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
            if (i >= json.size())
            {
                return std::nullopt;
            }
            if (json[i] != '"')
            {
                const auto end = json.find_first_of(",}] \t\r\n", i);
                return std::string(json.substr(i, end == std::string_view::npos ? json.size() - i : end - i));
            }
            std::string out;
            for (++i; i < json.size(); ++i)
            {
                const char c = json[i];
                if (c == '"')
                {
                    return out;
                }
                if (c != '\\' || i + 1 >= json.size())
                {
                    out += c;
                    continue;
                }
                const char escape = json[++i];
                switch (escape)
                {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u':
                    if (i + 4 < json.size())
                    {
                        // Nothing Discord sends us needs more than its low byte (all our keys are ASCII).
                        std::uint32_t code = 0;
                        bool ok = true;
                        for (int d = 1; d <= 4; ++d)
                        {
                            const char h = json[i + static_cast<std::size_t>(d)];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<std::uint32_t>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<std::uint32_t>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= static_cast<std::uint32_t>(h - 'A' + 10);
                            else ok = false;
                        }
                        if (ok)
                        {
                            out += static_cast<char>(code & 0xff);
                            i += 4;
                        }
                    }
                    break;
                default: out += escape; break; // \" \\ \/
                }
            }
            return std::nullopt; // unterminated
        }
        return std::nullopt;
    }

    // A connection to the running Discord client's pipe. open() tries 0..9 under `base` in order and
    // uses the first that takes the handshake; every wait is bounded.
    class connection
    {
    public:
        connection() = default;
        ~connection();
        connection(const connection&) = delete;
        connection& operator=(const connection&) = delete;

        // Opens the first pipe that exists and takes `handshake` (op 0), waiting up to `timeout_ms` in all
        // for Discord's READY. On success `pipe` names the pipe; otherwise `error` says why.
        bool open(std::wstring_view base, const std::string_view handshake, const DWORD timeout_ms,
                  std::string& pipe, std::string& error);

        bool is_open() const;
        // One frame, waiting at most `timeout_ms` for the pipe to take it.
        bool send(std::uint32_t op, std::string_view json, DWORD timeout_ms = 1000);
        // The next frame that is already there (waiting up to `timeout_ms` for bytes). Nullopt on a
        // timeout, or once the pipe is gone (problem() may say why).
        std::optional<message> wait(DWORD timeout_ms);
        // Why this side dropped the pipe - a read error, a frame longer than max_frame, more than
        // max_inbox waiting - or "".
        const std::string& problem() const;
        void close();

    private:
        HANDLE pipe_ = INVALID_HANDLE_VALUE;
        HANDLE event_ = nullptr;
        std::string inbox_;
        std::string problem_;

        bool read_available(DWORD timeout_ms);
        std::optional<message> next_message();
        bool finish(OVERLAPPED& overlapped, BOOL started, DWORD& transferred, DWORD timeout_ms);
    };

    inline connection::~connection()
    {
        close();
        if (event_)
        {
            CloseHandle(event_);
        }
    }

    inline bool connection::is_open() const
    {
        return pipe_ != INVALID_HANDLE_VALUE;
    }

    inline const std::string& connection::problem() const
    {
        return problem_;
    }

    inline void connection::close()
    {
        if (pipe_ != INVALID_HANDLE_VALUE)
        {
            CancelIoEx(pipe_, nullptr);
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
    }

    inline bool connection::finish(OVERLAPPED& overlapped, const BOOL started, DWORD& transferred, const DWORD timeout_ms)
    {
        if (started)
        {
            return GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE) != FALSE;
        }
        if (GetLastError() != ERROR_IO_PENDING)
        {
            return false;
        }
        if (WaitForSingleObject(overlapped.hEvent, timeout_ms) != WAIT_OBJECT_0)
        {
            CancelIoEx(pipe_, &overlapped);
            GetOverlappedResult(pipe_, &overlapped, &transferred, TRUE); // the cancel's completion
            return false;
        }
        return GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE) != FALSE;
    }

    inline bool connection::open(const std::wstring_view base, const std::string_view handshake,
                                 const DWORD timeout_ms, std::string& pipe, std::string& error)
    {
        close();
        inbox_.clear();
        problem_.clear();
        if (base.empty())
        {
            error = "Presence is off for this instance";
            return false;
        }
        if (!event_)
        {
            event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!event_)
            {
                error = "Can't create an event (error " + std::to_string(GetLastError()) + ")";
                return false;
            }
        }
        DWORD last_error = ERROR_FILE_NOT_FOUND;
        for (int i = 0; i < 10 && pipe_ == INVALID_HANDLE_VALUE; ++i)
        {
            const std::wstring name = std::wstring(base) + std::to_wstring(i);
            pipe_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED, nullptr);
            if (pipe_ != INVALID_HANDLE_VALUE)
            {
                const auto slash = name.find_last_of(L'\\');
                for (const wchar_t c : name.substr(slash == std::wstring::npos ? 0 : slash + 1))
                {
                    pipe += c < 128 ? static_cast<char>(c) : '?';
                }
            }
            else if (GetLastError() != ERROR_FILE_NOT_FOUND)
            {
                last_error = GetLastError(); // busy, or not ours to open: try the next
            }
        }
        if (pipe_ == INVALID_HANDLE_VALUE)
        {
            error = last_error == ERROR_FILE_NOT_FOUND
                ? "Discord isn't running"
                : "Discord's pipe can't be opened (error " + std::to_string(last_error) + ")";
            return false;
        }
        if (!send(op_handshake, handshake, timeout_ms))
        {
            error = "Discord didn't take the handshake";
            close();
            return false;
        }
        const DWORD start = GetTickCount();
        for (;;)
        {
            const DWORD elapsed = GetTickCount() - start;
            if (elapsed >= timeout_ms)
            {
                error = "Discord didn't answer the handshake";
                close();
                return false;
            }
            const auto reply = wait(timeout_ms - elapsed);
            if (!reply)
            {
                error = !problem_.empty() ? problem_ : is_open() ? "Discord didn't answer the handshake"
                                                                 : "Discord closed the pipe during the handshake";
                close();
                return false;
            }
            if (reply->op == op_close)
            {
                const auto code = json_value(reply->json, "code").value_or("?");
                const auto text = json_value(reply->json, "message").value_or("no reason given");
                error = "Discord refused the connection (" + code + ": " + text + ")";
                close();
                return false;
            }
            if (reply->op == op_ping)
            {
                send(op_pong, reply->json, timeout_ms);
                continue;
            }
            if (reply->op == op_frame && json_value(reply->json, "evt") == "READY")
            {
                return true;
            }
            if (reply->op == op_frame && json_value(reply->json, "evt") == "ERROR")
            {
                error = "Discord answered the handshake with an error ("
                    + json_value(reply->json, "message").value_or("no message") + ")";
                close();
                return false;
            }
        }
    }

    inline bool connection::send(const std::uint32_t op, const std::string_view json, const DWORD timeout_ms)
    {
        if (!is_open())
        {
            return false;
        }
        const auto bytes = encode(op, json);
        std::size_t written = 0;
        while (written < bytes.size())
        {
            OVERLAPPED overlapped{};
            overlapped.hEvent = event_;
            ResetEvent(event_);
            DWORD done = 0;
            const BOOL started = WriteFile(pipe_, bytes.data() + written,
                static_cast<DWORD>(bytes.size() - written), &done, &overlapped);
            if (!finish(overlapped, started, done, timeout_ms) || done == 0)
            {
                close();
                return false;
            }
            written += done;
        }
        return true;
    }

    inline std::optional<message> connection::next_message()
    {
        std::size_t used = 0;
        if (auto m = decode(inbox_, used))
        {
            inbox_.erase(0, used);
            return m;
        }
        if (used != 0)
        {
            problem_ = "a frame longer than 64 KiB";
            close();
        }
        return std::nullopt;
    }

    inline bool connection::read_available(const DWORD timeout_ms)
    {
        std::size_t taken = 0;
        while (is_open() && taken < 16 * 1024)
        {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr))
            {
                problem_ = "the pipe broke (error " + std::to_string(GetLastError()) + ")";
                return false;
            }
            if (available == 0)
            {
                return true;
            }
            char chunk[16 * 1024]{};
            const auto size = static_cast<DWORD>(std::min<std::size_t>({available, sizeof(chunk)}));
            OVERLAPPED overlapped{};
            overlapped.hEvent = event_;
            ResetEvent(event_);
            DWORD done = 0;
            const BOOL started = ReadFile(pipe_, chunk, size, &done, &overlapped);
            if (!finish(overlapped, started, done, timeout_ms))
            {
                problem_ = "the pipe broke while reading";
                return false;
            }
            if (done == 0)
            {
                return true;
            }
            taken += done;
            inbox_.append(chunk, done);
            if (inbox_.size() > max_inbox)
            {
                problem_ = "more than 256 KiB waiting in the pipe";
                return false;
            }
        }
        return true;
    }

    inline std::optional<message> connection::wait(const DWORD timeout_ms)
    {
        const DWORD start = GetTickCount();
        for (;;)
        {
            if (auto m = next_message())
            {
                return m;
            }
            if (!is_open())
            {
                return std::nullopt;
            }
            if (!read_available(1000))
            {
                close(); // what was already read stays in the inbox for the next message
                continue;
            }
            const DWORD elapsed = GetTickCount() - start;
            if (elapsed >= timeout_ms)
            {
                return std::nullopt;
            }
            Sleep(10);
        }
    }
}
