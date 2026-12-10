#include "std_include.hpp"
#include "pack_order.hpp"
#include "updater/part_store.hpp"

#include <utils/io.hpp>
#include <utils/string.hpp>

#include <Windows.h>

namespace pack_order
{
    namespace
    {
        bool same(const std::string& a, const std::string& b)
        {
            return utils::string::to_lower(a) == utils::string::to_lower(b);
        }

        bool has_pack_manifest(const std::filesystem::path& folder)
        {
            const auto file = folder / L"pack.json";
            const auto attributes = GetFileAttributesW(file.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
        }
    }

    bool is_builtin(const std::string_view name)
    {
        return name.size() == builtin_faces.size() &&
            utils::string::to_lower(std::string(name)) == builtin_faces;
    }

    std::vector<entry> parse(std::string text)
    {
        std::vector<entry> entries;
        if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
        for (auto line : utils::string::split(text, '\n'))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            if (line.size() < 2 || (line.front() != '+' && line.front() != '-')) continue;
            const auto name = line.substr(1);
            std::erase_if(entries, [&](const entry& e) { return same(e.name, name); });
            entries.push_back({name, line.front() == '+'});
        }
        return entries;
    }

    std::vector<std::string> folders(const std::filesystem::path& mods)
    {
        std::vector<std::string> names;
        std::error_code error;
        for (const auto& item : std::filesystem::directory_iterator(mods, error))
        {
            const auto name = utils::string::path_to_utf8(item.path().filename());
            if (item.is_directory(error) && parts::ordinary_path(item.path()) && !name.empty() && name.front() != '.' &&
                has_pack_manifest(item.path()))
                names.push_back(name);
        }
        std::ranges::sort(names, [](const auto& a, const auto& b)
        {
            return utils::string::to_lower(a) < utils::string::to_lower(b);
        });
        return names;
    }

    std::vector<entry> reconcile(std::vector<entry> entries, const std::vector<std::string>& present, bool& changed)
    {
        const auto before = entries.size();
        std::erase_if(entries, [&](const entry& e)
        {
            return std::ranges::none_of(present, [&](const auto& name) { return same(name, e.name); });
        });
        changed = entries.size() != before;
        for (const auto& name : present)
        {
            if (std::ranges::none_of(entries, [&](const auto& e) { return same(e.name, name); }))
            {
                entries.push_back({name, true});
                changed = true;
            }
        }
        const auto builtin = std::ranges::find_if(entries, [](const entry& e) { return is_builtin(e.name); });
        if (builtin != entries.end() && builtin != entries.begin())
        {
            std::rotate(entries.begin(), builtin, builtin + 1);
            changed = true;
        }
        return entries;
    }

    std::vector<entry> current(const std::filesystem::path& mods)
    {
        std::string text;
        const auto file = mods / L"load-order.txt";
        if (!parts::ordinary_path(file) || !utils::io::read_file(file, &text)) text.clear();
        bool changed{};
        return reconcile(parse(std::move(text)), folders(mods), changed);
    }
}
