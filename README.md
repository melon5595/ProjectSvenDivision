# ProjectSvenDivision (`SvenDivision.dll`)

> **The Division 2 Stylized Frosted Holographic HUD for Sven Co-op (MetaHookSv Client Plugin)**  
> 面向 **Sven Co-op** 的 **MetaHookSv 客户端 UI 插件**（Windows x86 / Win32），基于 **RmlUi 6.1 + FreeType 2.13.3 + OpenGL 3.3 Core**，将游戏界面重构为《全境封锁 2》风格的磨砂全息战术 HUD。
>
> **纯客户端 · 全服通用 · 开放桥接 · 零侵入**  
> 仅运行在玩家本地客户端，无需服务端安装，在任意原版或第三方 Sven Co-op 服务器均开箱即用；连入支持 **Open Bridge** 开放服务端桥接协议的服务器时自动解锁零贴图 3D 战斗反馈与自定义 UI 面板。

> [!NOTE]
> **关于本项目 / Project Background & Disclosure**  
> - **纯 AI 编码实现**：本项目是一个实验性作品，绝大部分 C++、GLSL、RML/RCSS 代码均由 **Gemini** 编写。源码在工程架构、编码规范或边界处理上可能存在不够标准的地方，望海涵。  
> - **缘起与设计说明**：`ProjectSvenDivision` 最初的出发点是给自己服务器做的一款客户端 UI 增强插件；在搭建过程中想到其他玩家或许也会喜欢这种《全境封锁 2》风格的 HUD，于是逐步做了通用化改造，让它在任意原版/第三方服务器都能直接使用。不过其中仍保留了一部分原本面向服务器定制的扩展设计（例如「服务端桥接」相关的 UI 模块），因此整体插件在部分功能形态或细节上可能会显得有些“奇怪”或特别，特此说明，望知晓与谅解。
>
> *This is an experimental AI-driven project where virtually all code was written by **Gemini**, so code structure or conventions may not follow strict production. It also originally started as a custom client HUD enhancement for a custom server before being generalized for any vanilla/third-party server; because some server-oriented features (such as the Server Bridge UI modules) were retained, a few parts of the plugin may feel slightly unconventional or quirky. Thank you for understanding*

---

## English Quick Start

1. Install **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** for Sven Co-op (`Renderer.dll` is strongly recommended for real-time frosted glass blur & teammate outlines).
2. Download the latest `ProjectSvenDivision-v*-win32.zip` from **[Releases](../../releases)** and extract the `svencoop/` folder into your Sven Co-op game root directory:
   - `svencoop/metahook/plugins/SvenDivision.dll`
   - `svencoop/svendivision/` (UI layouts, `zh_CN` / `en_US` language packs, open-source Rajdhani fonts, icons)
3. Open `<Sven Co-op>/svencoop/metahook/configs/plugins.lst` and add `SvenDivision.dll` (recommended: **after** `Renderer.dll`, **before** `CaptionMod.dll` if installed).
4. Launch the game and press **`Home`** (or type `sdiv_menu` in console) to open the in-game customizer & free-drag layout editor. Language auto-detects from OS and can be switched live (`sdiv_lang 0/1/2`).
5. **Uninstall**: simply remove `SvenDivision.dll` from `plugins.lst` to restore the vanilla HUD cleanly.

---

## 预览截图 / Screenshots

<img width="2560" height="1440" alt="image" src="https://github.com/user-attachments/assets/0b5912ed-a745-483f-94b4-2c366aa9af70" />

---

## 1. 核心功能一览（当前版本：`v0.9.21`）

### 1.1 原生全服通用功能（任意 Sven Co-op 服务器开箱即用）

- **分块磨砂主战斗 HUD（1P / 3P 自适应 & 全境 2 物理位移与微动效）**
  - 10 格厚实白甲 + 最高 36 格实时弹性条形码超量蓝甲（总计 46 格、无空黑格）+ 高血/高甲自适应残影流速 + 破甲电光青瞬闪与低血呼吸红边；亮橙血条 + 翠绿超量生命延伸；开火/换弹大号弹夹数字微脉冲；L 形战术角标。
  - **全境 2 运动物理位移**：奔跑 8 字步频微晃、横移惯性滞后与轻度侧倾、起跳下沉滞后 + 落地压缩缓冲回弹、受击方向性瞬时回弹冲击与阻尼微颤。
  - 第一人称 / 第三人称自动平滑切换；打开聊天框自动避让；观战/死亡与 ESC 主菜单自动隐藏；无弹夹武器（医疗包/高斯炮/胶子枪等）自动隐藏多余占位。
  - 右侧 **2×2 自定义战术格**：支持点击循环切换 `HP` / `AP` / `FL` / `SPD`（支持连跳起跳增速变色：绿增速 / 橙高速 / 蓝极速）/ `PNG` / `CLK` / `MAP` / `FPS` / `WPN` / `$`（Ecco 金钱）/ 空置。
  - 下方内置 **8 类 HEV 环境异常警告图标**（灼烧/冰冻/电击/溺水/毒气/中毒/辐射/强酸）。
- **自定义 SDF 准心、弹夹弧、换弹环与 0ms 命中反馈**
  - 5 种准星形态（十字/圆点/括号/圆环/T 型）、7 色（默认纯白）、臂长/粗细/间距/透明度/描边/移动开火动态扩散全参数可调。
  - 准心弹夹弧支持 **8 方位** + 7 色 + 半径/粗细/透明度调节；360° 顺时针换弹进度环 + 受击方向指示弧。
  - **0ms 原生命中反馈（Hitmarker）**：3 种样式，基于 `CreateBlood` + `ScoreInfo` + `StudioModel` 真实信号即时触发（自动排除医疗工具与友军）。
- **零掉帧多武器选择栏（含原版音效）、原生武器装备卡 & 拾取提示流**
  - 独立轻量 RmlUi 文档（`hud_wpnsel.rml`）+ 复用卡片池与脏标记更新，快速切枪零卡顿；补全原版 Valve/GoldSrc 切换音效（`wpn_hudon` / `wpn_moveselect` / `wpn_select` / `wpn_hudoff`）与原地锁格回弹微闪；权威同步 256 槽原版与自定义武器，支持**任意数量槽位冲突武器完整显示**、**2~6 列全览网格**（默认 4 列）与原生 `.spr` 武器剪影提取（零硬编码路径，保留自定义武器包前缀与下划线）。
  - **原生武器装备卡**（`sdiv_wpn_card 1`）：切枪时右侧对齐滑出紧凑卡片，带 SHD 扫光、`.spr` 武器剪影错峰落位与对称退场（连入桥接服自定义武器卡时自动静默去重）。
  - **拾取提示流**：支持武器剪影、1.55s 同类弹药合并与道具语义色条。
- **原生手雷 / RPG 爆炸物预警 & 手部减负自动连跳**
  - **手雷/爆炸物预警**（`sdiv_grenade_warn 1`，默认 10m）：纯客户端实时检测周围危险投掷物与爆炸物（手雷、已布设遥控炸弹、来袭 RPG 火箭/榴弹/孢子等），自动剔除地面未拾取弹药/武器道具并通过双帧速度向量过滤自己刚射出的远去火箭弹；提供 3D 菱形警示标、脉冲冲击环、精确米数距离与屏幕外边缘方向箭头。
  - **手部减负自动连跳**（`sdiv_autojump 0`，默认关闭）：按住空格键在落地瞬间自动触发跳跃，自动避让水中、爬梯、穿墙、聊天与菜单状态。
- **圆形雷达小地图、0~32 人多列条形码小队栏、3D 防堆叠名牌与纯客户端队友描边**
  - 左上圆形战术雷达：本地分帧 LiDAR 墙壁轮廓 + 门洞拐角亮点，`25m / 40m / 60m` 三档半径与墙壁亮度可调。
  - 右下角无边框 2D 队友小队栏：按玩家序号稳定排序，支持 **`0 ~ 32` 人**显示（超过 6 人自动向左展开多列矩阵），同步主 HUD 同款**实时弹性条形码超量护甲 + 自适应白残影**、受击红闪/濒死呼吸/倒地红警/复活青绿脉冲与 10 色小队菱形 `◆`。
  - **3D 队友名牌与 PvP 暗区红标**：最多 16 人同屏、同步条形码超量护甲、墙后三模式、距离三模式、血甲条开关、高度偏移调节与**屏幕重叠自动竖向排列防堆叠**；PvP 敌对玩家自动切换暗区猩红 `ROGUE` 标（严格不透墙）。
  - **纯客户端队友描边透视（需 `Renderer.dll`）**：复用 MetaHookSv 硬件后处理描边，支持 10 色小队色盘 / 友军青 / 全境橙、生效距离与粗细调节。
- **系统消息、计分板与交互界面全面接管（全模块丝滑动效）**
  - **计分板（`Tab` / `+showscores`）**：全境 2 战术花名册（支持 0.17s 入场/0.12s 退场动效与关图结算 `intermission` 接管），动态加载 `steam_api.dll` 获取 Steam 头像（零额外静态 DLL 依赖），完整展示 `Team / Name / SteamID / HP·AP / Score / Deaths / Ping / Loss` 与阵营分组；支持 32 人滚轮滚动与**右键玩家档案菜单**（复制 SteamID/主页链接、打开主页、屏蔽语音、投票踢人，以及**一键循环设置好友聊天昵称专属色**并持久化到 `chat_colors.ini`）。
  - **双态聊天框（`SayText` / `HUD_PRINTTALK`）**：战斗态极简无框透明流（超时逐行淡出，可选常驻微磨砂）↔ 按 `Y`/`U` 平滑展开毛玻璃面板（60 条跨换图历史 + 滚轮翻看 + `全部/玩家/系统` 筛选 + 好友专属昵称色 + 小队同色菱形 `◆` + 时间戳）；支持**左键自由逐字符/跨行拖选 + 双击选词/URL/SteamID + 三击选整行 + `Ctrl+C` 无焦点冲突复制 + 右键快捷复制菜单**；完整兼容 `CaptionMod` 与原生中文输入法候选框。
  - **菜单（`CTextMenu`）与投票弹窗（`VoteMenu`）**：支持 `2D 列表` / `3D 显示` 切换与**按住 `Alt` 呼出全息光标直接左键点选**，`plugins.lst` 顺序无关自动兼容 `CaptionMod`；投票卡片带 SHD 扫光、底部倒计时细条与 `1`/`2` 投票高亮确认动效。
  - **目标信息显示（Players / NPC / Breakables）**：支持上/左/右/左上小地图栏 4 方位切换与 `战术档案` / `镜像副翼` 双样式，与主 HUD 共享 3D 物理位移；玩家/Bot 目标同步条形码超量护甲与真实 `HP`/`AP` 读数，NPC 与可破坏物支持击杀 0ms 瞬清归零。
  - **通知文本 / 居中文本 / 地图 `game_text`（ISAC 横幅）/ Ecco 金钱**：全通道原生接管与全中文 UTF-8 渲染支持。
- **中英双语、开源字体 & `Home` 智能自由拖拽**
  - 内置外置 UTF-8 语言包（`lang/zh_CN.ini` + `lang/en_US.ini`），默认跟随系统语言，面板顶部 0ms 热切换。
  - 采用开源 **Rajdhani（SIL OFL 1.1）** 字体族 + 系统微软雅黑中文回退，以及纯白 64×64 TGA 图标管线。
  - 按 **`Home`** 键（或控制台 `sdiv_menu`）开启可视化配置抽屉（切页平滑过渡 + 顶部拖拽悬浮条滑入）与自由拖拽布局（原生服仅显示原生拖拽框，连入桥接服自动按能力带出服务端自定义面板拖拽框）。

### 1.2 开放服务端桥接协议（Open Bridge，兼容服务器自动启用）

通过 `QueryCvar2("sdiv_proto_ver")` + `TextMsg (HUD_PRINTCONSOLE)` `\x01SDIV|` 结构化协议自动握手，不占用原版 HUD 通道，对未安装本插件的玩家 **100% 零感知、零额外下载**：
- **零贴图即插即用 3D 战斗反馈（2 行代码开启）**：
  - 附带单文件零依赖 SDK [SvenDivisionBridge.as](sdk/server_bridge/SvenDivisionBridge.as) 与开箱即用插件 [SvenDivisionBridgePlugin.as](sdk/server_bridge/SvenDivisionBridgePlugin.as)，调用 `EnableAutoWorldDmg(true)` / `EnableAutoMobHp(true)` 即可为客户端提供 **4 种轨迹 3D 伤害飘字** 与 **144Hz 本地插值 3D 怪物头顶血条**，服务器无需添加或预缓存任何 `.spr` 文件！
- **沙盒 HTML/CSS 模板引擎（`WTPL`）+ 内置特种战斗预制件（`WBLK`）**：
  - 服主可在 AngelScript 中直接读取外部 `.html` 模板（`WidgetTemplateFromFile`，零内联 HTML）或使用 15 种内置动画预制件（16 格 Boss 血条、命中白残影条、4 档弹跳连杀、本地队列击杀流等）自由构建任意 2D 玩法 HUD，无需修改一行客户端 C++！
  - 内置全境 2 样式类（`.u-*`）与 RmlUi 兼容原子化 CSS（类 Tailwind）、`{{变量}}` / `{{cd:sec}}` 60fps 本地倒计时与 `opt=`/`if=` 0ms 条件显隐；每个服务端面板自动生成 `Home → 服务端桥接` 专属设置卡、缩放、自由拖拽并按服务器持久化至 `bridge_widgets.ini`。
- **浏览器可视化设计器 & AI 开发指南**：
  - 双击打开 [tools/widget_studio.html](tools/widget_studio.html) 即可在 16:9 画布上点选元素实时调字号/配色/边距/圆角、拖拽定位并一键导出 `.as` 代码或 AI 提示词；将 [sdk/server_bridge/AI_WIDGET_GUIDE.md](sdk/server_bridge/AI_WIDGET_GUIDE.md) 发给任意 AI 即可用自然语言快速生成服务端面板。

---

## 2. 加载链路与插件共存

```text
svencoop.exe
  └─ MetaHook.exe
       ├─ StandaloneView.dll      (可选)
       ├─ VGUI2Extension.dll      (可选)
       ├─ Renderer.dll            (推荐：提供 IMetaRenderer 实时毛玻璃与队友描边)
       ├─ SvenDivision.dll        ← 本插件
       └─ CaptionMod.dll          (可选：建议放在本插件之后，自动兼容输入框嵌合与 HudText 转发)
```

---

## 3. 仓库目录结构

```text
ProjectSvenDivision/
├── CMakeLists.txt                     # Win32 (x86) + /MT 静态链接配置
├── LICENSE                            # MIT License
├── README.md                          # 本文件
├── sdk/server_bridge/
│   ├── BRIDGE_PROTOCOL.md             # Open Bridge 开放服务端桥接协议规范
│   ├── AI_WIDGET_GUIDE.md             # AI 辅助自定义 UI 模板编写指南（HTML/CSS + 原子类）
│   ├── SvenDivisionBridge.as          # 零依赖单文件 AngelScript 服务端接入 SDK（含零贴图 3D 与外部 .html 模板加载）
│   └── SvenDivisionBridgePlugin.as    # 2 行代码零贴图 3D 血条/伤害飘字即插即用插件示例
├── third_party/
│   └── README.md                      # 第三方依赖（RmlUi 6.1 / FreeType 2.13.3）获取说明
├── assets/svencoop/svendivision/
│   ├── ui/
│   │   ├── hud_vitals.rml / .rcss     # 主战斗分块毛玻璃 HUD + HEV / 扩展状态徽章
│   │   ├── hud_overlay.rml / .rcss    # 计分板 / 聊天 / 雷达 / 菜单 / 投票 / 通知 / 居中 / 拾取 / 桥接面板与原子 CSS
│   │   ├── hud_wpnsel.rml / .rcss     # 独立轻量多武器选择栏文档（零掉帧隔离）
│   │   └── hud_menu.rml / .rcss       # Home 游戏内 GUI 设置抽屉 + 智能自由拖拽覆盖层
│   ├── lang/                          # zh_CN.ini / en_US.ini 双语语言包
│   ├── icons/                         # 64×64 纯白 TGA 语义图标
│   ├── fonts/                         # Rajdhani 开源字体族 (SIL OFL 1.1) + 微软雅黑回退
│   └── config.default.json
├── src/
│   ├── core/                          # IPluginsV4 入口、hooks、cvars、i18n、vanilla_hud 精准抑制
│   ├── data/                          # hud_state、usermsg_hook、textmsg_hook、weapon_selector、weapon_tracker、world_tracker、scoreboard_tracker
│   ├── adapters/                      # isac_router、system_ui_router、server_bridge (Open Bridge 协议与沙盒模板引擎)
│   └── render/                        # gl_api、rml_render_interface、tactical_overlay、minimap_renderer、world_hud_renderer、weapon_icon_cache、config_menu、perspective_motion、ui_host
└── tools/
    ├── widget_studio.html             # 浏览器单文件可视化 HTML/CSS 自定义 UI 设计器
    ├── deploy_local.ps1               # 本地一键部署 DLL + UI 资产
    └── package_release.ps1            # 一键生成玩家解压即用 Release Zip
```

---

## 4. 玩家安装与卸载

1. 确保本地 Sven Co-op 已安装 **[MetaHookSv](https://github.com/hzqst/MetaHookSv)**（推荐启用 `Renderer.dll` 以获得实时毛玻璃与队友描边效果）。
2. 从 **[Releases](../../releases)** 下载最新 `ProjectSvenDivision-v0.9.21-win32.zip`，将压缩包内的 `svencoop` 文件夹直接解压合并到 Sven Co-op 游戏根目录：
   - `svencoop/metahook/plugins/SvenDivision.dll`
   - `svencoop/svendivision/`
3. 用记事本打开 `<游戏目录>/svencoop/metahook/configs/plugins.lst`，新增一行 `SvenDivision.dll`（推荐位于 `Renderer.dll` 之后、`CaptionMod.dll` 之前）。
4. 进图后按 **`Home`** 键（或控制台输入 `sdiv_menu`）打开配置抽屉。
5. **卸载**：从 `plugins.lst` 删除 `SvenDivision.dll` 即可无痕恢复原版 HUD。

---

## 5. 开发者从源码构建（Windows x86 / Win32）

1. 按 [third_party/README.md](third_party/README.md) 克隆 **RmlUi 6.1** 与 **FreeType 2.13.3** 至 `third_party/`，并准备 **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** 源码头文件（通过 `-DMETAHOOKSV_DIR=<路径>` 指定）。
2. 使用 Visual Studio（x86 / Win32）与 CMake 构建：

```powershell
cmake -G "Visual Studio 17 2022" -A Win32 -DMETAHOOKSV_DIR="<MetaHookSv路径>" -S . -B build
cmake --build build --config Release --parallel
.\tools\package_release.ps1 -Version "0.9.21"
```

构建产物：`build/Release/SvenDivision.dll`（静态 CRT `/MT`，`dumpbin /dependents` 仅依赖 `OPENGL32.dll` / `KERNEL32.dll` / `USER32.dll`，导出 `CreateInterface`）。

---

## 6. 常用控制台变量与命令（`sdiv_*`）

> 推荐直接在游戏内按 **`Home`** 键通过可视化面板调节或自由拖拽，以下供脚本配置与排错参考。

### 6.1 战斗 HUD、语言、准心、武器栏与实用功能

| 变量 | 默认值 | 说明 |
|---|---|---|
| `sdiv_enable` / `sdiv_lang` | `1` / `0` | 插件总开关 / 界面语言（`0=自动, 1=简体中文, 2=English`） |
| `sdiv_vitals` / `sdiv_hev_status` | `1` / `1` | 主战斗血甲弹药面板 / HEV 异常状态警告图标 |
| `sdiv_hide_vanilla` / `sdiv_hide_spec` | `1` / `1` | 隐藏原版血甲弹药 / 观战与死亡自动隐藏 |
| `sdiv_blur` / `sdiv_glass_alpha` | `1` / `0.60` | 实时毛玻璃模糊开关 / 底色不透明度（`0.20–0.90`） |
| `sdiv_tilt_strength` / `sdiv_sway_strength` / `sdiv_glitch_strength` | `1.0` | 3D 倾角 / 惯性幅度 / 受击微颤与碎甲强度 |
| `sdiv_slots` / `sdiv_spd_color` | `"hp,ap,fl,spd"` / `1` | 主 HUD 右侧 2×2 战术格 / `SPD` 连跳增速变色开关 |
| `sdiv_crosshair` / `sdiv_xhair_*` | `0` | 自定义 SDF 准心开关及形态/配色/臂长/粗细/间距/透明度/中心点/描边/扩散 |
| `sdiv_crosshair_ammo` / `sdiv_arc_*` | `1` | 弹夹弧与 360° 换弹环开关及 8 方位/配色/半径/粗细/透明度 |
| `sdiv_hitmarker` / `sdiv_hitmarker_style` / `sdiv_damage_arc` | `1` / `0` / `1` | 命中反馈开关与样式（0~2）/ 受击方向指示弧 |
| `sdiv_wpn_selector` / `sdiv_wpn_cols` / `sdiv_wpn_card` | `1` / `4` / `1` | 多武器选择栏 / 每行列数（`2–6`）/ 原生武器装备卡 |
| `sdiv_grenade_warn` / `sdiv_grenade_range` | `1` / `10.0` | 原生手雷/RPG 爆炸物预警开关 / 触发半径（米） |
| `sdiv_autojump` | `0` | 手部减负自动连跳（默认关闭，避让水中/爬梯/穿墙/聊天/菜单） |
| `sdiv_pickup` / `sdiv_pickup_scale` | `1` / `1.0` | 拾取提示接管 / 缩放 |

### 6.2 战场系统与界面接管

| 变量 | 默认值 | 说明 |
|---|---|---|
| `sdiv_minimap` / `sdiv_minimap_lidar` / `sdiv_minimap_range` | `1` / `1` / `1` | 圆形小地图 / 本地 LiDAR 墙壁轮廓 / 半径（`0=25m, 1=40m, 2=60m`） |
| `sdiv_squad_2d` / `sdiv_squad_max` / `sdiv_squad_scale` | `1` / `4` / `1.0` | 2D 队友列表 / 人数上限（`0–32`）/ 缩放 |
| `sdiv_squad_3d` / `sdiv_pvp_rogue` / `sdiv_tm3d_*` | `1` / `1` | 3D 队友名牌 / PvP 红标 / 墙后·距离·血甲·菱形·竖排防叠·高度偏移（默认 `6 px`）等 |
| `sdiv_ally_glow` / `sdiv_ally_glow_*` | `1` | 纯客户端队友描边透视（需 `Renderer.dll`）及模式/小队配色/范围/粗细 |
| `sdiv_scoreboard` / `sdiv_sb_*` | `1` | Tab 计分板接管及头像/血甲/丢包/SteamID/缩放 |
| `sdiv_chat` / `sdiv_chat_friend_colors` / `sdiv_chat_*` | `1` / `1` | 双态聊天框接管（支持拖选与右键复制）/ 本地好友专属昵称色（`chat_colors.ini`）/ 样式·行数·淡出·字号等 |
| `sdiv_textmenu` / `sdiv_vote` / `sdiv_notify` / `sdiv_center` | `1` | 菜单 / 投票弹窗 / 通知流 / 居中提示接管与各自样式/缩放 |
| `sdiv_target_info` / `sdiv_target_pos` / `sdiv_target_style` | `1` / `0` / `0` | 目标信息显示模式 / 4 方位位置 / 双样式 |
| `sdiv_isac` / `sdiv_ecco_credits` | `1` / `1` | 地图文本（`game_text`）接管 / Ecco 金钱显示接管 |

### 6.3 开放服务端桥接与调试命令

运行日志输出至 `<SC目录>/svencoop/svendivision/svendivision.log`。

| 命令 / 变量 | 默认值 | 说明 |
|---|---|---|
| **`Home` 键 / `sdiv_menu`** | — | 开关游戏内可视化配置抽屉与自由拖拽布局 |
| `sdiv_bridge` | `1` | Open Bridge 开放服务端桥接总开关（热开关自动重新握手） |
| `sdiv_world_mob_hp` / `sdiv_world_mob_name` / `sdiv_world_mob_height` | `1` / `1` / `10.0` | 桥接 3D 怪物头顶血条 / 名称 / 高度偏移（`-10 ~ 40 px`） |
| `sdiv_world_dmg_num` / `sdiv_dmg_motion` / `sdiv_dmg_scale` | `1` / `0` / `0.82` | 3D 伤害飘字开关 / 轨迹（0~3）/ 字号倍率 |
| `sdiv_reload_ui` / `sdiv_reset_layout` | — | 热重载 UI、语言包与 `chat_colors.ini` / 重置全部原生与桥接模块布局 |
| `sdiv_test_*` | — | 离线模拟预览（`isac`/`world`/`notify`/`center`/`menu`/`vote`/`chat`/`scoreboard`/`pickup`/`hev`/`damage`/`grenade`/`widget`） |

---

## 7. 开源协议与第三方致谢 / License & Credits

- 本项目基于 **[MIT License](LICENSE)** 开源（`Copyright (c) 2026 null`）。
- 感谢以下优秀开源项目与社区生态：
  - **[MetaHookSv](https://github.com/hzqst/MetaHookSv)** — Sven Co-op 客户端 Hook 与 `IMetaRenderer` 框架
  - **[RmlUi](https://github.com/mikke89/RmlUi)**（MIT License）— HTML/CSS 风格客户端 UI 渲染引擎
  - **[FreeType](https://freetype.org/)**（FreeType License）— 字体光栅化引擎
  - **[Rajdhani](https://github.com/itfoundry/rajdhani)**（SIL Open Font License 1.1）— 界面无衬线战术字体
  - **Gemini** — 本项目代码实现的核心驱动者
