dependencies = {
    basePath = "./deps"
}

function dependencies.load()
    dir = path.join(dependencies.basePath, "premake/*.lua")
    deps = os.matchfiles(dir)

    for i, dep in pairs(deps) do
        dep = dep:gsub(".lua", "")
        require(dep)
    end
end

function dependencies.imports()
    for i, proj in pairs(dependencies) do
        if type(i) == 'number' then
            proj.import()
        end
    end
end

function dependencies.projects()
    for i, proj in pairs(dependencies) do
        if type(i) == 'number' then
            proj.project()
        end
    end
end

newoption {
    trigger = "copy-to",
    description = "Optional, copy the EXE to a custom folder after build, define the path here if wanted.",
    value = "PATH"
}


newoption {
    trigger = "update-fixture",
    description = "Enable the isolated loopback update fixture."
}

newoption {
    trigger = "test-hooks",
    description = "Rehearsal-only test hooks (--test-env in test instances). Never for a release package."
}

newoption {
    trigger = "hide-show24-tile",
    description = "List the MLB The Show 24 tile only in test instances (by default every build lists it)."
}

newoption {
    trigger = "hide-show20-tile",
    description = "List the MLB The Show 20 tile only in test instances (by default every build lists it)."
}

for _, year in ipairs({"21", "22"}) do
    newoption {
        trigger = "hide-show" .. year .. "-tile",
        description = "List the MLB The Show " .. year .. " tile only in test instances (by default every build lists it)."
    }
end

newoption {
    trigger = "hide-show24intl-tile",
    description = "List the International Classic tile only in test instances (by default every build lists it)."
}

newoption {
    trigger = "outside-games",
    description = "List outside games (docs/outside-games.md). Off: only a fixture build's test instances have them."
}

newoption {
    trigger = "outside-all",
    description = "With --outside-games: also the ones whose authors aren't ready for players yet. Only for private test builds."
}

local function offline_tile_options()
    if _OPTIONS["outside-games"] then defines {"LAUNCHER_OUTSIDE_GAMES"} end
    if _OPTIONS["outside-all"] then defines {"LAUNCHER_OUTSIDE_ALL"} end
    if _OPTIONS["hide-show21-tile"] then defines {"LAUNCHER_HIDE_SHOW21_TILE"} end
    if _OPTIONS["hide-show22-tile"] then defines {"LAUNCHER_HIDE_SHOW22_TILE"} end
    if _OPTIONS["hide-show24intl-tile"] then defines {"LAUNCHER_HIDE_SHOW24INTL_TILE"} end
end

if _OPTIONS["update-fixture"] then
    assert(os.getenv("LAUNCHER_BUILD_UPDATE_FIXTURE") == "1", "Explicit fixture build approval is required.")
end
if _OPTIONS["test-hooks"] then
    assert(os.getenv("LAUNCHER_BUILD_TEST_HOOKS") == "1", "Explicit test-hooks build approval is required.")
end

local function git_value(command)
    if not (os.isdir(".git") or os.isfile(".git")) then return "" end
    local process = assert(io.popen("git " .. command .. " 2>nul", "r"))
    local value = process:read("*a"):gsub("%s+$", "")
    process:close()
    return value
end

local function version_info()
    local tag = git_value("describe --tags --abbrev=0 --match v[0-9]*")
    local describe = git_value("describe --tags --dirty --always --match v[0-9]*")
    local release = os.getenv("LAUNCHER_PACKAGE_VERSION")
    if release and release ~= "" then
        local stable = release:match("^%d+%.%d+%.%d+$")
        local beta = release:match("^%d+%.%d+%.%d+%-beta%.%d+$")
        assert(stable or beta, "LAUNCHER_PACKAGE_VERSION must be a stable or numbered Beta tag.")
        tag, describe = "v" .. release, "v" .. release
    end
    local major, minor, patch = tag:match("^v(%d+)%.(%d+)%.(%d+)")
    local core = table.concat({major or "0", minor or "1", patch or "0"}, ".")
    local revision = tonumber(git_value("rev-list --count HEAD")) or 0
    return tag, describe == "" and core .. "-dev" or describe, core, math.min(revision, 65535)
end

local function write_changed(pathname, content)
    if io.readfile(pathname) == content then return end
    local file = assert(io.open(pathname, "wb"))
    file:write(content)
    file:close()
end

newaction {
    trigger = "version",
    description = "Print this source tree's version.",
    execute = function()
        local _, describe = version_info()
        print(describe)
    end
}

newaction {
    trigger = "generate-buildinfo",
    description = "Generate version headers for the launcher and the Windows resource.",
    execute = function()
        local tag, describe, core, revision = version_info()
        local rc = core:gsub("%.", ",")
        os.mkdir("build/src")
        local header = string.format([[#pragma once
#define GIT_DESCRIBE %q
#define GIT_TAG %q
#define VERSION_PRODUCT_RC %s
#define VERSION_PRODUCT %q
#define VERSION_RELEASE %q
#define VERSION_FILE_RC %s,%d
#define VERSION_FILE %q
#define VERSION GIT_DESCRIBE
#define SHORTVERSION VERSION_PRODUCT
]], describe, tag, rc, core, tag:match("^v(.+)$") or core, rc, revision, core .. "." .. revision)
        write_changed("build/src/version.h", header)
        write_changed("build/src/version.hpp", '#pragma once\n#include "version.h"\n')
    end
}

dependencies.load()

workspace "show-pc"
startproject "show-pc"
location "./build"
objdir "%{wks.location}/obj"
targetdir "%{wks.location}/bin/%{cfg.platform}/%{cfg.buildcfg}"

configurations {"Debug", "Release"}

language "C++"
cppdialect "C++20"

buildoptions {"/utf-8"}

architecture "x86_64"
platforms "x64"

systemversion "latest"
symbols "On"
staticruntime "On"
editandcontinue "Off"
warnings "Extra"
characterset "ASCII"

if os.getenv("CI") then
    defines {"CI_BUILD"}
end

flags {"NoIncrementalLink", "NoMinimalRebuild", "MultiProcessorCompile", "No64BitChecks"}

filter "platforms:x64"
    defines {"_WINDOWS", "WIN32"}
filter {}

filter "configurations:Release"
    optimize "Full"
    buildoptions {"/GL"}
    linkoptions {"/IGNORE:4702", "/LTCG"}
    defines {"NDEBUG"}
    flags {"FatalCompileWarnings"}
    buildoptions {"/utf-8"}
filter {}

filter "configurations:Debug"
    optimize "Debug"
    defines {"DEBUG", "_DEBUG", "_ITERATOR_DEBUG_LEVEL=0"}
filter {}

project "common"
if _OPTIONS["update-fixture"] then defines {"LAUNCHER_UPDATE_FIXTURE"} end
kind "StaticLib"
language "C++"

buildoptions {"/guard:cf"}

files {"./src/common/**.hpp", "./src/common/**.cpp"}

includedirs {"./src/common", "%{prj.location}/src"}

resincludedirs {"$(ProjectDir)src"}

dependencies.imports()

project "show-pc"
if _OPTIONS["update-fixture"] then defines {"LAUNCHER_UPDATE_FIXTURE"} end
if _OPTIONS["test-hooks"] then defines {"LAUNCHER_BUILD_TEST_HOOKS"} end
if _OPTIONS["hide-show24-tile"] then defines {"LAUNCHER_HIDE_SHOW24_TILE"} end
if _OPTIONS["hide-show20-tile"] then defines {"LAUNCHER_HIDE_SHOW20_TILE"} end
offline_tile_options()
kind "WindowedApp"
language "C++"

targetname "show-pc"

pchheader "std_include.hpp"
pchsource "src/launcher/std_include.cpp"

-- /DEPENDENTLOADFLAG:0x800 = LOAD_LIBRARY_SEARCH_SYSTEM32 for all delay-loaded DLLs.
linkoptions {"/IGNORE:4254", "/DYNAMICBASE", "/HIGHENTROPYVA", "/GUARD:CF", "/CETCOMPAT", "/LARGEADDRESSAWARE", "/PDBCompress", "/DEPENDENTLOADFLAG:0x800"}
buildoptions {"/guard:cf"}

files {"./src/launcher/**.rc", "./src/launcher/**.hpp", "./src/launcher/**.cpp", "./src/launcher/**.manifest", "./src/launcher/resource/**.ico"}

includedirs {"./src/launcher", "./src/common", "%{prj.location}/src"}

resincludedirs {"$(ProjectDir)src"}

links {"common"}

prebuildcommands { 'pushd "%{_MAIN_SCRIPT_DIR}"', '"' .. _PREMAKE_COMMAND .. '" generate-buildinfo', "popd" }

if _OPTIONS["copy-to"] then
    postbuildcommands {"copy /y \"$(TargetPath)\" \"" .. _OPTIONS["copy-to"] .. "\""}
end

filter "files:src/launcher/versioned_start.cpp"
    flags {"NoPCH"}
filter "files:src/launcher/games/own_cover.cpp"
    flags {"NoPCH"}
filter "files:src/launcher/updater/versioned_update_files.cpp"
    flags {"NoPCH"}
filter {}

dependencies.imports()
-- CEF is initialized with no_sandbox and never uses the static sandbox.
removelinks {"cef_sandbox"}


project "show-pc-bootstrap"
if _OPTIONS["update-fixture"] then defines {"LAUNCHER_UPDATE_FIXTURE"} end
kind "WindowedApp"
language "C++"
targetname "show-pc-bootstrap"
defines {"NOMINMAX", "UNICODE", "_UNICODE"}
includedirs {"./src/common", "./src/launcher", "%{prj.location}/src"}
resincludedirs {"$(ProjectDir)src"}
files {"./src/bootstrap/**.hpp", "./src/bootstrap/**.cpp", "./src/common/versions/**.hpp",
       "./src/common/versions/**.cpp", "./src/common/utils/named_mutex.cpp",
       "./src/common/utils/wine_mount.cpp",
       "./src/launcher/resource/resource.rc", "./src/launcher/resource/app.manifest",
       "./src/launcher/resource/icon.ico"}
links {"user32", "shell32", "comctl32", "bcrypt"}
prebuildcommands { 'pushd "%{_MAIN_SCRIPT_DIR}"', '"' .. _PREMAKE_COMMAND .. '" generate-buildinfo', "popd" }
linkoptions {"/DYNAMICBASE", "/NXCOMPAT", "/HIGHENTROPYVA", "/GUARD:CF", "/CETCOMPAT"}
buildoptions {"/guard:cf"}
filter "configurations:Release"
    optimize "Size"
    flags {"LinkTimeOptimization"}
filter {}

-- Native unit tests are independent of the browser and exercise synthetic fixtures.
project "show-pc-tests"
offline_tile_options()
dependson {"show-pc-bootstrap"}
if _OPTIONS["update-fixture"] then defines {"LAUNCHER_UPDATE_FIXTURE"} end
if _OPTIONS["test-hooks"] then defines {"LAUNCHER_BUILD_TEST_HOOKS"} end
kind "ConsoleApp"
language "C++"
files {"./src/tests/**.hpp", "./src/tests/**.cpp", "./src/bootstrap/process.cpp", "./src/launcher/versioned_start.cpp", "./src/launcher/cef/tray_icon.cpp",
       "./src/launcher/games/show23.cpp", "./src/launcher/games/dry_run.cpp", "./src/launcher/games/fixture.cpp",
       "./src/launcher/games/show24.cpp", "./src/launcher/games/show24/show24.cpp", "./src/launcher/games/show24/online.cpp", "./src/launcher/games/show24/faces.cpp", "./src/launcher/test_hooks/test_env.cpp", "./src/launcher/games/show26.cpp", "./src/launcher/games/start_over.cpp",
       "./src/launcher/games/show26_card_progress.cpp", "./src/launcher/games/show26_prepare_progress.cpp",
       "./src/launcher/games/show26_install.cpp", "./src/launcher/games/own_cover.cpp",
       "./src/launcher/games/show26_progress.cpp", "./src/launcher/games/show26_careers.cpp", "./src/launcher/games/show26_cache.cpp", "./src/launcher/games/save_quiet.cpp",
       "./src/launcher/games/show21.cpp", "./src/launcher/games/show22.cpp",
       "./src/launcher/games/show24/edition.cpp", "./src/launcher/games/show24/originals.cpp",
       "./src/launcher/games/show20.cpp", "./src/launcher/games/show20/show20.cpp",
       "./src/launcher/commands/game_status.cpp",
       "./src/launcher/updater/versioned_update_files.cpp", "./src/launcher/updater/release_channel.cpp",
       "./src/launcher/updater/release_resolver.cpp", "./src/launcher/updater/release_index.cpp", "./src/launcher/updater/seen_sequences.cpp",
       "./src/launcher/outside/list.cpp", "./src/launcher/outside/package.cpp", "./src/launcher/outside/ps3_copy.cpp", "./src/launcher/outside/ps3_image.cpp", "./src/launcher/outside/launch.cpp", "./src/launcher/outside/local_server.cpp", "./src/launcher/outside/machine.cpp",
       "./src/launcher/updater/part_manifest.cpp",
       "./src/launcher/updater/set_manifest.cpp", "./src/launcher/updater/show26_packages.cpp",
       "./src/launcher/updater/show26_sets.cpp", "./src/launcher/updater/update_notice.cpp",
       "./src/launcher/updater/runtime_archive.cpp", "./src/launcher/tools/archive.cpp",
       "./src/launcher/tools/checked_download.cpp", "./src/launcher/updater/downloaded_zip.cpp", "./src/launcher/updater/test_kit.cpp",
       "./src/launcher/commands/portable_data.cpp", "./src/launcher/commands/folder_actions.cpp",
       "./src/launcher/support/redact.cpp", "./src/launcher/support/report_rules.cpp",
       "./src/launcher/support/log_bundle.cpp",
       "./src/launcher/show23/sfo.cpp", "./src/launcher/show23/package_header.cpp",
       "./src/launcher/show23/input_paths.cpp", "./src/launcher/show23/input_checks.cpp",
       "./src/launcher/show23/setup.cpp", "./src/launcher/show23/setup_verification.cpp",
       "./src/launcher/show23/game_record.cpp", "./src/launcher/show23/setup_run.cpp",
       "./src/launcher/show23/unpacker.cpp", "./src/launcher/show23/child_process.cpp",
       "./src/launcher/show23/play_session.cpp", "./src/launcher/show23/resolution.cpp", "./src/launcher/show23/player_name.cpp", "./src/launcher/show23/shortcuts.cpp", "./src/launcher/show23/card_import.cpp", "./src/launcher/updater/part_store.cpp",
       "./src/launcher/show23/profile_settings.cpp",
       "./src/launcher/updater/bundled_runtime.cpp", "./src/launcher/updater/bundle_choice.cpp",
       "./src/launcher/games/show23/fingerprint.cpp", "./src/launcher/mods/pack_order.cpp", "./src/launcher/mods/game_mods.cpp",
       "./src/launcher/mods/roster_saves.cpp", "./src/launcher/mods/korean_pack.cpp",
       "./src/launcher/pvp/lobby.cpp", "./src/launcher/pvp/match_code.cpp", "./src/launcher/pvp/versus_result.cpp",
       "./src/launcher/migration/import.cpp"}
includedirs {"./src/common", "./src/tests", "./src/launcher", "%{prj.location}/src", path.join(dependencies.basePath, "rapidjson/include")}
defines {"RAPIDJSON_HAS_STDSTRING", "NOMINMAX"}
links {"common"}
curl.import()
libtomcrypt.import()
libtommath.import()
miniz.import()

if _OPTIONS["update-fixture"] then
    project "dummy-engine"
    kind "ConsoleApp"
    language "C"
    cdialect "C17"
    files {"tools/dev/native/dummy-engine.c"}
    links {"user32"}
end

if _ACTION == "vs2022" then
    group "Dependencies"
    dependencies.projects()
end
