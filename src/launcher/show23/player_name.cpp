#include "std_include.hpp"
#include "player_name.hpp"

#include <utils/properties.hpp>
#include <utils/property_keys.hpp>

#include <Windows.h>
#include <Lmcons.h>

#pragma comment(lib, "advapi32.lib")

namespace show23
{
    namespace
    {
        bool ascii_letter(wchar_t ch)
        {
            return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
        }

        bool allowed(wchar_t ch)
        {
            return ascii_letter(ch) || (ch >= L'0' && ch <= L'9') || ch == L'-' || ch == L'_';
        }

        std::string_view trimmed(std::string_view name)
        {
            const auto first = name.find_first_not_of(' ');
            if (first == name.npos) return {};
            return name.substr(first, name.find_last_not_of(' ') - first + 1);
        }
    }

    std::optional<std::string> normalize_player_name(std::string_view name)
    {
        name = trimmed(name);
        if (name.size() < 3 || name.size() > 16 || !ascii_letter(name.front()) ||
            !std::ranges::all_of(name, allowed)) return std::nullopt;
        return std::string(name);
    }

    std::optional<std::string> repair_player_name(std::string_view name)
    {
        name = trimmed(name);
        const auto first = std::ranges::find_if(name, ascii_letter);
        if (first == name.end()) return std::nullopt;
        std::string result(first, name.end());
        std::ranges::replace(result, ' ', '_');
        return normalize_player_name(result);
    }

    std::string suggest_player_name(std::wstring_view account)
    {
        const auto first = account.find_first_not_of(L' ');
        account = first == account.npos ? std::wstring_view{} : account.substr(first, account.find_last_not_of(L' ') - first + 1);
        std::string result;
        for (const auto ch : account)
        {
            if (ch == L' ') { if (!result.empty() && result.back() != '_') result += '_'; continue; }
            if (!allowed(ch) || (result.empty() && !ascii_letter(ch))) continue;
            result += static_cast<char>(ch);
            if (result.size() == 16) break;
        }
        return normalize_player_name(result).value_or("Player");
    }

    std::string windows_player_name()
    {
        wchar_t account[UNLEN + 1]{};
        DWORD size = UNLEN + 1;
        return GetUserNameW(account, &size) && size ? suggest_player_name({account, size - 1}) : "Player";
    }

    saved_player_name resolve_player_name(std::string_view name)
    {
        if (const auto valid = normalize_player_name(name)) return {*valid, {}};
        if (trimmed(name).empty()) return {};
        const auto repaired = repair_player_name(name);
        return {repaired ? *repaired : windows_player_name(), std::string(name)};
    }

    saved_player_name load_player_name(const property_load& load, const property_store& store)
    {
        auto resolved = resolve_player_name(load(property_keys::PLAYER_NAME).value_or(""));
        if (resolved.name.empty()) return resolved;
        if (resolved.replaced.empty())
        {
            resolved.replaced = load(property_keys::PLAYER_NAME_REPLACED).value_or("");
            return resolved;
        }
        store(property_keys::PLAYER_NAME_REPLACED, resolved.replaced);
        if (load(property_keys::PLAYER_NAME_REPLACED) != resolved.replaced) return {};
        store(property_keys::PLAYER_NAME, resolved.name);
        if (load(property_keys::PLAYER_NAME) != resolved.name) return {};
        return resolved;
    }

    saved_player_name load_player_name()
    {
        const auto lock = utils::properties::lock();
        return load_player_name(utils::properties::load, utils::properties::store);
    }

    bool store_player_name(const std::string& name)
    {
        const auto lock = utils::properties::lock();
        utils::properties::store(property_keys::PLAYER_NAME, name);
        const auto stored = utils::properties::load(property_keys::PLAYER_NAME) == name;
        if (stored) utils::properties::store(property_keys::PLAYER_NAME_REPLACED, "");
        return stored;
    }
}
