#pragma once

#include "updater/downloaded_zip.hpp"

#include <rapidjson/document.h>
#include <utils/string.hpp>
#include <utils/test_instance.hpp>

namespace commands::downloaded_zip_commands
{
    inline std::vector<downloaded_zip::fs::path> selection(const rapidjson::Value& request)
    {
        std::vector<downloaded_zip::fs::path> files;
        if (!request.IsObject()) return files;
        const auto item = request.FindMember("downloadFiles");
        if (item == request.MemberEnd() || !item->value.IsArray()) return files;
        for (const auto& path : item->value.GetArray())
        {
            if (!path.IsString() || !path.GetStringLength()) return {};
            const std::string_view name(path.GetString(), path.GetStringLength());
            if (name.find('\0') != name.npos) return {};
            files.push_back(utils::string::utf8_to_path(std::string(name)));
        }
        return files;
    }

    inline bool manual(const rapidjson::Value& request)
    {
        return request.IsObject() && request.HasMember("downloadFiles");
    }

    inline void status(rapidjson::Value& response, rapidjson::Document::AllocatorType& allocator,
        std::span<const downloaded_zip::asset> assets, downloaded_zip::result failure = {}, bool release_page = true)
    {
        rapidjson::Value rows(rapidjson::kArrayType);
        for (const auto& asset : assets)
        {
            rapidjson::Value item(rapidjson::kObjectType);
            item.AddMember("name", rapidjson::Value(asset.name, allocator), allocator);
            item.AddMember("size", asset.size, allocator);
            rows.PushBack(item, allocator);
        }
        response.AddMember("downloadAssets", rows, allocator);
        response.AddMember("releasePage", release_page, allocator);
        const auto code = downloaded_zip::code(failure);
        if (!code.empty())
            response.AddMember("importError", rapidjson::Value(code.data(), static_cast<rapidjson::SizeType>(code.size()), allocator),
                allocator);
    }

    inline bool open_release(const std::string_view repo, const std::string_view tag)
    {
        if (tag.empty() || utils::test_instance::active()) return false;
        const auto url = utils::string::convert(std::format("https://github.com/{}/releases/tag/{}", repo, tag));
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
}
