#include "std_include.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"
#include "updater/release_channel.hpp"

#include <array>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include <utils/cryptography.hpp>
#include <utils/string.hpp>
#include <versions/records.hpp>

namespace show26
{
    std::optional<render_size> parse_render_size(const std::string_view value)
    {
        const auto found = std::ranges::find(render_sizes, value);
        if (found == render_sizes.end()) return {};
        return static_cast<render_size>(found - render_sizes.begin());
    }

    render_support read_render_support(const std::string_view version, const std::string_view output,
                                       const bool option_rejected)
    {
        render_support support;
        if (option_rejected && versions::valid_version(version))
        {
            support.legacy = true;
            support.sizes[1] = release_channel::compare(version, "0.1.3") >= 0;
            support.sizes[2] = support.sizes[3] = release_channel::compare(version, "0.1.9") >= 0;
            support.experimental[2] = support.experimental[3] = support.sizes[2];
            return support;
        }
        if (output.empty()) return support;
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(output.data(), output.size());
        if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("schema") || !doc["schema"].IsInt() ||
            doc["schema"].GetInt() != 1 || !doc.HasMember("render_sizes") || !doc["render_sizes"].IsArray() ||
            !doc.HasMember("experimental_render_sizes") || !doc["experimental_render_sizes"].IsArray()) return support;
        support.reported = true;
        const auto read = [](const rapidjson::Value& list, auto& sizes)
        {
            for (const auto& entry : list.GetArray())
            {
                if (!entry.IsString()) continue;
                if (const auto size = parse_render_size({entry.GetString(), entry.GetStringLength()}))
                    sizes[static_cast<unsigned>(*size)] = true;
            }
        };
        read(doc["render_sizes"], support.sizes);
        read(doc["experimental_render_sizes"], support.experimental);
        if (const auto shadows = doc.FindMember("shadow_scale"); shadows != doc.MemberEnd() && shadows->value.IsArray())
        {
            std::array<bool, shadow_settings.size()> listed{};
            for (const auto& entry : shadows->value.GetArray())
                if (entry.IsString())
                    if (const auto setting = parse_shadow_setting({entry.GetString(), entry.GetStringLength()}))
                        listed[static_cast<unsigned>(*setting)] = true;
            support.shadow_scale = std::ranges::all_of(listed, [](bool value) { return value; });
        }
        if (const auto capabilities = doc.FindMember("capabilities");
            capabilities != doc.MemberEnd() && capabilities->value.IsArray())
        {
            support.mod_overlay = std::ranges::any_of(capabilities->value.GetArray(), [](const auto& entry)
            {
                return entry.IsString() && std::string_view(entry.GetString(), entry.GetStringLength()) == "mod-overlay-v1";
            });
        }
        return support;
    }

    std::vector<std::wstring> render_flags(const render_support& support, const render_size size,
        const bool prepare, const bool clear_inherited)
    {
        const auto effective = support.supports(size) ? size : render_size::full;
        switch (effective)
        {
        case render_size::p1080: return {L"--render-1080p"};
        case render_size::p900: return {L"--render-height", L"900"};
        case render_size::p720: return {L"--render-height", L"720"};
        case render_size::full:
            if (prepare && clear_inherited)
            {
                if (support.reported || support.supports(render_size::p720)) return {L"--render-height", L"0"};
                if (support.supports(render_size::p1080)) return {L"--no-render-1080p"};
            }
            return {};
        }
        return {};
    }

    render_size prepared_render_size(const fs::path& run)
    {
        const auto bytes = versions::read_record(run / "preview26.json", 1024 * 1024);
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return render_size::full;
        const auto& inputs = doc["inputs"];
        if (inputs.HasMember("render_1080p") && inputs["render_1080p"].IsTrue()) return render_size::p1080;
        if (inputs.HasMember("render_height") && inputs["render_height"].IsUint())
        {
            if (inputs["render_height"].GetUint() == 900) return render_size::p900;
            if (inputs["render_height"].GetUint() == 720) return render_size::p720;
        }
        return render_size::full;
    }

    std::optional<render_size> automatic_render_size(const utils::gpu::detection& card, const render_support& support)
    {
        if (!card.found) return std::nullopt;
        const auto wanted = card.dedicated_mib <= small_card_mib ? render_size::p900 :
            card.dedicated_mib <= medium_card_mib ? render_size::p1080 : render_size::full;
        constexpr std::array<int, render_sizes.size()> heights{2160, 1080, 900, 720};
        const auto target = heights[static_cast<unsigned>(wanted)];
        std::optional<render_size> best;
        for (unsigned index = 0; index < render_sizes.size(); ++index)
        {
            // Never pick a size the package marks experimental: the player can still choose one.
            if (!support.sizes[index] || support.experimental[index]) continue;
            const auto distance = std::abs(heights[index] - target);
            if (!best) { best = static_cast<render_size>(index); continue; }
            const auto current = heights[static_cast<unsigned>(*best)];
            const auto best_distance = std::abs(current - target);
            if (distance < best_distance || (distance == best_distance && heights[index] > current))
                best = static_cast<render_size>(index);
        }
        return best.value_or(render_size::full);
    }

    std::optional<render_size> first_render_size(const std::optional<std::string>& saved, const render_support& support,
        const bool requires_carry, const utils::gpu::detection& card)
    {
        if ((saved && parse_render_size(*saved)) || !support.recognized() || requires_carry ||
            std::ranges::count(support.sizes, true) < 2) return std::nullopt;
        return automatic_render_size(card, support);
    }

    std::optional<shadow_setting> parse_shadow_setting(const std::string_view value)
    {
        const auto found = std::ranges::find(shadow_settings, value);
        if (found == shadow_settings.end()) return std::nullopt;
        return static_cast<shadow_setting>(found - shadow_settings.begin());
    }

    shadow_choice resolve_shadows(const shadow_setting setting, const utils::gpu::detection& card)
    {
        shadow_choice choice;
        if (setting != shadow_setting::automatic)
        {
            choice.on = setting == shadow_setting::on;
            choice.reason = choice.on ? "launcher setting: on" : "launcher setting: off";
            return choice;
        }
        if (!card.found)
        {
            choice.reason = utils::gpu::printable("launcher auto: graphics card not detected (" + card.error + ")",
                max_shadow_reason);
            return choice;
        }
        choice.on = card.dedicated_mib <= small_card_mib;
        choice.reason = utils::gpu::printable("launcher auto: " + card.name + ", " + std::to_string(card.dedicated_mib) +
            " MB", max_shadow_reason);
        return choice;
    }

    std::vector<std::pair<std::wstring, std::wstring>> shadow_environment(const shadow_choice& choice)
    {
        return {{L"KYTY_SHADOW_SCALE", choice.on ? L"2" : L"0"},
            {L"KYTY_SHADOW_SCALE_REASON", utils::string::convert(utils::gpu::printable(choice.reason, max_shadow_reason))}};
    }

    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name)
    {
        return {L"BB_USER_NAME", name.empty() ? L"Player" : utils::string::convert(name)};
    }

    std::pair<std::wstring, std::wstring> fullscreen_environment(const bool fullscreen)
    {
        return {L"ANYPS5_FULLSCREEN", fullscreen ? L"1" : L"0"};
    }

    namespace
    {
        namespace paths = show23::input_paths;

        std::string field(const rapidjson::Value& value, const char* name)
        {
            const auto item = value.FindMember(name);
            if (item == value.MemberEnd() || !item->value.IsString()) return {};
            return {item->value.GetString(), item->value.GetStringLength()};
        }

        std::optional<fs::path> child(const fs::path& root, const std::string_view relative, std::size_t maximum = 240)
        {
            if (!versions::safe_relative(relative, maximum)) return {};
            return paths::relative_child(root, utils::string::utf8_to_path(std::string(relative)));
        }
    }

    std::optional<std::vector<std::string>> read_metadata_acceptances(const fs::path& run)
    {
        const auto bytes = versions::read_record(run / "preview26.json", 1024 * 1024);
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(bytes.data(), bytes.size());
        if (!doc.IsObject() || !doc.HasMember("inputs") || !doc["inputs"].IsObject()) return std::nullopt;
        const auto& inputs = doc["inputs"];
        const auto metadata = inputs.FindMember("dump_metadata");
        std::vector<std::string> lines;
        if (metadata == inputs.MemberEnd()) return lines;
        if (!metadata->value.IsObject()) return std::nullopt;

        std::map<std::string_view, std::string> ordered;
        const auto& entries = metadata->value;
        for (auto entry = entries.MemberBegin(); entry != entries.MemberEnd(); ++entry)
        {
            const std::string_view path{entry->name.GetString(), entry->name.GetStringLength()};
            const auto& item = entry->value;
            if (!versions::safe_relative(path) || !item.IsObject()) return std::nullopt;
            const auto hash = field(item, "sha256");
            auto acceptance = field(item, "acceptance");
            if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdefABCDEF") != hash.npos ||
                acceptance.empty() || acceptance.find_first_of("\r\n\0", 0, 3) != acceptance.npos ||
                !ordered.try_emplace(path, std::move(acceptance)).second) return std::nullopt;
        }
        lines.reserve(ordered.size());
        for (auto& entry : ordered) lines.push_back(std::move(entry.second));
        return lines;
    }

    package read_package(const fs::path& root)
    {
        package result;
        const auto folder = paths::inspect(root);
        result.error = "Choose the extracted Show 26 package folder.";
        if (!folder.directory || folder.error != paths::path_error::none) return result;
        result.root = folder.path;
        const auto text = versions::read_record(result.root / "show26-package.json");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag>(text.data(), text.size());
        if (!doc.IsObject()) return result;
        const auto format = doc.FindMember("format");
        const auto version = field(doc, "version");
        if (format == doc.MemberEnd() || !format->value.IsInt() || format->value.GetInt() != 1 ||
            !versions::valid_version(version)) return result;

        const auto python = child(result.root, field(doc, "python"));
        const auto prepare = child(result.root, field(doc, "prepare"));
        const auto play = child(result.root, field(doc, "play"));
        const auto sums = child(result.root, field(doc, "sums"));
        if (!python || !paths::inspect(*python).present)
        {
            result.error = "Python 3.12 or later is required. Choose a Show 26 package with its bundled Python.";
            return result;
        }
        result.error = "The Show 26 package manifest is incomplete or invalid.";
        const auto carry = doc.FindMember("carry_over");
        if (carry != doc.MemberEnd() && (!carry->value.IsUint() || carry->value.GetUint() != 1)) return result;
        if (python->filename() != L"python.exe" || !prepare || prepare->filename() != L"prepare26.py" ||
            !play || play->filename() != L"play26.py" || !sums || sums->filename() != L"SHA256SUMS.txt") return result;

        const auto index = paths::inspect(result.root / "set.json", true);
        const bool multipart = index.present && !index.directory && index.error == paths::path_error::none;
        result.error = "The Show 26 package checksum list is missing or unreadable.";
        std::string checksums, fingerprint;
        if (multipart)
        {
            const auto file = paths::inspect(*sums, false, true);
            if (file.error != paths::path_error::none || file.directory || file.links != 1 ||
                !file.length || file.length > max_inventory_bytes) return result;
            utils::cryptography::sha256::stream hash;
            hash.update(text.data(), text.size());
            std::array<char, 64 * 1024> bytes;
            for (std::uint64_t offset = 0; offset < file.length;)
            {
                const auto count = static_cast<std::size_t>((std::min<std::uint64_t>)(bytes.size(), file.length - offset));
                if (!paths::read_at(file.pins.back().get(), offset, std::span(bytes).first(count))) return result;
                hash.update(bytes.data(), count);
                offset += count;
            }
            fingerprint = hash.finish_hex();
        }
        else
        {
            checksums = versions::read_record(*sums, max_inventory_bytes);
            if (checksums.empty()) return result;
            fingerprint = versions::sha256(text + checksums);
        }
        return {result.root, *python, *prepare, *play, *sums, version, std::move(fingerprint),
            std::move(checksums), {}, carry != doc.MemberEnd(), multipart};
    }

    std::string verify_package(const package& runtime,
        const std::initializer_list<fs::path> additional_files)
    {
        if (!runtime.error.empty()) return runtime.error;
        constexpr auto malformed = "The Show 26 package checksum list is invalid.";
        std::set<std::string> checked;
        std::istringstream legacy(runtime.checksums);
        const auto sums = runtime.multipart ? paths::inspect(runtime.sums, false, true) : paths::location{};
        std::ifstream managed;
        utils::cryptography::sha256::stream combined;
        if (runtime.multipart)
        {
            if (sums.error != paths::path_error::none || sums.directory || sums.links != 1 ||
                sums.length > max_inventory_bytes) return malformed;
            managed.open(paths::extended(sums.path), std::ios::binary);
            if (!managed) return malformed;
            const auto descriptor = versions::read_record(runtime.root / "show26-package.json");
            combined.update(descriptor.data(), descriptor.size());
        }
        std::istream& lines = runtime.multipart ? static_cast<std::istream&>(managed) : legacy;
        std::string previous;
        for (std::string line; std::getline(lines, line);)
        {
            if (!runtime.multipart && line.ends_with('\r')) line.pop_back();
            if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*')) return malformed;
            const auto digest = utils::string::to_lower(line.substr(0, 64));
            if (digest.find_first_not_of("0123456789abcdef") != std::string::npos) return malformed;
            const auto relative = line.substr(66);
            if (runtime.multipart)
            {
                if (lines.eof() || line[65] != ' ' || !line.starts_with(digest) || relative <= previous ||
                    relative == "set.json" || relative == "SHA256SUMS.txt") return malformed;
                line += '\n';
                combined.update(line.data(), line.size());
                previous = relative;
            }
            const auto target = child(runtime.root, relative, runtime.multipart ? 32760 : 240);
            if (!target || !checked.insert(utils::string::to_lower(relative)).second) return malformed;
            const auto file = paths::inspect(*target, false, true);
            if (file.links != 1 || paths::sha256(file) != digest)
                return "Show 26 package file is missing or changed: " + relative;
        }
        const auto listed = [&](const fs::path& file)
        {
            return checked.contains(utils::string::to_lower(utils::string::convert(file.lexically_relative(runtime.root).generic_wstring())));
        };
        if (!listed(runtime.python) || !listed(runtime.prepare) || !listed(runtime.play) ||
            !std::ranges::all_of(additional_files, listed))
            return "The Show 26 package checksum list omits a required file.";
        if (runtime.multipart)
        {
            if (!lines.eof() || combined.finish_hex() != runtime.fingerprint || !checked.contains("show26-package.json"))
                return malformed;
            std::error_code error;
            for (fs::recursive_directory_iterator it(paths::extended(runtime.root), error), end;
                !error && it != end; it.increment(error))
            {
                const auto attrs = GetFileAttributesW(it->path().c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                    return "The Show 26 set contains a redirected file or folder.";
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) continue;
                const auto name = utils::string::convert(it->path().lexically_relative(
                    paths::extended(runtime.root)).generic_wstring());
                if (name != "set.json" && name != "SHA256SUMS.txt" && !checked.contains(utils::string::to_lower(name)))
                    return "The Show 26 set contains an unexpected file: " + name;
            }
            if (error) return "Could not verify the files in the Show 26 set.";
        }
        return {};
    }
}
