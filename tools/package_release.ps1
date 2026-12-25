param(
    [string]$Version = "0.9.23",
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$DllPath = Join-Path $RepoRoot "build\$Config\SvenDivision.dll"
$AssetsSrc = Join-Path $RepoRoot "assets\svencoop\svendivision"
$DistDir = Join-Path $RepoRoot "dist"
$StageDir = Join-Path $DistDir "stage_v$Version"
$ZipPath = Join-Path $DistDir "ProjectSvenDivision-v$Version-win32.zip"

if (-not (Test-Path $DllPath)) {
    throw "DLL not found: $DllPath. Build the project first."
}

New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
if (Test-Path $StageDir) { Remove-Item -Force -Recurse $StageDir }
if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }

$PluginsDst = Join-Path $StageDir "svencoop\metahook\plugins"
$AssetsDst = Join-Path $StageDir "svencoop\svendivision"
New-Item -ItemType Directory -Force -Path $PluginsDst | Out-Null
New-Item -ItemType Directory -Force -Path $AssetsDst | Out-Null

Copy-Item -Force $DllPath (Join-Path $PluginsDst "SvenDivision.dll")
Copy-Item -Force -Recurse (Join-Path $AssetsSrc "*") $AssetsDst
if (Test-Path (Join-Path $RepoRoot "LICENSE")) { Copy-Item -Force (Join-Path $RepoRoot "LICENSE") (Join-Path $StageDir "LICENSE") }

# Remove any local runtime logs if accidentally present
Get-ChildItem -Path $AssetsDst -Recurse -Filter "*.log" -ErrorAction SilentlyContinue | Remove-Item -Force

$InstallNote = @"
====================================================================
  ProjectSvenDivision v$Version  (Sven Co-op MetaHookSv Client UI)
  The Division 2 Stylized Frosted Holographic HUD
====================================================================

[安装步骤 / Install]
1. 请先确保 Sven Co-op 已安装 MetaHookSv（推荐启用 Renderer.dll 以体验实时毛玻璃）。
2. 将压缩包内的 svencoop 文件夹直接解压覆盖到你的 Sven Co-op 游戏根目录：
   - svencoop/metahook/plugins/SvenDivision.dll
   - svencoop/svendivision/  (含 RML/RCSS 样式、语言包与 Rajdhani 开源字体)
3. 用记事本打开：
   <游戏目录>/svencoop/metahook/configs/plugins.lst
   在 Renderer.dll 之后（CaptionMod.dll 之前）新增一行：
   SvenDivision.dll

[常用快捷键与命令]
- 进图后按 Home 键（或控制台输入 sdiv_menu）：
  打开《全境封锁 2》可视化 HUD 自定义抽屉，支持：
  * 全部模块一键开关（主 HUD / 准心弹夹弧 / 屏幕暗角 / 3D 复活光环与掉落光柱 / 倒地与观战战术条 / 雷达小地图 / 小队栏 / 计分板 / 聊天框 / 菜单 / 投票等）
  * 毛玻璃透明度、缩放、光柱参数实时调节
  * 「开启自由拖拽布局」直接用鼠标拖动所有 HUD 位置并自动存档
  * 「配置预览」保存/读取 4 组可命名自定义配置方案（presets.ini）及一键离线预览全部原生模块
- 卸载：从 plugins.lst 删除 SvenDivision.dll 即可无痕还原原版 HUD。
"@
[System.IO.File]::WriteAllText((Join-Path $StageDir "INSTALL_CN.txt"), $InstallNote, (New-Object System.Text.UTF8Encoding($false)))

$InstallNoteEn = @"
====================================================================
  ProjectSvenDivision v$Version  (Sven Co-op MetaHookSv Client UI)
  The Division 2 Stylized Frosted Holographic HUD
====================================================================

[Installation]
1. Make sure MetaHookSv is installed for Sven Co-op (Renderer.dll is strongly
   recommended for real-time frosted glass blur and teammate outlines).
2. Extract the 'svencoop' folder inside this zip directly into your Sven Co-op
   game root directory (merge/overwrite):
   - svencoop/metahook/plugins/SvenDivision.dll
   - svencoop/svendivision/  (RML/RCSS UI, EN/ZH language packs, Rajdhani fonts, icons)
3. Open with Notepad:
   <Sven Co-op>/svencoop/metahook/configs/plugins.lst
   Add a new line (recommended: AFTER Renderer.dll, BEFORE CaptionMod.dll):
   SvenDivision.dll

[Quick Controls & Commands]
- Press Home in-game (or enter 'sdiv_menu' in console) to open the Division 2
  visual HUD customizer:
  * Switch language live (Auto / English / Chinese)
  * Toggle & scale every module (Main HUD, Crosshair & Ammo Arc, Screen Vignette,
    3D Downed Revive Ring & Loot Pillars, Agent Down / Spectator Bar, Minimap,
    Squad Roster, Tab Scoreboard, Dual-State Chat, Weapon Selector, Grenade Warning)
  * Click 'Free-Drag Layout' to drag any HUD box with magnetic snap guidelines
    and mouse-wheel scaling (auto-saved)
  * Open 'Profiles' to save/load 4 renameable custom profiles (presets.ini)
    and preview every native module offline
- Uninstall: simply remove 'SvenDivision.dll' from plugins.lst to restore the
  vanilla HUD with zero leftover modifications.
"@
[System.IO.File]::WriteAllText((Join-Path $StageDir "INSTALL_EN.txt"), $InstallNoteEn, (New-Object System.Text.UTF8Encoding($false)))

Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($StageDir, $ZipPath)
Remove-Item -Force -Recurse $StageDir

$SizeKB = [math]::Round((Get-Item $ZipPath).Length / 1KB, 1)
Write-Host "[OK] Packaged release zip -> $ZipPath ($SizeKB KB)" -ForegroundColor Green
