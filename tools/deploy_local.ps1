param(
    [Parameter(Mandatory = $true)]
    [string]$GameDir,

    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$DllPath = Join-Path $RepoRoot "build\$Config\SvenDivision.dll"
$AssetsSrc = Join-Path $RepoRoot "assets\svencoop\svendivision"

if (-not (Test-Path $DllPath)) {
    throw "DLL not found: $DllPath. Build the project first."
}
if (-not (Test-Path (Join-Path $GameDir "svencoop"))) {
    throw "Invalid Sven Co-op root directory (missing 'svencoop' folder): $GameDir"
}

$PluginsDst = Join-Path $GameDir "svencoop\metahook\plugins"
$AssetsDst = Join-Path $GameDir "svencoop\svendivision"
$OldAssetsDst = Join-Path $GameDir "svencoop\metahook\svendivision"

New-Item -ItemType Directory -Force -Path $PluginsDst | Out-Null
New-Item -ItemType Directory -Force -Path $AssetsDst | Out-Null

# Always sync UI assets first (supports live sdiv_reload_ui even while game is running)
Copy-Item -Force -Recurse (Join-Path $AssetsSrc "*") $AssetsDst
Write-Host "[OK] Deployed UI assets       -> $AssetsDst" -ForegroundColor Green

try {
    Copy-Item -Force $DllPath (Join-Path $PluginsDst "SvenDivision.dll")
    Write-Host "[OK] Deployed SvenDivision.dll -> $PluginsDst" -ForegroundColor Green
} catch [System.IO.IOException] {
    Write-Host "[LOCKED] SvenDivision.dll is currently loaded by svencoop.exe. Close the game and re-run deploy." -ForegroundColor Red
    exit 2
}

if (Test-Path $OldAssetsDst) {
    Remove-Item -Force -Recurse $OldAssetsDst
    Write-Host "[CLEAN] Removed legacy folder -> $OldAssetsDst" -ForegroundColor DarkYellow
}
Write-Host ""
Write-Host "Make sure 'SvenDivision.dll' is listed in:" -ForegroundColor Yellow
Write-Host "  $(Join-Path $GameDir 'svencoop\metahook\configs\plugins.lst')"
Write-Host "Recommended order: after Renderer.dll, before CaptionMod.dll (if installed)."
