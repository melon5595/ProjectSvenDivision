# ProjectSvenDivision Open Server Bridge Protocol (v1)

> **开放服务端桥接协议**：任何 *Sven Co-op* 服务器只需引入单文件 [SvenDivisionBridge.as](SvenDivisionBridge.as)（或在 Metamod / AngelScript 中发送同等文本包），即可为装有 **ProjectSvenDivision** 的玩家原生驱动《全境封锁 2》风格的 3D 怪物血条、3D 伤害飘字、Boss 血条与伤害榜、命中反馈条、XP/连杀系统、武器属性卡以及自定义战术卡片。
>
> **零副作用保证**：服务端通过 `QueryCvar2("sdiv_proto_ver")` 自动探测客户端；未安装 `SvenDivision.dll` 的普通玩家**不会收到任何额外网络包，控制台零刷屏**。

---

## 1. 5 分钟快速接入（AngelScript）

将 [SvenDivisionBridge.as](SvenDivisionBridge.as) 复制到你的插件目录并在主插件中引入：

```angelscript
#include "SvenDivisionBridge"

void PluginInit()
{
    g_Module.ScriptInfo.SetAuthor("YourName");

    // 参数1：服务器显示名（显示在玩家 Home -> 服务端桥接 状态栏）
    // 参数2：本服实际启用的能力列表（客户端自由拖拽会自动只展示你声明的模块！）
    SdivBridge::Init("MyCoopServer", "boss,hit,dmg,mobhp,panel");

    g_Hooks.RegisterHook(Hooks::Player::ClientPutInServer, @OnPutInServer);
    g_Hooks.RegisterHook(Hooks::Player::ClientDisconnect, @OnDisconnect);
}

HookReturnCode OnPutInServer(CBasePlayer@ pPlayer)
{
    SdivBridge::OnClientPutInServer(pPlayer);
    return HOOK_CONTINUE;
}

HookReturnCode OnDisconnect(CBasePlayer@ pPlayer)
{
    SdivBridge::OnClientDisconnect(pPlayer);
    return HOOK_CONTINUE;
}
```

在你的战斗逻辑里直接一行调用：

```angelscript
// 3D 伤害飘字（支持暴击 / 击杀 / 爆头特效与 4 种运动轨迹）
SdivBridge::SendDamagePop(pAttacker, vecHitPos, iDamage, SdivBridge::DMG_HEAVY);

// 怪物头顶 3D 血条（客户端自动平滑追踪实体移动并处理遮挡）
SdivBridge::SendMobHp(pAttacker, pMob.entindex(), pMob.pev.origin + Vector(0, 0, 72), iHp, iMaxHp, 0, "Gargantua");

// 顶部 Boss 血条 + Top 3 伤害排行
SdivBridge::SendBoss(pPlayer, 0, 1, "[FURY]", "Gargantua Prime", iHp, iMaxHp);
SdivBridge::SendBossRank(pPlayer, "Alice:4820;Bob:2190;Charlie:1040");

// 自定义左侧毛玻璃战术卡片（波次 / 饥饿度 / 任务进度等任意玩法！）
SdivBridge::SendPanel(pPlayer, "WaveInfo", 3, 5.0f, 255, 140, 24, "WAVE 4 / 10\nRemaining: 12 Hostiles");
```

---

## 2. 底层传输规范（适用于 C++ Metamod / 其他语言）

- **信道**：`NetworkMessages::TextMsg`（`MSG_ONE` 或 `MSG_ONE_UNRELIABLE`）
  - `WriteByte(HUD_PRINTCONSOLE)`（值为 `2`）
  - `WriteString("\x01SDIV|" + payload)`
- **单包长度硬限**：`payload` 不得超过 **168 字节**（含 6 字节前缀与结束符共 `176 < 192` 字节 GoldSrc UserMsg 上限），切分 UTF-8 时务必按字符边界截断。
- **字段分隔**：竖线 `|` 分隔字段；字段内容中的 `|` 替换为 `/`，多行文本用 `~` 代表换行。
- **双向热握手**：
  1. 服务端向新玩家发送 `QueryCvar2` 查询客户端 CVar `sdiv_proto_ver`（装有插件且开启桥接时返回 `"1"`，否则返回 `"0"` 或 `"Bad CVAR request"`）。
  2. 服务端注册客户端命令 `sdiv_hello <0|1>`：当玩家在游戏内热开关总开关或桥接开关时，客户端会自动发送 `.sdiv_hello 0/1` 通知服务端。
  3. 激活后服务端回发一条可靠包 `HELLO`。

---

## 3. 握手与能力声明（Capabilities）

```text
HELLO|<protoVer>|<serverName>|<capabilities>
```

示例：
```text
HELLO|1|MyCoopServer|boss,hit,dmg,mobhp,panel
```

- `protoVer`：协议版本（当前为 `1`）。
- `serverName`：最多 36 字节，将直接展示在玩家 `Home → 服务端桥接` 顶部绿色连接横幅中（如 `已连接服务端桥接 · MyCoopServer (v1)`）。
- `capabilities`（可选，省略或填 `*` 表示全开）：逗号分隔的能力清单，客户端会据此**自动隐藏本服未使用的桥接拖拽框**，保持界面干净：

| 能力标记 | 对应客户端模块 |
| :--- | :--- |
| `xp` | 右上角经验条 / 升级光脉 / 连杀计时与明细流 |
| `boss` | 顶部中央多 Boss 血条与 Top 3 伤害榜 |
| `hit` | 屏幕多目标命中反馈血条（支持 1~5 条） |
| `dmg` | 世界空间 3D 伤害飘字 |
| `mobhp` | 怪物头顶 3D 血条与名称 |
| `wpn` | 武器属性/配件装备卡与精准换弹时长 |
| `buff` | 主 HUD 底部自定义状态徽章 |
| `panel` | 左侧通用毛玻璃战术卡片 |
| `radar` | 小地图服务端精准雷达点/Boss 标记 |
| `pvp` | PvP 叛变特工红标与血甲同步 |

---

## 4. 完整数据包速查表

| 包类型 | 格式（`\x01SDIV\|` 之后） | 说明 |
| :--- | :--- | :--- |
| `HELLO` | `HELLO\|<ver>\|<serverName>\|<caps>` | 握手确认与能力声明 |
| `DMG` | `DMG\|<x,y,z>\|<dmg>\|<flags>` | 3D 伤害飘字（`flags`: `1=重击/暴击`, `2=击杀`, `4=友军`, `8=爆头`） |
| `MOBHP` | `MOBHP\|<entIdx>\|<x,y,z>\|<hp>\|<maxHp>\|<flags>\|<name>` | 怪物头顶 3D 血条（`flags`: `1=友军`, `2=Boss`, `4=机械`；`hp<=0` 立即清除） |
| `BOSS` | `BOSS\|<idx 0..2>\|<total 1..3>\|<affix>\|<name>\|<hp>\|<maxHp>` | 顶部 Boss 血条（`total=0` 清空） |
| `BRANK` | `BRANK\|<name1:dmg1;name2:dmg2;name3:dmg3>` | Boss Top 3 伤害排行 |
| `BOSSCLR` | `BOSSCLR` | 立即淡出清空 Boss 血条 |
| `HIT` | `HIT\|<idx 0..4>\|<total 1..5>\|<flags>\|<affix>\|<name>\|<hp>\|<maxHp>\|<lastDmg>\|<extra>` | 屏幕命中血条（`flags`: `1=已击杀`, `2=友军`, `4=破坏物`, `8=无敌`） |
| `HITCLR` | `HITCLR` | 立即淡出清空命中血条 |
| `XP` | `XP\|<prestige>\|<level>\|<xp>\|<xpNeed>\|<deltaXp>\|<leveledUp>\|<multBadge>` | 经验进度、实时增量与升级横幅 |
| `STK` | `STK\|<count>\|<tier 0..4>\|<tierName>\|<remainSec>\|<maxSec>\|<addPt>\|<mult>\|<flash>` | 连杀倒计时条与倍率 |
| `KILL` | `KILL\|<seq>\|<mob>\|<tag1/tag2>\|<pts>` | 连杀逐条明细 |
| `SUM` | `SUM\|<kills>\|<basePts>\|<mult>\|<score>\|<totalXp>\|<durSec>` | 连杀结束结算卡 |
| `ACT` | `ACT\|<kind>\|<text>` | 右上角行为加分流（`kind`: `heal` / `dodge` / `bonus` / `info`） |
| `BUFF` | `BUFF\|<R/D:sec:label;...>` | 主 HUD 底部状态徽章（`sec=-1` 常驻；空串清空） |
| `WPNSPEC` | `WPNSPEC\|<rawName>\|<cat>\|<dmg>\|<rpm>\|<clip>\|<range>\|<rld>\|<dep>\|<recoil>\|<spread>\|<attCnt>` | 切枪武器属性卡 |
| `WPNATT` | `WPNATT\|<att1;att2;...>` | 武器已装配件标签 |
| `WPN` | `WPN\|<maxClip>\|<reloadSec>` | 同步当前武器精确弹夹上限与换弹时长 |
| `RLD` | `RLD\|<durSec>\|<maxClip>\|<isShell 0/1>` | 通知精确换弹动画启动（驱动准心 360° 换弹环） |
| `PANEL` | `PANEL\|<slotId>\|<ch>\|<durSec>\|<r,g,b>\|<line1~line2>` | 通用左侧毛玻璃战术卡片 |
| `PANEL+` | `PANEL+\|<slotId>\|<moreText>` | 卡片超长续包 |
| `PANELCLR` | `PANELCLR\|<slotId>` | 立即关闭指定 `slotId` 卡片 |
| `SQLVL` | `SQLVL\|<idx:lvl;idx2:lvl2>` | 同步队友等级至 2D 小队栏与目标信息卡 |
| `RADAR` | `RADAR\|<farMask16>\|<nearMask8>\|<inConflict 0/1>\|<dx,dy;...>` | 小地图 16 扇区雷达告警与 Boss 偏移（米） |
| `PVP` | `PVP\|<active 0/1>\|<idx:hp:ap;...>` | PvP 叛变特工敌对列表与实时血甲 |
