#include "std_include.hpp"
#include <WinSock2.h>
#include <WS2tcpip.h>
#include "lobby.hpp"

#include <utils/cryptography.hpp>

#include <rapidjson/writer.h>

#include <array>
#include <utility>

#pragma comment(lib, "ws2_32.lib")

namespace pvp::lobby
{
    namespace
    {
        using clock = std::chrono::steady_clock;
        constexpr auto send_timeout = std::chrono::seconds(2);

        bool network()
        {
            static const bool ready = []
            {
                WSADATA data{};
                return WSAStartup(MAKEWORD(2, 2), &data) == 0;
            }();
            return ready;
        }

        bool all_of(std::string_view text, std::size_t min, std::size_t max, bool (*allowed)(unsigned char))
        {
            return text.size() >= min && text.size() <= max && std::ranges::all_of(text, allowed);
        }

        bool key_char(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; }
        bool title_char(unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
        bool hex_char(unsigned char c) { return (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9'); }
        // Part values are versions, hex digests, counts and words: never a path.
        bool printable(unsigned char c) { return c >= 0x20 && c < 0x7f && c != '\\' && c != '/' && c != ':'; }
        bool version_char(unsigned char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+';
        }
        bool reason_char(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
        // A name a player typed: UTF-8 without control characters.
        bool name_char(unsigned char c) { return c >= 0x20 && c != 0x7f; }

        std::optional<std::string> text(const rapidjson::Value& object, const char* key, std::size_t min, std::size_t max,
                                        bool (*allowed)(unsigned char), bool optional = false)
        {
            const auto field = object.FindMember(key);
            if (field == object.MemberEnd()) return optional ? std::optional<std::string>("") : std::nullopt;
            if (!field->value.IsString()) return std::nullopt;
            std::string value(field->value.GetString(), field->value.GetStringLength());
            if (!all_of(value, min, max, allowed)) return std::nullopt;
            return value;
        }

        bool read_identity(const rapidjson::Value& object, identity& who, bool with_parts)
        {
            const auto title = text(object, "title", 1, 16, title_char);
            const auto fingerprint = text(object, "fingerprint", 64, 64, hex_char);
            const auto launcher = text(object, "launcher", 0, 32, version_char, true);
            const auto player = text(object, "player", 0, 48, name_char, true);
            const auto home = text(object, "home", 0, 32, name_char, true);
            const auto away = text(object, "away", 0, 32, name_char, true);
            if (!title || !fingerprint || !launcher || !player || !home || !away) return false;
            who = {*title, *fingerprint, {}, *launcher, *player, *home, *away};
            if (!with_parts) return true;
            const auto parts = object.FindMember("parts");
            if (parts == object.MemberEnd() || !parts->value.IsArray() || parts->value.Empty() ||
                parts->value.Size() > max_parts) return false;
            for (const auto& item : parts->value.GetArray())
            {
                if (!item.IsObject()) return false;
                const auto key = text(item, "key", 1, 32, key_char);
                const auto value = text(item, "value", 1, max_value, printable);
                if (!key || !value) return false;
                who.parts.push_back({*key, *value});
            }
            return true;
        }

        void write_identity(rapidjson::Writer<rapidjson::StringBuffer>& writer, const identity& who, bool with_parts)
        {
            const auto field = [&](const char* key, const std::string& value)
            {
                writer.Key(key);
                writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
            };
            field("title", who.title);
            field("fingerprint", who.fingerprint);
            if (with_parts)
            {
                writer.Key("parts");
                writer.StartArray();
                for (const auto& item : who.parts)
                {
                    writer.StartObject();
                    field("key", item.key);
                    field("value", item.value);
                    writer.EndObject();
                }
                writer.EndArray();
            }
            field("launcher", who.launcher);
            field("player", who.player);
            if (!who.home.empty()) field("home", who.home);
            if (!who.away.empty()) field("away", who.away);
        }

        // ---- sockets ----

        struct socket_handle
        {
            SOCKET value = INVALID_SOCKET;
            socket_handle() = default;
            explicit socket_handle(SOCKET s) : value(s) {}
            socket_handle(socket_handle&& other) noexcept : value(std::exchange(other.value, INVALID_SOCKET)) {}
            socket_handle& operator=(socket_handle&& other) noexcept
            {
                if (this != &other) { reset(); value = std::exchange(other.value, INVALID_SOCKET); }
                return *this;
            }
            ~socket_handle() { reset(); }
            void reset()
            {
                if (value != INVALID_SOCKET) closesocket(value);
                value = INVALID_SOCKET;
            }
            explicit operator bool() const { return value != INVALID_SOCKET; }
        };

        sockaddr_in endpoint(const ipv4 address, const std::uint16_t port)
        {
            sockaddr_in out{};
            out.sin_family = AF_INET;
            out.sin_addr.s_addr = htonl(address.value);
            out.sin_port = htons(port);
            return out;
        }

        bool nonblocking(SOCKET s)
        {
            u_long on = 1;
            return ioctlsocket(s, FIONBIO, &on) == 0;
        }

        bool send_all(SOCKET s, std::string_view data)
        {
            const auto deadline = clock::now() + send_timeout;
            while (!data.empty())
            {
                const auto sent = send(s, data.data(), static_cast<int>((std::min)(data.size(), std::size_t{65536})), 0);
                if (sent > 0)
                {
                    data.remove_prefix(static_cast<std::size_t>(sent));
                    continue;
                }
                if (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) return false;
                if (clock::now() >= deadline) return false;
                WSAPOLLFD ready{s, POLLWRNORM, 0};
                if (WSAPoll(&ready, 1, 50) < 0) return false;
            }
            return true;
        }

        bool send_message(SOCKET s, const message& value)
        {
            return send_all(s, encode(value));
        }

        message refusal(std::string reason, std::string part = {})
        {
            message out;
            out.type = kind::refuse;
            out.reason = std::move(reason);
            out.part = std::move(part);
            return out;
        }

        // Reads what is there without waiting: false when the other side closed or failed.
        bool receive(SOCKET s, line_reader& reader)
        {
            char buffer[4096];
            for (;;)
            {
                const auto count = recv(s, buffer, sizeof(buffer), 0);
                if (count > 0)
                {
                    reader.feed({buffer, static_cast<std::size_t>(count)});
                    if (reader.oversize()) return true;
                    continue;
                }
                if (count == 0) return false;
                return WSAGetLastError() == WSAEWOULDBLOCK;
            }
        }

        // Closing a socket with unread bytes resets the connection, and the other side may then lose
        // the last line sent to it (a refusal). Send the end first and read what still arrives, briefly.
        void close_gracefully(socket_handle& s)
        {
            if (!s) return;
            shutdown(s.value, SD_SEND);
            const auto deadline = clock::now() + std::chrono::milliseconds(500);
            std::size_t drained{};
            char buffer[4096];
            while (clock::now() < deadline && drained < 256 * 1024)
            {
                WSAPOLLFD ready{s.value, POLLRDNORM, 0};
                if (WSAPoll(&ready, 1, 50) < 0) break;
                if (!(ready.revents & (POLLRDNORM | POLLHUP | POLLERR))) continue;
                const auto count = recv(s.value, buffer, sizeof(buffer), 0);
                if (count <= 0 && !(count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)) break;
                if (count > 0) drained += static_cast<std::size_t>(count);
            }
            s.reset();
        }
    }

    // ---- messages ----

    std::string encode(const message& value)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer writer(buffer);
        writer.StartObject();
        writer.Key("lobby");
        writer.Uint(protocol);
        writer.Key("type");
        constexpr std::array<const char*, 5> names{"hello", "accept", "refuse", "start", "leave"};
        writer.String(names[static_cast<std::size_t>(value.type)]);
        if (value.type == kind::hello || value.type == kind::accept)
            write_identity(writer, value.who, value.type == kind::hello);
        if (value.type == kind::refuse)
        {
            writer.Key("reason");
            writer.String(value.reason.data(), static_cast<rapidjson::SizeType>(value.reason.size()));
            if (!value.part.empty())
            {
                writer.Key("part");
                writer.String(value.part.data(), static_cast<rapidjson::SizeType>(value.part.size()));
            }
        }
        writer.EndObject();
        return std::string(buffer.GetString(), buffer.GetSize()) + '\n';
    }

    parsed parse(std::string_view line)
    {
        parsed out;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.remove_suffix(1);
        if (line.empty() || line.size() > max_line) return out;
        try
        {
            rapidjson::Document document;
            document.Parse<rapidjson::kParseIterativeFlag>(line.data(), line.size());
            if (document.HasParseError() || !document.IsObject()) return out;
            const auto version = document.FindMember("lobby");
            if (version == document.MemberEnd() || !version->value.IsUint()) return out;
            out.version = version->value.GetUint();
            if (out.version != protocol)
            {
                out.other_version = true;
                return out;
            }
            const auto type = text(document, "type", 1, 16, reason_char);
            if (!type) return out;
            auto& value = out.value;
            if (*type == "hello")
            {
                value.type = kind::hello;
                out.ok = read_identity(document, value.who, true);
            }
            else if (*type == "accept")
            {
                value.type = kind::accept;
                out.ok = read_identity(document, value.who, false);
            }
            else if (*type == "refuse")
            {
                value.type = kind::refuse;
                const auto reason = text(document, "reason", 1, 24, reason_char);
                const auto part = text(document, "part", 0, 32, key_char, true);
                if (reason && part)
                {
                    value.reason = *reason;
                    value.part = *part;
                    out.ok = true;
                }
            }
            else if (*type == "start") { value.type = kind::start; out.ok = true; }
            else if (*type == "leave") { value.type = kind::leave; out.ok = true; }
        }
        catch (...) { out.ok = false; }
        return out;
    }

    std::string canonical_text(const std::span<const part> parts)
    {
        std::string out;
        for (const auto& item : parts) out += item.key + ' ' + item.value + '\n';
        return out;
    }

    std::string digest_of(const std::span<const part> parts)
    {
        const auto text = canonical_text(parts);
        utils::cryptography::sha256::stream hash;
        hash.update(text.data(), text.size());
        return hash.finish_hex();
    }

    std::string first_difference(const std::span<const part> mine, const std::span<const part> theirs)
    {
        const auto common = (std::min)(mine.size(), theirs.size());
        for (std::size_t i = 0; i < common; ++i)
            if (mine[i] != theirs[i]) return mine[i].key;
        if (mine.size() > common) return mine[common].key;
        if (theirs.size() > common) return theirs[common].key;
        return {};
    }

    message decide(const identity& host, const parsed& hello)
    {
        if (hello.other_version) return refusal("protocol");
        if (!hello.ok || hello.value.type != kind::hello) return refusal("invalid");
        const auto& joiner = hello.value.who;
        if (joiner.title != host.title) return refusal("title");
        if (digest_of(joiner.parts) != joiner.fingerprint) return refusal("invalid");
        if (joiner.fingerprint != host.fingerprint)
        {
            auto part = first_difference(host.parts, joiner.parts);
            if (part.empty()) part = "fingerprint";
            return refusal("fingerprint", std::move(part));
        }
        message out;
        out.type = kind::accept;
        out.who = host;
        out.who.parts.clear();
        out.who.home.clear();
        out.who.away.clear();
        return out;
    }

    const char* known_reason(const std::string_view reason)
    {
        constexpr std::array<const char*, 10> reasons{"protocol", "title", "fingerprint", "busy", "timeout", "address",
            "invalid", "changed", "hostFailed", "canceled"};
        for (const auto* known : reasons)
            if (reason == known) return known;
        return "unknown";
    }

    void line_reader::feed(const std::string_view bytes)
    {
        if (oversize_) return;
        buffer_.append(bytes);
        const auto end = buffer_.find('\n');
        if ((end == buffer_.npos && buffer_.size() > max_line) || (end != buffer_.npos && end > max_line))
        {
            oversize_ = true;
            buffer_.clear();
        }
    }

    std::optional<std::string> line_reader::next()
    {
        if (oversize_) return std::nullopt;
        const auto end = buffer_.find('\n');
        if (end == buffer_.npos) return std::nullopt;
        auto line = buffer_.substr(0, end);
        buffer_.erase(0, end + 1);
        // The next line may already be too long.
        if (const auto following = buffer_.find('\n');
            (following == buffer_.npos && buffer_.size() > max_line) || (following != buffer_.npos && following > max_line))
        {
            oversize_ = true;
            buffer_.clear();
        }
        return line;
    }

    // ---- host ----

    std::unique_ptr<host> host::open(identity me, host_options options, std::string& error)
    {
        error = "network";
        if (!network()) return nullptr;
        socket_handle listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (!listener) return nullptr;
        BOOL exclusive = TRUE;
        const auto address = endpoint(options.address, options.port);
        if (setsockopt(listener.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
                       sizeof(exclusive)) != 0 || !nonblocking(listener.value)) return nullptr;
        if (bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(listener.value, 4) != 0)
        {
            error = "lobbyPort";
            return nullptr;
        }
        sockaddr_in bound{};
        int size = sizeof(bound);
        if (getsockname(listener.value, reinterpret_cast<sockaddr*>(&bound), &size) != 0) return nullptr;
        std::unique_ptr<host> out(new host());
        out->port_ = ntohs(bound.sin_port);
        out->me_ = std::move(me);
        out->options_ = std::move(options);
        out->listener_ = std::exchange(listener.value, INVALID_SOCKET);
        out->thread_ = std::jthread([raw = out.get()] { raw->run(); });
        error.clear();
        return out;
    }

    host::~host()
    {
        close();
        if (thread_.joinable()) thread_.join();
    }

    host_status host::status() const
    {
        std::lock_guard lock(mutex_);
        return status_;
    }

    bool host::command(const int kind, std::string reason)
    {
        std::unique_lock lock(mutex_);
        if (status_.phase == host_phase::closed || status_.phase == host_phase::started) return false;
        pending_ = kind;
        pending_reason_ = std::move(reason);
        pending_done_ = false;
        pending_result_ = false;
        done_.wait_for(lock, std::chrono::seconds(5), [&] { return pending_done_; });
        return pending_done_ && pending_result_;
    }

    bool host::start() { return command(1); }
    void host::refuse_peer(std::string reason) { command(2, std::move(reason)); }
    void host::close() { command(3); }

    void host::run()
    {
        socket_handle listener(static_cast<SOCKET>(listener_));
        socket_handle peer;
        line_reader reader;
        auto deadline = clock::time_point::max();

        const auto record_refusal = [&](const ipv4 address, const message& answer)
        {
            std::lock_guard lock(mutex_);
            status_.refused_peer = address;
            status_.refused_reason = answer.reason;
            status_.refused_part = answer.part;
            ++status_.refusals;
        };
        const auto drop_peer = [&]
        {
            close_gracefully(peer);
            reader = {};
            deadline = clock::time_point::max();
            std::lock_guard lock(mutex_);
            status_.phase = host_phase::listening;
            status_.peer = {};
            status_.peer_player.clear();
            status_.peer_launcher.clear();
            status_.peer_home.clear();
            status_.peer_away.clear();
        };
        const auto finish = [&](host_phase phase)
        {
            close_gracefully(peer);
            listener.reset();
            std::lock_guard lock(mutex_);
            status_.phase = phase;
        };

        for (;;)
        {
            // Commands from the launcher.
            int pending;
            std::string reason;
            {
                std::lock_guard lock(mutex_);
                pending = std::exchange(pending_, 0);
                reason = pending_reason_;
            }
            if (pending)
            {
                bool result{};
                host_phase phase;
                {
                    std::lock_guard lock(mutex_);
                    phase = status_.phase;
                }
                if (pending == 1 && phase == host_phase::accepted && peer)
                {
                    message start;
                    start.type = kind::start;
                    result = send_message(peer.value, start);
                    finish(result ? host_phase::started : host_phase::closed);
                }
                else if (pending == 2 && peer)
                {
                    send_message(peer.value, refusal(reason.empty() ? "canceled" : reason));
                    drop_peer();
                    result = true;
                }
                else if (pending == 3)
                {
                    if (peer) send_message(peer.value, refusal("canceled"));
                    finish(host_phase::closed);
                    result = true;
                }
                std::lock_guard lock(mutex_);
                pending_result_ = result;
                pending_done_ = true;
                done_.notify_all();
                if (status_.phase == host_phase::closed || status_.phase == host_phase::started) return;
                continue;
            }

            WSAPOLLFD sockets[2]{{listener.value, POLLRDNORM, 0}, {peer ? peer.value : INVALID_SOCKET, POLLRDNORM, 0}};
            const auto ready = WSAPoll(sockets, peer ? 2 : 1, 50);
            if (ready < 0)
            {
                finish(host_phase::closed);
                return;
            }

            if (sockets[0].revents & POLLRDNORM)
            {
                sockaddr_in from{};
                int size = sizeof(from);
                socket_handle incoming(accept(listener.value, reinterpret_cast<sockaddr*>(&from), &size));
                if (incoming && nonblocking(incoming.value))
                {
                    const ipv4 address{ntohl(from.sin_addr.s_addr)};
                    auto refused = peer ? std::string("busy") : options_.peer_refusal ? options_.peer_refusal(address) : std::string();
                    if (!refused.empty())
                    {
                        const auto answer = refusal(std::move(refused));
                        send_message(incoming.value, answer);
                        record_refusal(address, answer);
                        close_gracefully(incoming);
                    }
                    else
                    {
                        peer = std::move(incoming);
                        deadline = clock::now() + options_.handshake_timeout;
                        std::lock_guard lock(mutex_);
                        status_.phase = host_phase::handshake;
                        status_.peer = address;
                    }
                }
            }

            if (!peer) continue;
            host_phase phase;
            ipv4 address;
            {
                std::lock_guard lock(mutex_);
                phase = status_.phase;
                address = status_.peer;
            }
            if (sockets[1].revents & (POLLRDNORM | POLLHUP | POLLERR))
            {
                if (!receive(peer.value, reader))
                {
                    drop_peer();
                    continue;
                }
                if (reader.oversize())
                {
                    const auto answer = refusal("invalid");
                    send_message(peer.value, answer);
                    record_refusal(address, answer);
                    drop_peer();
                    continue;
                }
                while (peer)
                {
                    const auto line = reader.next();
                    if (!line)
                    {
                        if (reader.oversize())
                        {
                            const auto answer = refusal("invalid");
                            send_message(peer.value, answer);
                            record_refusal(address, answer);
                            drop_peer();
                        }
                        break;
                    }
                    const auto incoming = parse(*line);
                    if (phase == host_phase::handshake)
                    {
                        const auto answer = decide(me_, incoming);
                        if (!send_message(peer.value, answer) || answer.type != kind::accept)
                        {
                            if (answer.type != kind::accept) record_refusal(address, answer);
                            drop_peer();
                            break;
                        }
                        phase = host_phase::accepted;
                        deadline = clock::time_point::max();
                        std::lock_guard lock(mutex_);
                        status_.phase = phase;
                        status_.peer_player = incoming.value.who.player;
                        status_.peer_launcher = incoming.value.who.launcher;
                        status_.peer_home = incoming.value.who.home;
                        status_.peer_away = incoming.value.who.away;
                    }
                    else
                    {
                        // An accepted player only leaves; anything else ends the conversation.
                        if (!(incoming.ok && incoming.value.type == kind::leave))
                            send_message(peer.value, refusal("invalid"));
                        drop_peer();
                        break;
                    }
                }
                continue;
            }
            if (phase == host_phase::handshake && clock::now() >= deadline)
            {
                const auto answer = refusal("timeout");
                send_message(peer.value, answer);
                record_refusal(address, answer);
                drop_peer();
            }
        }
    }

    // ---- joiner ----

    std::unique_ptr<joiner> joiner::connect(identity me, join_options options)
    {
        std::unique_ptr<joiner> out(new joiner());
        out->me_ = std::move(me);
        out->options_ = std::move(options);
        out->thread_ = std::jthread([raw = out.get()] { raw->run(); });
        return out;
    }

    joiner::~joiner()
    {
        leave();
        if (thread_.joinable()) thread_.join();
    }

    join_status joiner::status() const
    {
        std::lock_guard lock(mutex_);
        return status_;
    }

    void joiner::leave()
    {
        std::lock_guard lock(mutex_);
        leave_ = true;
    }

    void joiner::run()
    {
        const auto end = [&](join_phase phase, std::string reason = {}, std::string part = {})
        {
            std::lock_guard lock(mutex_);
            status_.phase = phase;
            status_.reason = std::move(reason);
            status_.part = std::move(part);
        };
        const auto leaving = [&]
        {
            std::lock_guard lock(mutex_);
            return leave_;
        };
        if (!network()) return end(join_phase::failed, "unreachable");
        socket_handle s(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (!s || !nonblocking(s.value)) return end(join_phase::failed, "unreachable");
        if (options_.local)
        {
            const auto local = endpoint(*options_.local, 0);
            if (bind(s.value, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0)
                return end(join_phase::failed, "unreachable");
        }
        const auto target = endpoint(options_.host, options_.port);
        if (::connect(s.value, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) != 0)
        {
            if (WSAGetLastError() != WSAEWOULDBLOCK) return end(join_phase::failed, "unreachable");
            const auto deadline = clock::now() + options_.connect_timeout;
            for (;;)
            {
                if (leaving()) return end(join_phase::closed);
                WSAPOLLFD ready{s.value, POLLWRNORM, 0};
                const auto result = WSAPoll(&ready, 1, 50);
                if (result < 0) return end(join_phase::failed, "unreachable");
                if (result > 0)
                {
                    int error{};
                    int size = sizeof(error);
                    if ((ready.revents & (POLLERR | POLLHUP)) ||
                        getsockopt(s.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) != 0 || error)
                        return end(join_phase::failed, "unreachable");
                    if (ready.revents & POLLWRNORM) break;
                }
                if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
            }
        }
        {
            sockaddr_in local{};
            int size = sizeof(local);
            if (getsockname(s.value, reinterpret_cast<sockaddr*>(&local), &size) == 0)
            {
                std::lock_guard lock(mutex_);
                status_.local = {ntohl(local.sin_addr.s_addr)};
            }
        }
        message hello;
        hello.type = kind::hello;
        hello.who = me_;
        if (!send_message(s.value, hello)) return end(join_phase::failed, "closed");
        end(join_phase::waiting);

        line_reader reader;
        auto phase = join_phase::waiting;
        auto deadline = clock::now() + options_.handshake_timeout;
        for (;;)
        {
            if (leaving())
            {
                message bye;
                bye.type = kind::leave;
                send_message(s.value, bye);
                return end(join_phase::closed);
            }
            WSAPOLLFD ready{s.value, POLLRDNORM, 0};
            if (WSAPoll(&ready, 1, 50) < 0) return end(join_phase::failed, "closed");
            if (ready.revents & (POLLRDNORM | POLLHUP | POLLERR))
            {
                const auto open = receive(s.value, reader);
                if (reader.oversize()) return end(join_phase::failed, "invalid");
                while (const auto line = reader.next())
                {
                    const auto incoming = parse(*line);
                    if (incoming.other_version)
                    {
                        std::lock_guard lock(mutex_);
                        status_.host_protocol = incoming.version;
                        status_.phase = join_phase::refused;
                        status_.reason = "protocol";
                        return;
                    }
                    if (!incoming.ok) return end(join_phase::failed, "invalid");
                    const auto& value = incoming.value;
                    if (value.type == kind::refuse)
                        return end(join_phase::refused, known_reason(value.reason), value.part);
                    if (phase == join_phase::waiting && value.type == kind::accept)
                    {
                        phase = join_phase::accepted;
                        deadline = clock::time_point::max();
                        std::lock_guard lock(mutex_);
                        status_.phase = phase;
                        status_.host = value.who;
                        continue;
                    }
                    if (phase == join_phase::accepted && value.type == kind::start) return end(join_phase::started);
                    return end(join_phase::failed, "invalid");
                }
                if (reader.oversize()) return end(join_phase::failed, "invalid");
                if (!open) return end(join_phase::failed, "closed");
            }
            if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
        }
    }
}
