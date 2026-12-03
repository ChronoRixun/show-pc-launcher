#include "std_include.hpp"
#include "show26.hpp"
#include "show23/input_paths.hpp"

#include <set>
#include <sstream>

#include <utils/string.hpp>
#include <versions/records.hpp>

namespace show26
{
    std::pair<std::wstring, std::wstring> player_name_environment(const std::string& name)
    {
        return {L"BB_USER_NAME", name.empty() ? L"Player" : utils::string::convert(name)};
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

        std::optional<fs::path> child(const fs::path& root, const std::string_view relative)
        {
            if (!versions::safe_relative(relative)) return {};
            return paths::relative_child(root, utils::string::utf8_to_path(std::string(relative)));
        }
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

        const auto checksums = versions::read_record(*sums, 2 * 1024 * 1024);
        if (checksums.empty())
        {
            result.error = "The Show 26 package checksum list is missing or unreadable.";
            return result;
        }
        return {result.root, *python, *prepare, *play, *sums, version, versions::sha256(text + checksums), checksums, {},
                carry != doc.MemberEnd()};
    }

    std::string verify_package(const package& runtime,
        const std::initializer_list<fs::path> additional_files)
    {
        if (!runtime.error.empty()) return runtime.error;
        constexpr auto malformed = "The Show 26 package checksum list is invalid.";
        std::set<std::string> checked;
        std::istringstream lines(runtime.checksums);
        for (std::string line; std::getline(lines, line);)
        {
            if (line.ends_with('\r')) line.pop_back();
            if (line.size() < 67 || line[64] != ' ' || (line[65] != ' ' && line[65] != '*')) return malformed;
            const auto digest = utils::string::to_lower(line.substr(0, 64));
            if (digest.find_first_not_of("0123456789abcdef") != std::string::npos) return malformed;
            const auto relative = line.substr(66);
            const auto target = child(runtime.root, relative);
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
        return {};
    }
}
