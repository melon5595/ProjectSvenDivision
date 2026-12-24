# ProjectSvenDivision Open Bridge — AI 辅助开发指南

> **给服主的用法**：把本文件与 [SvenDivisionBridge.as](SvenDivisionBridge.as) 一起发给任意 AI（Gemini / Claude / ChatGPT / Cursor），然后直接描述你想要什么界面（例如：*“帮我给职业插件做一个左下角毛玻璃卡片，显示能量条、两个技能的 60fps 倒计时、以及 3 列属性方格，并允许玩家在 Home 面板开关倒计时”*），AI 即可用最熟悉的 **HTML + Flexbox CSS** 一次生成可直接运行的 Sven Co-op AngelScript 代码，无需修改任何客户端 C++！

---

## 1. 两大核心能力一览

1. **内置零贴图 3D 战斗反馈（2 行代码即插即用）**：
   - `SdivBridge::EnableAutoWorldDmg(true)` → 世界空间 3D 伤害飘字（零 `.spr` 预缓存）；
   - `SdivBridge::EnableAutoMobHp(true)` → 144Hz 客户端插值怪物头顶 3D 血条（零 `.spr` 预缓存）；
   - 若只需要这两项 3D 功能，直接部署现成的 [SvenDivisionBridgePlugin.as](SvenDivisionBridgePlugin.as) 即可。
2. **沙盒化 HTML/RML+CSS 模板面板（`WidgetTemplateFromFile` / `WidgetTemplate` — 最推荐！）**：
   - **强烈推荐将模板存为独立 `.html` 文件**（可放在插件同级 `UI/xxx.html` 目录），调用 `SdivBridge::WidgetTemplateFromFile(pPlayer, id, "scripts/plugins/MyPlugin/UI/xxx.html")` 加载——SDK 自动内存缓存、剔除 UTF-8 BOM 与 HTML 注释并分片下发，`.as` 业务代码里一行 HTML 都不必写；改界面样式无需重改业务代码（换图或调用 `SdivBridge::ClearTemplateCache()` 即重新读取）。
   - 极简短模板也可直接用 `SdivBridge::WidgetTemplate(pPlayer, id, szHtml)` 内联传入；战斗中只推轻量 `WSET` 键值；
   - 客户端自动按《全境封锁 2》视觉渲染，自动在 **`Home → 服务端桥接`** 生成显示开关、缩放滑条、服主自定义 `WOPT` 开关与自由拖拽持久化（`bridge_widgets.ini`）。
   - （同时内置 15 种特种战斗预制件 `WidgetBlock`，专用于需要客户端 144Hz 本地掉血白残影、16 格 Boss 条、弹跳连杀数与本地队列滚动流的场景。）

---

## 2. 沙盒 HTML/CSS 模板规范（AI 编写必读）

### 2.1 允许使用的标签与属性
- **仅允许 4 个标签**：`<div>`、`<span>`、`<img>`、`<br />`（写标准闭合标签，属性用单引号 `'` 更方便嵌进 AS 字符串）。
- **允许的属性**：`class`、`style`、`src`（仅 `<img>`）、`opt`（绑定 `WOPT` 开关）、`if`（条件显隐）。
- **重要 CSS 习惯（RmlUi 引擎特性）**：
  - 长度单位优先用 **`dp`**（自动跟随 1080p/2K/4K 缩放）或 **`%`**；
  - RmlUi 的 Flexbox **不支持 `gap`**，间距一律用 `margin-right` / `margin-bottom`；
  - 支持 `display: flex`、`flex-direction: row/column`、`flex-wrap: wrap`、`justify-content`、`align-items`、`flex: 1`、`border`、`border-left`、`background-color`、`color`、`font-size`、`font-weight`、`padding`、`margin`、`opacity`、`position: relative/absolute`、`transform: rotate(45deg)`；
  - 沙盒禁止：`position: fixed`、`z-index`、`pointer-events`、`url()`、`<script>`、事件属性；
  - `<img src>` 仅允许 `$backdrop_blur`、`$wpn_icon:<rawName>`（自动渲染游戏内原生武器 `.spr` 剪影并自动静默重复原生武器卡）、`../icons/<name>.tga`。

### 2.2 动态数据绑定语法（`{{...}}`）与条件显隐
服务端运行期只需通过 `WidgetSet(pPlayer, szId, flDurSec, aryKv)` 推送 `key=value`，客户端自动实时替换并转义防注入：

| 模板表达式 | 服务端 `WSET` 推送格式 | 客户端自动渲染结果 |
| :--- | :--- | :--- |
| `{{key}}` | `title=医疗兵` | 自动转义文本（文本中 `~` 自动变为换行 `<br />`） |
| `{{_accent}}` | `_accent=#FF8C1E`（元键） | 当前面板主题色（支持运行期动态变色，如武器稀有度） |
| `{{key%}}` / `{{key:pct}}` | `hp=65/100` 或 `hp=65` | 百分比字符串 `65.0%`（可直接填 `style='width:{{hp%}};'`） |
| `{{key:cur}}` / `{{key:max}}` | `hp=65/100` | 分子 `65` / 分母 `100` |
| `{{cd:sec}}` | `cd=8.5/12.0`（发一次即可！） | **客户端本地 60fps 倒计时** `8.4s` → `0.1s` → `就绪`（零刷包！） |
| `{{cd:t%}}` | `cd=8.5/12.0` | **客户端本地 60fps 倒计时百分比**（填 `style='width:{{cd:t%}};'`） |
| `{{wpn:wpn}}` | `wpn=weapon_m16` | 自动生成 `$wpn_icon:weapon_m16` 并加载原生 `.spr` 贴图 |
| `opt='show_cd'` | 玩家在 `Home` 切换 `WOPT` | 玩家关闭时 0ms 隐藏整个元素子树，并回传 `.sdiv_opt` |
| `if='badge'` / `if='!dead'` | `badge=PHASE 2` 或 `badge=` | 值为空/`0`/`false` 时自动隐藏整块元素（`!` 取反） |

### 2.3 内置全境 2 预设工具类 & 极简原子化 CSS（推荐优先使用，短小省字节）
- **全境组件类（`.u-*`）**：
  - 布局：`.u-row`（横向居中）、`.u-between`（两端对齐）、`.u-col`（纵向）、`.u-wrap`（自动换行）、`.u-grow`（`flex:1`）
  - 文字：`.u-title`（14.5dp 粗白）、`.u-kicker`（10.5dp 橙色小标）、`.u-lbl`（12dp 灰标签）、`.u-num`（15.5dp Rajdhani 粗数字）、`.u-big`（26dp 大数字）、`.u-sm`（11.5dp 说明）、`.u-muted`（淡灰）
  - 视觉件：`.u-dm`（45° 橙色菱形）、`.u-sep`（1dp 分割线）、`.u-badge`（右上描边徽章）、`.u-glass`（内嵌毛玻璃框）、`.u-tile`（紧凑数据方格）、`.u-bar`（`.u-bar-lg`/`.u-bar-sm`）+ `.u-fill`、`.u-pill`（`.u-orange`/`.u-cyan`/`.u-green`/`.u-red`/`.u-gold`/`.u-gray`）、`.u-chip`（暗底左色条贴片）
- **极简原子化 CSS（类 Tailwind，100% RmlUi 6.1 兼容，可直接组合写进 `class`）**：
  - **Flex/尺寸**：`flex`、`flex-row`、`flex-col`、`flex-wrap`、`flex-1`、`items-center`、`items-start`、`items-end`、`justify-between`、`justify-center`、`justify-end`、`w-full`
  - **间距（dp）**：`p-0` / `p-1`(4dp) / `p-2`(8dp) / `p-3`(12dp)、`px-1/2`、`py-1/2`、`mb-0/1/2/3`、`mt-1/2`、`mr-1/2/3`
  - **字号与对齐**：`text-xs`(11dp) / `text-sm`(12.5dp) / `text-base`(14dp) / `text-lg`(16.5dp) / `text-xl`(20dp) / `text-2xl`(26dp)、`font-semibold`、`font-bold`、`text-left/center/right`
  - **全境色盘**：`text-white/muted/orange/cyan/green/red/gold`、`bg-dark/glass/orange/cyan/green/red/gold`
  - **边框与圆角**：`border`、`border-l-2`、`border-l-3`、`border-orange/cyan/green/red/gold`、`rounded`(3dp)、`rounded-md`(6dp)、`rounded-full`(99dp)（也支持内联 `style='border-radius:4dp;'`）

### 2.4 容器风格（`WidgetDef` 的 `szStyle`）与硬约束
- **5 种容器风格**：`frosted`（毛玻璃卡，自动按 `flX >= 50` 右对齐且色条贴右）/ `minimal`（极简暗底）/ `banner`（居中横幅+扫光）/ `frameless`（完全无框悬浮）/ `frameless_c`（完全无框居中悬浮）。
- **硬限制**：每服最多 **10 个 Widget**，单模板上限 **4096B**（最多 96 个元素、嵌套深度 12），单 `WSET` 字段勿超 120B 且勿含原始 `|`。
- **Sven Co-op AngelScript 语法禁忌**：不支持 `namespace A::B` 合并声明；`string` 拼接左侧须为 `string`（`"" + iVal`）；禁止调用 `g_Scheduler.ClearTimerList()`。

---

## 3. 完整 HTML/CSS 模板范例（直接可抄）

### 范例 1：职业技能 + 60fps 本地冷却 + 双列统计方格
```angelscript
#include "SvenDivisionBridge"

void PluginInit()
{
    SdivBridge::Init("MyServer", "mobhp,dmg,widgets");
    SdivBridge::EnableAutoWorldDmg(true);
    SdivBridge::EnableAutoMobHp(true);
    SdivBridge::RegisterOnHandshake(@InitSkillHud);
}

void InitSkillHud(CBasePlayer@ pPlayer)
{
    string id = "my_skill";
    SdivBridge::WidgetDef(pPlayer, id, "frosted", 1.8f, 42.0f, 276.0f, "#4CE0FF", "职业技能监控");
    SdivBridge::WidgetTemplate(pPlayer, id,
        "<div class='u-between' style='margin-bottom:6dp;'>"
          "<div class='u-row'><span class='u-dm' style='background-color:{{_accent}};'></span><span class='u-title'>{{title}}</span></div>"
          "<span class='u-badge' style='border-color:{{_accent}};'>{{lvl}}</span>"
        "</div>"
        "<div class='u-between' style='margin-bottom:2dp;'><span class='u-lbl'>SHD 能量</span><span class='u-num'>{{energy:cur}}/{{energy:max}}</span></div>"
        "<div class='u-bar u-bar-lg' style='margin-bottom:6dp;'><div class='u-fill' style='width:{{energy%}};background-color:{{_accent}};'></div></div>"
        "<div opt='show_cd' style='margin-bottom:6dp;'>"
          "<div class='u-between' style='margin-bottom:2dp;'><span class='u-lbl'>技能冷却</span><span class='u-num' style='color:#FF8C1E;'>{{cd:sec}}</span></div>"
          "<div class='u-bar u-bar-sm'><div class='u-fill' style='width:{{cd:t%}};background-color:#FF8C1E;'></div></div>"
        "</div>"
        "<div opt='show_stats' class='u-row'>"
          "<div class='u-tile u-grow' style='margin-right:5dp;'><span class='u-lbl'>本局治疗</span><span class='u-num' style='color:#5CE89A;'>{{heals}}</span></div>"
          "<div class='u-tile u-grow'><span class='u-lbl'>充能效率</span><span class='u-num' style='color:#4CE0FF;'>{{eff}}</span></div>"
        "</div>"
    );
    SdivBridge::WidgetOpt(pPlayer, id, "show_cd",    true, "显示技能冷却条");
    SdivBridge::WidgetOpt(pPlayer, id, "show_stats", true, "显示战斗统计");
}

void UpdateSkillHud(CBasePlayer@ pPlayer, int iEnergy, float flCdRem, float flCdMax, int iHeals)
{
    array<string> kv;
    kv.insertLast("title=医疗兵 · 圣光");
    kv.insertLast("lvl=LV.5");
    kv.insertLast("energy=" + iEnergy + "/100");
    kv.insertLast("cd=" + formatFloat(flCdRem, "", 0, 1) + "/" + formatFloat(flCdMax, "", 0, 1));
    kv.insertLast("heals=" + iHeals);
    kv.insertLast("eff=135%");
    SdivBridge::WidgetSet(pPlayer, "my_skill", 0.0f, kv);
}
```

### 范例 2：自定义武器装备卡（原生 `.spr` 武器剪影 + 动态稀有度换色）
```angelscript
void InitWpnHud(CBasePlayer@ pPlayer)
{
    string id = "srv_wpn";
    SdivBridge::WidgetDef(pPlayer, id, "frosted", 98.2f, 44.0f, 380.0f, "#FF8C1E", "武器装备属性卡");
    SdivBridge::WidgetTemplate(pPlayer, id,
        "<div class='u-row' style='margin-bottom:6dp;'>"
          "<div class='u-glass u-row' style='width:96dp;height:44dp;justify-content:center;margin-right:10dp;flex-shrink:0;'>"
            "<img src='{{wpn:wpn}}' style='max-width:86dp;max-height:34dp;image-color:#F4F8FC;' />"
          "</div>"
          "<div class='u-col u-grow'>"
            "<div class='u-between'><span class='u-title'>{{name}}</span><span class='u-lbl' style='color:{{_accent}};font-weight:700;'>{{cat}}</span></div>"
            "<div class='u-row' style='margin-top:4dp;'>"
              "<div class='u-col' style='margin-right:12dp;'><span class='u-sm u-muted'>伤害</span><span class='u-num' style='color:{{_accent}};'>{{dmg}}</span></div>"
              "<div class='u-col' style='margin-right:12dp;'><span class='u-sm u-muted'>射速</span><span class='u-num'>{{rpm}}</span></div>"
              "<div class='u-col' style='margin-right:12dp;'><span class='u-sm u-muted'>弹夹</span><span class='u-num'>{{clip}}</span></div>"
              "<div class='u-col'><span class='u-sm u-muted'>换弹</span><span class='u-num'>{{rld}}</span></div>"
            "</div>"
          "</div>"
        "</div>"
        "<div opt='show_mods' if='mod1' class='u-wrap'>"
          "<span class='u-chip' style='border-left-color:{{_accent}};'>{{mod1}}</span>"
          "<span if='mod2' class='u-chip' style='border-left-color:{{_accent}};'>{{mod2}}</span>"
          "<span if='mod3' class='u-chip' style='border-left-color:{{_accent}};'>{{mod3}}</span>"
        "</div>"
    );
    SdivBridge::WidgetOpt(pPlayer, id, "show_mods", true, "显示武器配件");
}
```

---

## 4. 附：可选内置智能积木（`WidgetBlock`）
若需要客户端内置的**掉血白残影 / 16 格 Boss 血条 / 本地滚动事件流**等特种动画，仍可直接用 `WidgetBlock(pPlayer, id, szType, szKey, szLabel, szColorHex, szExtra)`（与 `WidgetTemplate` 二选一）：
- `bar`（`hero` 16 格金红 Boss 血条+白残影 / `hairline` 极细经验线+光标头）
- `meter`（1~5 条紧凑命中反馈血条+白残影，`dmg_opt=` / `dead_opt=`）
- `hero`（4 档配色大数字弹跳连杀计数+倒计时）
- `feed`（本地队列滑入/淡出滚动击杀/动作流，`+` 前缀追加）
- `wpnicon` / `hdr` / `timer` / `kv` / `row2` / `grid` / `list`（`chips`）/ `pills`（`chips`）/ `tagrow`（`desc_opt=`）/ `text`（`sub`/`summary`/`banner`）/ `sep`
