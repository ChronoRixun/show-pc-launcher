#include "std_include.hpp"
#include <WinSock2.h>
#include "local_server.hpp"
#include "launch.hpp"

#include "show23/input_paths.hpp"

#include <WS2tcpip.h>
#include <iphlpapi.h>
#include <utils/finally.hpp>
#include <utils/string.hpp>

#include <array>
#include <atomic>
#include <map>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace outside
{
    namespace
    {
        namespace paths = show23::input_paths;
        using clock = std::chrono::steady_clock;

        struct winsock
        {
            WSADATA data{};
            bool ready = WSAStartup(MAKEWORD(2, 2), &data) == 0;
            ~winsock() { if (ready) WSACleanup(); }
        };

        struct tcp_socket
        {
            SOCKET value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            ~tcp_socket() { if (value != INVALID_SOCKET) closesocket(value); }
        };

        sockaddr_in this_pc(const std::uint16_t port)
        {
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = htons(port);
            return address;
        }

        // Two ports nobody uses, so that no other server on the PC is in the way.
        std::optional<std::array<std::uint16_t, 2>> free_ports()
        {
            const std::array<tcp_socket, 2> sockets;
            std::array<std::uint16_t, 2> ports{};
            for (std::size_t i = 0; i < sockets.size(); ++i)
            {
                auto address = this_pc(0);
                int size = sizeof(address);
                if (sockets[i].value == INVALID_SOCKET || bind(sockets[i].value, reinterpret_cast<const sockaddr*>(&address), size) != 0 ||
                    getsockname(sockets[i].value, reinterpret_cast<sockaddr*>(&address), &size) != 0) return std::nullopt;
                ports[i] = ntohs(address.sin_port);
            }
            return ports;
        }

        // Whether the port is open, on this PC only, and belongs to our own process.
        bool listens(const DWORD pid, const std::uint16_t port)
        {
            DWORD bytes = 64 * 1024;
            for (int attempt = 0; attempt < 3 && bytes <= 8 * 1024 * 1024; ++attempt)
            {
                std::vector<std::byte> buffer(bytes);
                const auto status = GetExtendedTcpTable(buffer.data(), &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
                if (status == ERROR_INSUFFICIENT_BUFFER) continue;
                if (status != NO_ERROR) return false;
                const auto& table = *reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.data());
                return std::ranges::any_of(std::span(table.table, table.dwNumEntries), [&](const auto& row)
                {
                    return row.dwOwningPid == pid && row.dwLocalAddr == htonl(INADDR_LOOPBACK) &&
                        ntohs(static_cast<u_short>(row.dwLocalPort)) == port;
                });
            }
            return false;
        }

        bool answers(const std::uint16_t port, const std::string& path)
        {
            const tcp_socket s;
            const DWORD limit = 1000;
            const auto address = this_pc(port);
            if (s.value == INVALID_SOCKET ||
                setsockopt(s.value, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&limit), sizeof(limit)) != 0 ||
                connect(s.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) return false;
            const auto request = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
            if (send(s.value, request.data(), static_cast<int>(request.size()), 0) != static_cast<int>(request.size())) return false;
            std::string start;
            char part[64];
            while (start.size() < 12)
            {
                const auto count = recv(s.value, part, sizeof(part), 0);
                if (count <= 0) return false;
                start.append(part, count);
            }
            return start.starts_with("HTTP/1.") && start.substr(8, 4) == " 200";
        }

        bool ready_folder(const fs::path& path)
        {
            const auto folder = paths::ensure_directory(path);
            return folder.directory && folder.error == paths::path_error::none;
        }

        bool has_content(const fs::path& path)
        {
            const auto file = paths::inspect(path, true, true);
            return file.error == paths::path_error::none && file.present && !file.directory && file.length;
        }

        void remove_folder(const fs::path& path)
        {
            std::error_code ignored;
            fs::remove_all(paths::extended(path), ignored);
        }

        // Every file below `folder` with its SHA-256; nullopt when one can't be read or is a link.
        std::optional<std::map<std::wstring, std::string>> look_at(const fs::path& folder)
        {
            std::map<std::wstring, std::string> result;
            std::error_code error;
            for (fs::recursive_directory_iterator entry(paths::extended(folder), error), end; !error && entry != end; entry.increment(error))
            {
                const auto relative = entry->path().lexically_relative(paths::extended(folder));
                const auto file = paths::inspect(folder / relative, false, true);
                if (file.error != paths::path_error::none) return std::nullopt;
                if (file.directory) continue;
                const auto digest = paths::sha256(file);
                if (!digest) return std::nullopt;
                result.emplace(relative.native(), *digest);
            }
            return error ? std::nullopt : std::optional(std::move(result));
        }

        std::vector<std::wstring> ignored()
        {
            auto result = ignored_prefixes();
            result.emplace_back(L"PYTHON");
            return result;
        }

        std::optional<std::vector<std::wstring>> fill_in(const std::vector<std::string>& texts, const std::vector<std::pair<std::string_view, std::wstring>>& values)
        {
            std::vector<std::wstring> result;
            for (const auto& text : texts)
            {
                auto filled = outside::fill_in(text, values);
                if (!filled) return std::nullopt;
                result.push_back(std::move(*filled));
            }
            return result;
        }
    }

    std::optional<std::wstring> fill_in(const std::string_view text, const std::vector<std::pair<std::string_view, std::wstring>>& values)
    {
        std::wstring result;
        for (std::size_t at = 0; at < text.size();)
        {
            if (text[at] != '{')
            {
                if (text[at] == '}') return std::nullopt;
                result += static_cast<wchar_t>(text[at++]);
                continue;
            }
            const auto end = text.find('}', at);
            if (end == text.npos) return std::nullopt;
            const auto known = std::ranges::find(values, text.substr(at + 1, end - at - 1), &std::pair<std::string_view, std::wstring>::first);
            if (known == values.end()) return std::nullopt;
            result += known->second;
            at = end + 1;
        }
        return result;
    }

    bool keep_progress(const fs::path& progress, const fs::path& copies, const std::size_t limit)
    {
        const auto now = look_at(progress);
        if (!now) return false;
        if (now->empty()) return true;
        if (!ready_folder(copies)) return false;
        const auto listed = [&]
        {
            std::vector<fs::path> result;
            std::error_code error;
            for (fs::directory_iterator entry(copies, error), end; !error && entry != end; entry.increment(error))
            {
                const auto name = entry->path().filename().native();
                if (name.size() >= 15 && name[8] == L'-' && name.find_first_not_of(L"0123456789-") == name.npos) result.push_back(copies / name);
            }
            std::ranges::sort(result);
            return result;
        };
        auto there = listed();
        if (!there.empty() && look_at(there.back()) == now) return true;

        static std::atomic_uint serial{};
        SYSTEMTIME time{};
        GetSystemTime(&time);
        // The last number keeps the order when two are made in one second.
        const auto name = std::format("{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
                                      time.wSecond, time.wMilliseconds);
        const auto unfinished = copies / std::format(".new-{}-{}", GetCurrentProcessId(), ++serial);
        auto clean = utils::finally([&] { remove_folder(unfinished); });
        if (!ready_folder(unfinished)) return false;
        for (const auto& [relative, digest] : *now)
        {
            const auto target = unfinished / relative;
            if (!ready_folder(target.parent_path()) ||
                !CopyFileW(paths::extended(progress / relative).c_str(), paths::extended(target).c_str(), TRUE)) return false;
        }
        if (look_at(unfinished) != now || !MoveFileExW(paths::extended(unfinished).c_str(), paths::extended(copies / name).c_str(), MOVEFILE_WRITE_THROUGH))
            return false;
        clean.cancel();
        there = listed();
        // An author's server may change a file at every login, so a few starts in one evening would push out
        // everything older. The newest copy of each of the last seven days stays, too, and always the new one:
        // with a clock that was once ahead, it isn't the last by name.
        std::vector<std::wstring> days;
        for (std::size_t i = there.size(), newest = 0; i-- > 0; ++newest)
        {
            const auto day = there[i].filename().native().substr(0, 8);
            const bool other_day = days.size() < 7 && std::ranges::find(days, day) == days.end();
            if (other_day) days.push_back(day);
            if (newest >= limit && !other_day && there[i] != copies / name) remove_folder(there[i]);
        }
        return true;
    }

    std::string running_server::start(const server_request& request, const std::function<bool()>& stop)
    {
        const auto stopped = [&] { return stop && stop(); };
        const auto& how = request.how;
        const auto program = paths::inspect(request.program_folder / how.program, false, true);
        if (program.error != paths::path_error::none || program.directory) return "its program " + how.program + " isn't in the package";
        const auto progress = request.data / "progress", content = request.data / ("content-" + request.version);
        if (!ready_folder(request.data) || !ready_folder(progress) || !ready_folder(content)) return "its folders can't be used";

        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        const paths::handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
        const paths::handle output(CreateFileW(paths::extended(request.log).c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ, &inherit,
                                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!input || !output) return "its log can't be written";
        const auto prefixes = ignored();
        // The working folder is the program's own: it is checked, and Windows looks there for libraries.
        const auto launch = [&](show23::child_process& child, const std::vector<std::wstring>& arguments)
        {
            return child.start_filtered(program.path, request.program_folder, arguments, input.get(), output.get(), true, {}, prefixes);
        };

        if (std::ranges::any_of(how.content, [&](const std::string& name) { return !has_content(content / name); }))
        {
            auto from = request.image ? how.from_image : how.from_folder;
            if (const auto own = std::ranges::find(from, read_image_word); own != from.end())
            {
                if (request.read_image.empty()) from.clear();
                else from.insert(own, "-c");
            }
            if (from.empty()) return request.image ? std::string(needs_folder) : "it can't read the player's copy from a folder";
            // Into a folder of its own first, so that an interrupted try leaves nothing half done.
            const auto unfinished = request.data / std::format(".new-content-{}-{}", GetCurrentProcessId(), GetTickCount64());
            const auto clean = utils::finally([&] { remove_folder(unfinished); });
            if (!ready_folder(unfinished)) return "its folders can't be used";
            const auto arguments = fill_in(from, {{"program", request.program_folder.native()}, {"game", request.game.native()}, {"content", unfinished.native()},
                {"read_image", request.read_image}});
            if (!arguments) return "the list has a word this launcher doesn't know";
            show23::child_process reader;
            if (!launch(reader, *arguments)) return std::format("reading the player's copy couldn't be started: {}", GetLastError());
            const auto end = clock::now() + request.prepare_wait;
            while (reader.running() && !stopped() && clock::now() < end) Sleep(50);
            const auto code = reader.exit_code();
            reader.stop();
            if (!code) return stopped() ? "cancelled" : "reading the player's copy took too long";
            if (*code) return std::format("reading the player's copy ended with code {}", *code);
            for (const auto& name : how.content)
                if (!has_content(unfinished / name) || !MoveFileExW(paths::extended(unfinished / name).c_str(), paths::extended(content / name).c_str(),
                                                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    return "reading the player's copy gave no " + name;
            // Python loads what lies beside its script. The files of the ZIP are locked, but others can be added.
            if (request.untouched && !request.untouched()) return "reading the player's copy left a file beside the program";
        }

        const winsock network;
        if (!network.ready) return "Windows' network isn't there";
        const auto end = clock::now() + request.start_wait;
        // Another program can take a port between the look and the start: then once more with others.
        for (int attempt = 0; attempt < 3 && clock::now() < end; ++attempt)
        {
            const auto ports = free_ports();
            if (!ports) return "there is no free port";
            const std::vector<std::pair<std::string_view, std::wstring>> values{{"program", request.program_folder.native()},
                {"game", request.game.native()}, {"content", content.native()}, {"progress", progress.native()},
                {"port", std::to_wstring((*ports)[0])}, {"port2", std::to_wstring((*ports)[1])}};
            const auto arguments = fill_in(how.arguments, values);
            auto for_game = fill_in(how.game_arguments, values);
            if (!arguments || !for_game) return "the list has a word this launcher doesn't know";
            if (!launch(child_, *arguments)) return std::format("it couldn't be started: {}", GetLastError());
            while (child_.running() && !stopped() && clock::now() < end)
            {
                if (listens(child_.id(), (*ports)[0]) && answers((*ports)[0], how.ready))
                {
                    game_arguments_ = std::move(*for_game);
                    return {};
                }
                Sleep(50);
            }
            const bool ended = !child_.running();
            child_.stop();
            if (stopped()) return "cancelled";
            if (!ended) return "it didn't answer in time";
        }
        return "it ended by itself";
    }
}
