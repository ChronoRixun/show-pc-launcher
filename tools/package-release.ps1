param(
    [string] $Version,
    [string] $MinLauncher,
    [string] $RuntimeVersion,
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
foreach ($name in $brand['ENTRY_EXE'], $brand['BOOTSTRAP_BUILD_EXE']) {
    $file = Get-Item -LiteralPath (Join-Path $bin $name)
    if ($file.VersionInfo.ProductVersion -cne $Version) {
        throw "Rebuild $name with LAUNCHER_PACKAGE_VERSION=$Version before packaging."
    }
}
$packageArgs = @('--version', $Version, '--engine', $EnginePackage,
                 '--server', $ServerFolder, '--out', $OutDir)
if ($MinLauncher) { $packageArgs += @('--min-launcher', $MinLauncher) }
if ($RuntimeVersion) { $packageArgs += @('--runtime-version', $RuntimeVersion) }
if ($ManualMode) { $packageArgs += @('--manual-mode', $ManualMode) }
if ($ServerLicense) { $packageArgs += @('--server-license', $ServerLicense) }
& python -B (Join-Path $PSScriptRoot 'package-versioned.py') @packageArgs
if ($LASTEXITCODE -ne 0) { throw 'Could not create the versioned release ZIP.' }
