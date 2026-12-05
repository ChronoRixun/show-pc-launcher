#include "std_include.hpp"
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <bcrypt.h>
#include "lobby.hpp"

#include <utils/cryptography.hpp>
#include <utils/finally.hpp>

#include <rapidjson/writer.h>

#include <array>
#include <atomic>
#include <utility>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace pvp::lobby
{
    namespace
    {
        using clock = std::chrono::steady_clock;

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

        bool try_send(SOCKET s, const message& value)
        {
            const auto data = encode(value);
            return send(s, data.data(), static_cast<int>(data.size()), 0) == static_cast<int>(data.size());
        }

        bool send_all(SOCKET s, std::string_view data, const clock::time_point deadline)
        {
            while (!data.empty())
            {
                if (clock::now() >= deadline) return false;
                const auto sent = send(s, data.data(), static_cast<int>(data.size()), 0);
                if (sent > 0)
                {
                    data.remove_prefix(static_cast<std::size_t>(sent));
                    continue;
                }
                if (sent == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) return false;
                WSAPOLLFD ready{s, POLLWRNORM, 0};
                if (WSAPoll(&ready, 1, 50) < 0) return false;
            }
            return clock::now() < deadline;
        }

        std::string lower_hex(std::span<const UCHAR> bytes)
        {
            constexpr std::string_view digits = "0123456789abcdef";
            std::string result;
            result.reserve(bytes.size() * 2);
            for (const auto byte : bytes)
            {
                result += digits[byte >> 4];
                result += digits[byte & 15];
            }
            return result;
        }

        std::string random_token()
        {
            std::array<UCHAR, invitation_digits / 2> bytes{};
            if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return {};
            return lower_hex(bytes);
        }

        bool matches_proof(std::string_view expected, std::string_view received)
        {
            if (expected.size() != 64 || received.size() != 64) return false;
            volatile unsigned difference = 0;
            for (std::size_t i = 0; i < 64; ++i)
                difference = difference | static_cast<unsigned>(expected[i] ^ received[i]);
            return difference == 0;
        }

        message refusal(std::string reason, std::string part = {})
        {
            message out;
            out.type = kind::refuse;
            out.reason = std::move(reason);
            out.part = std::move(part);
            return out;
        }

        // One read per poll, then dispatch frames before reading again.
        bool receive(SOCKET s, line_reader& reader)
        {
            char buffer[read_chunk];
            const auto count = recv(s, buffer, sizeof(buffer), 0);
            if (count > 0)
            {
                reader.feed({buffer, static_cast<std::size_t>(count)});
                return true;
            }
            return count == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK;
        }

        void close_peer(socket_handle& s)
        {
            if (s) shutdown(s.value, SD_SEND);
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
        constexpr std::array<const char*, 6> names{"hello", "accept", "refuse", "start", "leave", "challenge"};
        writer.String(names[static_cast<std::size_t>(value.type)]);
        if (value.type == kind::hello || value.type == kind::accept)
            write_identity(writer, value.who, value.type == kind::hello);
        if (!value.nonce.empty())
        {
            writer.Key("nonce");
            writer.String(value.nonce.data(), static_cast<rapidjson::SizeType>(value.nonce.size()));
        }
        if (!value.proof.empty())
        {
            writer.Key("proof");
            writer.String(value.proof.data(), static_cast<rapidjson::SizeType>(value.proof.size()));
        }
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
        if (line.empty() || line.size() > max_line || line.find('\0') != line.npos) return out;
        try
        {
            rapidjson::Document document;
            document.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(line.data(), line.size());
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
            if (*type == "hello" || *type == "accept" || *type == "challenge")
            {
                const auto nonce = text(document, "nonce", invitation_digits, invitation_digits, hex_char);
                if (!nonce) return out;
                value.nonce = *nonce;
                if (*type == "challenge")
                {
                    value.type = kind::challenge;
                    out.ok = true;
                }
                else
                {
                    value.type = *type == "hello" ? kind::hello : kind::accept;
                    const auto proof = text(document, "proof", 64, 64, hex_char);
                    if (proof && read_identity(document, value.who, value.type == kind::hello))
                    {
                        value.proof = *proof;
                        out.ok = true;
                    }
                }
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

    std::string handshake_proof(const std::string_view invitation, const std::string_view challenge, const message& value)
    {
        if (!all_of(invitation, invitation_digits, invitation_digits, hex_char) ||
            !all_of(challenge, invitation_digits, invitation_digits, hex_char)) return {};
        // The encoded message binds the role, joiner nonce and declared identity to this connection.
        auto signed_message = value;
        signed_message.proof.clear();
        const auto bytes = "show-pc-lobby/2\n" + std::string(challenge) + "\n" + encode(signed_message);
        BCRYPT_ALG_HANDLE provider{};
        if (BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
            return {};
        const auto release_provider = utils::finally([&] { BCryptCloseAlgorithmProvider(provider, 0); });
        BCRYPT_HASH_HANDLE hash{};
        if (BCryptCreateHash(provider, &hash, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(invitation.data())),
            static_cast<ULONG>(invitation.size()), 0) < 0) return {};
        const auto release_hash = utils::finally([&] { BCryptDestroyHash(hash); });
        std::array<UCHAR, 32> digest{};
        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
            static_cast<ULONG>(bytes.size()), 0) < 0 || BCryptFinishHash(hash, digest.data(),
            static_cast<ULONG>(digest.size()), 0) < 0) return {};
        return lower_hex(digest);
    }

    message decide(const identity& host, const parsed& hello, const std::string_view invitation, const std::string_view challenge)
    {
        if (hello.other_version) return refusal("protocol");
        if (!hello.ok || hello.value.type != kind::hello) return refusal("invalid");
        if (!matches_proof(handshake_proof(invitation, challenge, hello.value), hello.value.proof))
            return refusal("invitation");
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
        out.nonce = hello.value.nonce;
        out.proof = handshake_proof(invitation, challenge, out);
        return out.proof.empty() ? refusal("invalid") : out;
    }

    const char* known_reason(const std::string_view reason)
    {
        constexpr std::array<const char*, 11> reasons{"protocol", "title", "fingerprint", "busy", "timeout", "address", "invitation",
            "invalid", "changed", "hostFailed", "canceled"};
        for (const auto* known : reasons)
            if (reason == known) return known;
        return "unknown";
    }

    void line_reader::feed(const std::string_view bytes)
    {
        if (oversize_) return;
        if (bytes.size() > max_queued - buffer_.size())
        {
            oversize_ = true;
            buffer_.clear();
            return;
        }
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
        auto invitation = random_token();
        if (invitation.empty()) return nullptr;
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
        out->invitation_ = std::move(invitation);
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

    bool host::command(const operation action, const connection_id connection, std::string reason)
    {
        std::lock_guard serial(command_mutex_);
        std::unique_lock lock(mutex_);
        if (status_.phase == host_phase::closed || status_.phase == host_phase::started) return false;
        pending_ = action;
        pending_connection_ = connection;
        pending_reason_ = std::move(reason);
        pending_done_ = false;
        pending_result_ = false;
        done_.wait(lock, [&] { return pending_done_; });
        return pending_result_;
    }

    bool host::claim(const connection_id connection) { return command(operation::claim, connection); }
    bool host::start(const connection_id connection) { return command(operation::start, connection); }
    void host::refuse_peer(const connection_id connection, std::string reason)
    {
        command(operation::refuse, connection, std::move(reason));
    }
    void host::close() { command(operation::close); }

    void host::run()
    {
        socket_handle listener(static_cast<SOCKET>(listener_));
        socket_handle peer;
        const auto wake = utils::finally([&]
        {
            close_peer(peer);
            listener.reset();
            std::lock_guard lock(mutex_);
            if (status_.phase != host_phase::started) status_.phase = host_phase::closed;
            status_.connection = 0;
            pending_done_ = true;
            done_.notify_all();
        });
        line_reader reader;
        auto phase = host_phase::listening;
        auto deadline = clock::time_point::max();
        std::string nonce;
        ipv4 address{};
        connection_id connection{};
        static std::atomic<connection_id> next_connection{};

        const auto record_refusal = [&](const ipv4 from, const message& answer)
        {
            std::lock_guard lock(mutex_);
            status_.refused_peer = from;
            status_.refused_reason = answer.reason;
            status_.refused_part = answer.part;
            ++status_.refusals;
        };
        const auto drop_peer = [&]
        {
            close_peer(peer);
            reader = {};
            deadline = clock::time_point::max();
            connection = 0;
            phase = phase == host_phase::starting ? host_phase::closed : host_phase::listening;
            std::lock_guard lock(mutex_);
            status_.phase = phase;
            status_.connection = 0;
            status_.peer = {};
            status_.peer_player.clear();
            status_.peer_launcher.clear();
            status_.peer_home.clear();
            status_.peer_away.clear();
        };
        const auto refuse = [&](const message& answer)
        {
            try_send(peer.value, answer);
            record_refusal(address, answer);
            drop_peer();
        };
        const auto expire = [&]
        {
            if (peer && clock::now() >= deadline) refuse(refusal("timeout"));
        };

        while (phase != host_phase::closed)
        {
            expire();
            if (phase == host_phase::closed) return;

            bool has_command;
            {
                std::lock_guard lock(mutex_);
                has_command = pending_ != operation::none;
            }
            WSAPOLLFD sockets[2]{{listener.value, POLLRDNORM, 0}, {peer.value, POLLRDNORM, 0}};
            if (WSAPoll(sockets, peer ? 2 : 1, has_command ? 0 : 50) < 0) return;

            // A readable socket never extends either deadline. Process the current peer before
            // handling new connections or approving a launch.
            expire();
            if (peer && (sockets[1].revents & (POLLRDNORM | POLLHUP | POLLERR)))
            {
                if (!receive(peer.value, reader)) drop_peer();
                if (peer && reader.oversize()) refuse(refusal("invalid"));
                while (peer)
                {
                    expire();
                    if (!peer) break;
                    const auto line = reader.next();
                    if (!line)
                    {
                        if (reader.oversize()) refuse(refusal("invalid"));
                        break;
                    }
                    const auto incoming = parse(*line);
                    if (phase != host_phase::handshake)
                    {
                        if (incoming.ok && incoming.value.type == kind::leave) drop_peer();
                        else refuse(refusal("invalid"));
                        break;
                    }
                    const auto answer = decide(me_, incoming, invitation_, nonce);
                    expire();
                    if (!peer) break;
                    if (answer.type != kind::accept)
                    {
                        refuse(answer);
                        break;
                    }
                    if (!try_send(peer.value, answer))
                    {
                        drop_peer();
                        break;
                    }
                    phase = host_phase::accepted;
                    deadline = clock::now() + options_.reservation_timeout;
                    connection = ++next_connection;
                    std::lock_guard lock(mutex_);
                    status_.phase = phase;
                    status_.connection = connection;
                    status_.peer_player = incoming.value.who.player;
                    status_.peer_launcher = incoming.value.who.launcher;
                    status_.peer_home = incoming.value.who.home;
                    status_.peer_away = incoming.value.who.away;
                }
            }
            expire();
            if (phase == host_phase::closed) return;

            operation pending;
            connection_id requested;
            std::string reason;
            {
                std::lock_guard lock(mutex_);
                pending = std::exchange(pending_, operation::none);
                requested = pending_connection_;
                reason = std::move(pending_reason_);
            }
            if (pending != operation::none)
            {
                bool result{};
                if (pending == operation::close)
                {
                    if (peer) try_send(peer.value, refusal("canceled"));
                    phase = host_phase::closed;
                    result = true;
                }
                else if (peer && connection && requested == connection)
                {
                    if (pending == operation::claim && phase == host_phase::accepted)
                    {
                        phase = host_phase::starting;
                        deadline = clock::time_point::max();
                        result = true;
                    }
                    else if (pending == operation::start && phase == host_phase::starting)
                    {
                        message start;
                        start.type = kind::start;
                        result = try_send(peer.value, start);
                        phase = result ? host_phase::started : host_phase::closed;
                    }
                    else if (pending == operation::refuse)
                    {
                        refuse(refusal(std::move(reason)));
                        result = true;
                    }
                }
                if (phase == host_phase::closed || phase == host_phase::started)
                {
                    listener.reset();
                    close_peer(peer);
                }
                {
                    std::lock_guard lock(mutex_);
                    status_.phase = phase;
                    pending_result_ = result;
                    pending_done_ = true;
                    done_.notify_all();
                }
                if (phase == host_phase::closed || phase == host_phase::started) return;
            }

            if (!(sockets[0].revents & POLLRDNORM)) continue;
            sockaddr_in from{};
            int size = sizeof(from);
            socket_handle incoming(accept(listener.value, reinterpret_cast<sockaddr*>(&from), &size));
            if (!incoming || !nonblocking(incoming.value)) continue;
            const ipv4 incoming_address{ntohl(from.sin_addr.s_addr)};
            auto refused = peer ? std::string("busy") :
                options_.peer_refusal ? options_.peer_refusal(incoming_address) : std::string();
            if (!refused.empty())
            {
                const auto answer = refusal(std::move(refused));
                try_send(incoming.value, answer);
                close_peer(incoming);
                record_refusal(incoming_address, answer);
                continue;
            }

            deadline = clock::now() + options_.handshake_timeout;
            nonce = random_token();
            message challenge;
            challenge.type = kind::challenge;
            challenge.nonce = nonce;
            if (nonce.empty() || !try_send(incoming.value, challenge)) continue;
            peer = std::move(incoming);
            address = incoming_address;
            phase = host_phase::handshake;
            std::lock_guard lock(mutex_);
            status_.phase = phase;
            status_.peer = address;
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
        if (!all_of(options_.invitation, invitation_digits, invitation_digits, hex_char))
            return end(join_phase::failed, "invitation");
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
                if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
                if (result > 0)
                {
                    int error{};
                    int size = sizeof(error);
                    if ((ready.revents & POLLERR) ||
                        getsockopt(s.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) != 0 || error)
                        return end(join_phase::failed, "unreachable");
                    // A host that refuses at once may already have answered and closed its
                    // side before this first poll. The connection succeeded, so read the answer.
                    if (ready.revents & (POLLWRNORM | POLLHUP)) break;
                }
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
        end(join_phase::waiting);
        auto deadline = clock::now() + options_.handshake_timeout;
        const auto join_nonce = random_token();
        if (join_nonce.empty()) return end(join_phase::failed, "invalid");

        line_reader reader;
        auto phase = join_phase::waiting;
        std::string challenge;
        for (;;)
        {
            if (leaving())
            {
                message bye;
                bye.type = kind::leave;
                try_send(s.value, bye);
                return end(join_phase::closed);
            }
            if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
            WSAPOLLFD ready{s.value, POLLRDNORM, 0};
            if (WSAPoll(&ready, 1, 50) < 0) return end(join_phase::failed, "closed");
            if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
            if (!(ready.revents & (POLLRDNORM | POLLHUP | POLLERR))) continue;
            if (!receive(s.value, reader)) return end(join_phase::failed, "closed");
            if (reader.oversize()) return end(join_phase::failed, "invalid");
            while (const auto line = reader.next())
            {
                if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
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
                if (phase == join_phase::waiting && challenge.empty() && value.type == kind::challenge)
                {
                    challenge = value.nonce;
                    message hello;
                    hello.type = kind::hello;
                    hello.who = me_;
                    hello.nonce = join_nonce;
                    hello.proof = handshake_proof(options_.invitation, challenge, hello);
                    if (hello.proof.empty()) return end(join_phase::failed, "invitation");
                    if (!send_all(s.value, encode(hello), deadline))
                        return end(join_phase::failed, clock::now() >= deadline ? "timeout" : "closed");
                    continue;
                }
                if (phase == join_phase::waiting && !challenge.empty() && value.type == kind::accept)
                {
                    if (value.nonce != join_nonce ||
                        !matches_proof(handshake_proof(options_.invitation, challenge, value), value.proof))
                        return end(join_phase::refused, "invitation");
                    if (value.who.title != me_.title) return end(join_phase::refused, "title");
                    if (value.who.fingerprint != me_.fingerprint) return end(join_phase::refused, "fingerprint", "fingerprint");
                    if (clock::now() >= deadline) return end(join_phase::failed, "timeout");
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
        }
    }
}
