param(
    [string]$Version = "0.9.21",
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
  * 全部模块一键开关（主 HUD / 准心弹夹弧 / 受击弧 / ISAC / 小队栏 / PvP 叛变特工 / 通知流 / 中文居中提示 / 交互菜单等）
  * 毛玻璃透明度、缩放、飘字大小实时调节
  * 「开启自由拖拽布局」直接用鼠标拖动所有 HUD 位置并自动存档
  * 「调试预览」一键测试全部模块
- 卸载：从 plugins.lst 删除 SvenDivision.dll 即可无痕还原原版 HUD。
"@
[System.IO.File]::WriteAllText((Join-Path $StageDir "INSTALL_CN.txt"), $InstallNote, (New-Object System.Text.UTF8Encoding($false)))

Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($StageDir, $ZipPath)
Remove-Item -Force -Recurse $StageDir

$SizeKB = [math]::Round((Get-Item $ZipPath).Length / 1KB, 1)
Write-Host "[OK] Packaged release zip -> $ZipPath ($SizeKB KB)" -ForegroundColor Green
