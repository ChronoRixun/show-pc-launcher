#include "std_include.hpp"
#include "versus_result.hpp"

#include <array>
#include <fstream>

namespace pvp
{
    namespace
    {
        std::string text(const rapidjson::Value& object, const char* key, std::size_t max)
        {
            const auto field = object.FindMember(key);
            if (field == object.MemberEnd() || !field->value.IsString() || field->value.GetStringLength() > max) return {};
            std::string value(field->value.GetString(), field->value.GetStringLength());
            if (!std::ranges::all_of(value, [](unsigned char c) { return c >= 0x20 && c < 0x7f; })) return {};
            return value;
        }

        bool flag(const rapidjson::Value& object, const char* key)
        {
            const auto field = object.FindMember(key);
            return field != object.MemberEnd() && field->value.IsTrue();
        }

        std::uint64_t count(const rapidjson::Value& object, const char* key)
        {
            const auto field = object.FindMember(key);
            return field != object.MemberEnd() && field->value.IsUint64() ? field->value.GetUint64() : 0;
        }
    }

    versus_result parse_versus_result(const std::string_view json)
    {
        versus_result out;
        if (json.empty() || json.size() > versus_result_limit) return out;
        try
        {
            rapidjson::Document document;
            document.Parse<rapidjson::kParseIterativeFlag>(json.data(), json.size());
            if (document.HasParseError() || !document.IsObject()) return out;
            const auto version = document.FindMember("versus_protocol");
            if (version == document.MemberEnd() || !version->value.IsUint() || version->value.GetUint() < 1) return out;
            out.state = text(document, "state", 32);
            out.final = flag(document, "final");
            out.connected = flag(document, "connection_established");
            out.role = text(document, "role", 8);
            out.peer = text(document, "peer", 32);
            out.packets_in = count(document, "packets_in");
            out.packets_out = count(document, "packets_out");
            constexpr std::array<const char*, 7> reasons{
                "none", "FINISHED", "QUIT_ON", "QUIT", "DISCONNECTED_ON", "DIVERGENCE", "FORFEIT_ON"};
            const auto reason = text(document, "end_reason", 32);
            out.end_reason = "unknown";
            for (const auto* known : reasons)
                if (reason == known) out.end_reason = known;
            out.read = true;
        }
        catch (...) { out = {}; }
        return out;
    }

    versus_result read_versus_result(const std::filesystem::path& file)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(file, error);
        if (error || !size || size > versus_result_limit) return {};
        std::ifstream stream(file, std::ios::binary);
        std::string bytes(static_cast<std::size_t>(size), '\0');
        if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return {};
        return parse_versus_result(bytes);
    }

    const char* outcome(const versus_result& result)
    {
        if (!result.read) return "noResult";
        const auto& reason = result.end_reason;
        if (reason == "FINISHED") return "finished";
        if (reason == "QUIT_ON") return "opponentQuit";
        if (reason == "QUIT") return "youQuit";
        if (reason == "DISCONNECTED_ON") return "connectionLost";
        if (reason == "DIVERGENCE") return "divergence";
        if (reason == "FORFEIT_ON") return "opponentForfeit";
        return result.final ? "closed" : "noResult";
    }
}
