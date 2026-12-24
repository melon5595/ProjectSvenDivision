# ProjectSvenDivision Open Server Bridge Protocol

> **开放服务端桥接协议**：任何 *Sven Co-op* 服务器只需引入单文件零依赖 SDK [SvenDivisionBridge.as](SvenDivisionBridge.as)，即可为装有 **ProjectSvenDivision** 的玩家提供：
> - **零贴图 / 零下载即插即用 3D 战斗反馈**：3D 伤害飘字（`dmg`）+ 144Hz 客户端插值怪物头顶 3D 血条（`mobhp`）——服务器无需添加或预缓存任何 `.spr` 文件！
> - **沙盒化 HTML/CSS 模板引擎（`WTPL`）+ 实时数据绑定（`WSET`）**：直接用标准 Flexbox HTML/CSS 与内置全境 2 工具类自由编写任意自定义 2D 面板，模板仅在进服握手时发一次，战斗中只推轻量 `key=value` 增量，客户端自动纳入 `Home → 服务端桥接` 开关/缩放/自由拖拽持久化，**无需修改一行客户端 C++**。
> - **可选智能积木零件（`WBLK`）**：同时内置 15 种即用型积木（16 格 Boss 血条、滚动击杀流、命中反馈条等），可按需选用。
>
> **零副作用保证**：服务端通过 `QueryCvar2("sdiv_proto_ver")` 自动探测客户端；未安装 `SvenDivision.dll` 的普通玩家**不会收到任何额外网络包，控制台零刷屏，零额外下载**。

---

## 1. 极速接入（AngelScript）

### 方式 A：只要零贴图 3D 血条 + 3D 伤害飘字（2 行代码）
直接部署 [SvenDivisionBridge.as](SvenDivisionBridge.as) 与 [SvenDivisionBridgePlugin.as](SvenDivisionBridgePlugin.as)，或在现有主插件写入：

```angelscript
#include "SvenDivisionBridge"

void PluginInit()
{
    g_Module.ScriptInfo.SetAuthor("YourName");
    SdivBridge::Init("MyCoopServer", "mobhp,dmg");
    SdivBridge::EnableAutoWorldDmg(true); // 3D 伤害飘字（零 .spr 依赖）
    SdivBridge::EnableAutoMobHp(true);    // 144Hz 怪物头顶 3D 血条（零 .spr 依赖）
}
```

### 方式 B：用外部 `.html` 模板（`WidgetTemplateFromFile`，最推荐！零内联 HTML）
将界面 HTML/CSS 放在独立 `.html` 文件里（支持直接放在插件目录下如 `scripts/plugins/MyPlugin/UI/skill.html`），业务 `.as` 里只传纯数据键值：

```angelscript
#include "SvenDivisionBridge"

void PluginInit()
{
    SdivBridge::Init("MyCoopServer", "mobhp,dmg,widgets");
    SdivBridge::EnableAutoWorldDmg(true);
    SdivBridge::EnableAutoMobHp(true);
    SdivBridge::RegisterOnHandshake(@OnSdivHandshake);
}

void OnSdivHandshake(CBasePlayer@ pPlayer)
{
    string id = "my_skill";
    SdivBridge::WidgetDef(pPlayer, id, "frosted", 1.8f, 42.0f, 276.0f, "#4CE0FF", "职业技能监控");
    // 方式 1（推荐）：从独立 .html 文件读取并自动内存缓存（支持 <!-- 注释 --> 与 UTF-8 BOM 自动剥离）
    SdivBridge::WidgetTemplateFromFile(pPlayer, id, "scripts/plugins/MyPlugin/UI/skill.html");
    // 方式 2（极简短模板）：也可直接调用 SdivBridge::WidgetTemplate(pPlayer, id, "<div ...>...</div>");
    SdivBridge::WidgetOpt(pPlayer, id, "show_cd", true, "显示技能冷却条");
}

void PushSkillData(CBasePlayer@ pPlayer, int iEnergy, float flCdRem, float flCdMax)
{
    array<string> kv;
    kv.insertLast("title=医疗兵 · 圣光");
    kv.insertLast("lvl=LV.5");
    kv.insertLast("energy=" + iEnergy + "/100");
    kv.insertLast("cd=" + formatFloat(flCdRem, "", 0, 1) + "/" + formatFloat(flCdMax, "", 0, 1));
    SdivBridge::WidgetSet(pPlayer, "my_skill", 0.0f, kv);
}
```

> **可视化 HTML/CSS 设计器 & AI 辅助**：
> - 浏览器打开 [tools/widget_studio.html](../../tools/widget_studio.html) 即可实时编辑 HTML/CSS 模板、在 16:9 画布上拖拽定位、模拟 `Home` 开关并一键导出 AngelScript 代码或 AI 提示词。
> - 把 [AI_WIDGET_GUIDE.md](AI_WIDGET_GUIDE.md) + [SvenDivisionBridge.as](SvenDivisionBridge.as) 发给任意 AI，一句话即可生成全境 2 风格面板。

---

## 2. 底层传输与双向热握手规范

- **信道**：`NetworkMessages::TextMsg`（`MSG_ONE` / `MSG_ONE_UNRELIABLE`）
  - `WriteByte(HUD_PRINTCONSOLE)`（`2`）
  - `WriteString("\x01SDIV|" + payload)`
- **单包硬限**：`payload <= 168` 字节（SDK 自动按 UTF-8 字符边界拆包）。
- **双向热握手**：
  1. 服务端向玩家发送 `QueryCvar2("sdiv_proto_ver")`（装有插件且开启桥接时返回 `>= 1` 的数字串，关闭返回 `"0"`）。
  2. 服务端注册 `CClientCommand`：`sdiv_hello <0|ver>` 与 `sdiv_opt <widgetId> <optKey> <0|1>`；客户端通过 `pfnServerCmd` 直发（不被 SvEngine 过滤）。
  3. 激活后服务端回发 `HELLO|<ver>|<serverName>|<caps>` 并触发全部 `RegisterOnHandshake` 回调。

---

## 3. 能力声明（Capabilities）

| 能力标记 | 对应客户端内置能力 |
| :--- | :--- |
| `widgets` | **自定义 2D 面板引擎**（`WTPL` 沙盒 HTML/CSS 模板 + `WBLK` 智能积木） |
| `mobhp` | **怪物头顶 3D 血条与名称**（144Hz 实体跟踪插值，自动隐藏旧版 `healthbarfix.spr`） |
| `dmg` | **世界空间 3D 伤害飘字**（4 种轨迹、暴击/击杀/爆头特效） |
| `wpn` | **准心精准换弹环与弹夹元信息**（`WPN` / `RLD`） |
| `buff` | **主 HUD 底部状态徽章**（`BUFF`） |
| `panel` | **左侧轻量级辅助卡片**（`PANEL`） |
| `radar` | **小地图 16 扇区雷达告警与 Boss 点**（`RADAR`） |
| `pvp` | **PvP 叛变特工红标与血甲同步**（`PVP`） |

---

## 4. 数据包完整速查表

### 4.1 核心与 3D 战斗包
| 包类型 | 格式（`\x01SDIV\|` 之后） | 说明 |
| :--- | :--- | :--- |
| `HELLO` | `HELLO\|<ver>\|<serverName>\|<caps>` | 握手确认与能力声明 |
| `DMG` | `DMG\|<x,y,z>\|<dmg>\|<flags>` | 3D 伤害飘字（`1=暴击`, `2=击杀`, `4=友军`, `8=爆头`） |
| `MOBHP` | `MOBHP\|<entIdx>\|<x,y,z>\|<hp>\|<maxHp>\|<flags>\|<name>` | 怪物头顶 3D 血条（`1=友军`, `2=Boss`, `4=机械`; `hp<=0` 清除） |
| `BUFF` | `BUFF\|<R/D:sec:label;...>` | 主 HUD 底部状态徽章（`sec=-1` 常驻；空串清空） |
| `WPN` / `RLD` | `WPN\|<maxClip>\|<reloadSec>` / `RLD\|<dur>\|<clip>\|<shell>` | 精准弹夹上限与准心 360° 换弹环 |
| `SQLVL` | `SQLVL\|<idx:lvl;...>` | 同步队友等级至 2D 小队栏与目标信息卡 |
| `RADAR` / `PVP` | `RADAR\|...` / `PVP\|...` | 小地图雷达告警 / PvP 叛变特工状态 |

### 4.2 自定义面板包（HTML/CSS 模板 & 智能积木）
| 包类型 | 格式（`\x01SDIV\|` 之后） | 说明 |
| :--- | :--- | :--- |
| `WDEF` | `WDEF\|<id>\|<style>\|<x%>\|<y%>\|<wDp>\|<#accent>\|<title>` | 声明面板容器（`frosted`/`minimal`/`banner`/`frameless`/`frameless_c`，宽 `140~720dp`，上限 10 个） |
| `WTPL` / `WTPL+` | `WTPL\|<id>\|<rmlChunk>` | **沙盒 HTML/RML+CSS 模板**（单面板上限 4096B，SDK 自动分片；支持 `{{key}}` 数据绑定、`opt=`/`if=` 条件显隐） |
| `WBLK` | `WBLK\|<id>\|<type>\|<key>\|<label>\|<#color>\|<extra>` | 可选预制智能积木（与 `WTPL` 二选一，上限 16 块） |
| `WOPT` | `WOPT\|<id>\|<optKey>\|bool\|<0/1>\|<label>` | 声明 `Home` 面板自定义开关（上限 8 个，持久存档并回传 `.sdiv_opt`） |
| `WSET` / `WSET+` | `WSET\|<id>\|<durSec>\|<k1=v1\|...>` | 高频推送数据（`durSec<=0` 常驻；支持 `_accent=#RRGGBB` 动态换色、`_clear=1` 清空） |
| `WCLR` | `WCLR\|<id>` | 0.35s 平滑淡出隐藏指定面板（`*` 立即清空全部） |

---

## 5. `WTPL` 安全沙盒边界（公开客户端安全保证）
- **标签白名单**：仅允许 `<div>`、`<span>`、`<img>`、`<br>`；任何未闭合标签自动闭合，绝不导致 RmlUi 解析崩溃。
- **属性白名单**：仅允许 `class`、`style`、`src`（仅限 `<img>`）、`opt`、`if`；自动剔除所有 `on*` 事件、`data-*`、`id`。
- **图片白名单**：`<img src>` 仅允许 `$backdrop_blur`、`$wpn_icon:<武器名>`、`../icons/<内置图标>.tga`，严禁任意本地磁盘或网络路径。
- **CSS 白名单**：完整开放 Flexbox、盒模型、边框、背景色、字体大小/粗细/颜色/阴影、`position: relative/absolute`、`transform: rotate(...)`；**强制拦截 `position: fixed`、`z-index`、`pointer-events`、`url()`**，所有面板被严格限制在玩家可控容器内（最大 `720×540dp`），玩家随时可在 `Home` 一键关闭、缩放或拖拽。
