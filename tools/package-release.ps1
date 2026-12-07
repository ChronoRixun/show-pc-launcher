param(
    [string] $Version,
    [string] $MinLauncher,
    [Parameter(Mandatory)] [string] $RuntimeVersion,
    [Parameter(Mandatory)] [string] $EnginePackage,
    [Parameter(Mandatory)] [string] $ServerFolder,
    [string] $ManualMode,
    [string] $ServerLicense,
    [string] $OutDir = ''
)

$ErrorActionPreference = 'Stop'
if (!$Version) { $Version = (Get-Content -LiteralPath "$PSScriptRoot/release-version.txt" -Raw).Trim() }
$repo = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $repo 'build\bin\x64\Release'
if (!$OutDir) { $OutDir = Join-Path $repo 'dist' }
$brand = @{}
foreach ($match in [regex]::Matches((Get-Content -LiteralPath (Join-Path $repo 'src/common/brand.hpp') -Raw), '(?m)^#define LAUNCHER_BRAND_(\w+) "([^"]*)"')) {
    $brand[$match.Groups[1].Value] = $match.Groups[2].Value
}
# A rehearsal build with test hooks carries this marker (src/launcher/test_hooks/test_env.cpp), as ASCII
# or UTF-16 text: never package it for release.
$testHooks = 'LAUNCHER_TEST_HOOKS_BUILD'
$latin1 = [Text.Encoding]::GetEncoding(28591)
foreach ($name in $brand['ENTRY_EXE'], $brand['BOOTSTRAP_BUILD_EXE']) {
    $image = $latin1.GetString([IO.File]::ReadAllBytes((Join-Path $bin $name)))
    $wide = $latin1.GetString([Text.Encoding]::Unicode.GetBytes($testHooks))
    if ($image.Contains($testHooks) -or $image.Contains($wide)) {
        throw "$name is a test-hooks (rehearsal) build and cannot be packaged for release."
    }
}
foreach ($name in $brand['ENTRY_EXE'], $brand['BOOTSTRAP_BUILD_EXE']) {
    $file = Get-Item -LiteralPath (Join-Path $bin $name)
    if ($file.VersionInfo.ProductVersion -cne $Version) {
        throw "Rebuild $name with LAUNCHER_PACKAGE_VERSION=$Version before packaging."
    }
}
$packageArgs = @('--version', $Version, '--engine', $EnginePackage,
                 '--server', $ServerFolder, '--out', $OutDir)
if ($MinLauncher) { $packageArgs += @('--min-launcher', $MinLauncher) }
$packageArgs += @('--runtime-version', $RuntimeVersion)
if ($ManualMode) { $packageArgs += @('--manual-mode', $ManualMode) }
if ($ServerLicense) { $packageArgs += @('--server-license', $ServerLicense) }
& python -B (Join-Path $PSScriptRoot 'package-versioned.py') @packageArgs
if ($LASTEXITCODE -ne 0) { throw 'Could not create the versioned release ZIP.' }
