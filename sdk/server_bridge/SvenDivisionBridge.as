// ============================================================================
// SvenDivisionBridge.as — ProjectSvenDivision Open Server Bridge SDK
// ============================================================================
// Standalone, zero-dependency, ZERO-PRECACHE Sven Co-op AngelScript helper for
// ANY server wishing to drive ProjectSvenDivision's Division 2 client HUD:
//   - Plug-and-play 3D Floating Damage Numbers (EnableAutoWorldDmg) — NO sprites!
//   - Plug-and-play 3D Overhead Monster HP Bars (EnableAutoMobHp)  — NO sprites!
//   - Sandboxed HTML/RML+CSS Custom Widgets (WidgetDef + WidgetTemplate + WidgetSet)
//   - Optional Smart Building Blocks (WidgetBlock) + Player Home Toggles (WidgetOpt)
//   - Main-HUD Buff Badges (SendBuffs), Reload Ring (SendReload/SendWeaponMeta)
//
// Zero Impact on Vanilla Clients:
//   On connect, the server probes client CVar "sdiv_proto_ver" via QueryCvar2.
//   Players WITHOUT ProjectSvenDivision installed receive ZERO bridge packets
//   and download ZERO extra files.
//
// Quick Start (2 lines for 3D Damage Numbers + 3D Monster HP Bars!):
//   #include "SvenDivisionBridge"
//   void PluginInit() {
//       SdivBridge::Init("MyServer", "mobhp,dmg,widgets");
//       SdivBridge::EnableAutoWorldDmg(true);
//       SdivBridge::EnableAutoMobHp(true);
//       // Optional: register your own v2 building-block widgets
//       // SdivBridge::RegisterOnHandshake(@MyInitWidgets);
//   }
// ============================================================================

namespace SdivBridge {

const string CVAR_PROTO    = "sdiv_proto_ver";
const int    REQ_ID_BASE   = 915000;
const int    PROTO_VERSION = 2;
const string WIRE_PREFIX   = "\x01SDIV|";
const uint   MAX_PAYLOAD   = 168; // 6-byte prefix + 168 + '\0' + 1-byte dest < 192B GoldSrc limit

// Bitflags for SendDamagePop()
const int DMG_NORMAL   = 0;
const int DMG_HEAVY    = 1; // bit 0: crit / heavy hit (>33% maxHP)
const int DMG_KILL     = 2; // bit 1: killing blow (red burst)
const int DMG_ALLY     = 4; // bit 2: friendly / heal
const int DMG_HEADSHOT = 8; // bit 3: headshot

// Bitflags for SendMobHp()
const int MOB_HOSTILE = 0;
const int MOB_ALLY    = 1; // bit 0: friendly NPC (green/cyan bar)
const int MOB_BOSS    = 2; // bit 1: boss / elite (wider golden bar)
const int MOB_MACHINE = 4; // bit 2: mechanical / turret

funcdef void OnHandshakeFunc(CBasePlayer@ pPlayer);
funcdef void OnWidgetOptFunc(CBasePlayer@ pPlayer, const string&in szWidgetId, const string&in szOptKey, bool bVal);

string g_szServerName = "SvenCoop";
string g_szCaps       = "widgets";
array<bool> g_aryActive(33, false);
array<int>  g_aryVer(33, 0);
array<OnHandshakeFunc@> g_aryHandshakeCbs;
array<OnWidgetOptFunc@> g_aryWidgetOptCbs;
bool g_bInited = false;
bool g_bAutoWorldDmg = false;
bool g_bAutoMobHp    = false;
bool g_bCombatHooked = false;
dictionary g_dicHeadshotAt;
dictionary g_dicTplCache;
CClientCommand@ g_pCmdHello = null;
CClientCommand@ g_pCmdOpt = null;

void RegisterOnHandshake(OnHandshakeFunc@ pCb)
{
	if(pCb !is null) g_aryHandshakeCbs.insertLast(@pCb);
}

void RegisterOnWidgetOpt(OnWidgetOptFunc@ pCb)
{
	if(pCb !is null) g_aryWidgetOptCbs.insertLast(@pCb);
}

void EnsureCap(const string&in szCap)
{
	if(g_szCaps == "*" || szCap.IsEmpty()) return;
	if(g_szCaps.IsEmpty()) { g_szCaps = szCap; return; }
	string szCheck = "," + g_szCaps + ",";
	if(szCheck.Find("," + szCap + ",") == String::INVALID_INDEX)
		g_szCaps += "," + szCap;
}

void EnsureSlot(int iIdx)
{
	if(iIdx < 1) return;
	while(int(g_aryActive.length()) <= iIdx)
	{
		g_aryActive.insertLast(false);
		g_aryVer.insertLast(0);
	}
}

string Sanitize(const string&in szIn, bool bKeepLines = false)
{
	if(szIn.IsEmpty()) return "";
	string szOut = szIn;
	szOut.Replace("|", "/");
	szOut.Replace("\r", "");
	if(bKeepLines) szOut.Replace("\n", "~");
	else szOut.Replace("\n", " ");
	return szOut;
}

string TruncateUtf8(const string&in szIn, uint iMaxBytes)
{
	uint iLen = szIn.Length();
	if(iLen <= iMaxBytes) return szIn;
	uint iCut = iMaxBytes;
	while(iCut > 0)
	{
		uint8 ch = szIn[iCut];
		if((ch & 0xC0) != 0x80) break;
		iCut--;
	}
	return szIn.SubString(0, iCut);
}

bool IsActive(CBasePlayer@ pPlayer)
{
	if(pPlayer is null || !pPlayer.IsConnected() || (pPlayer.pev.flags & FL_FAKECLIENT) != 0)
		return false;
	int iIdx = pPlayer.entindex();
	if(iIdx < 1 || iIdx >= int(g_aryActive.length()))
		return false;
	return g_aryActive[uint(iIdx)];
}

void SendRaw(CBasePlayer@ pPlayer, const string&in szPayload, bool bReliable = false)
{
	if(!IsActive(pPlayer) || szPayload.IsEmpty())
		return;
	string szSafe = TruncateUtf8(szPayload, MAX_PAYLOAD);
	NetworkMessage m(bReliable ? MSG_ONE : MSG_ONE_UNRELIABLE, NetworkMessages::TextMsg, pPlayer.edict());
		m.WriteByte(HUD_PRINTCONSOLE);
		m.WriteString(WIRE_PREFIX + szSafe);
	m.End();
}

void SendHello(CBasePlayer@ pPlayer)
{
	if(!IsActive(pPlayer)) return;
	string szHello = "HELLO|" + PROTO_VERSION + "|" + TruncateUtf8(Sanitize(g_szServerName), 36);
	if(!g_szCaps.IsEmpty())
		szHello += "|" + TruncateUtf8(Sanitize(g_szCaps), 80);
	SendRaw(pPlayer, szHello, true);
}

void SetActive(CBasePlayer@ pPlayer, int iVer)
{
	if(pPlayer is null) return;
	int iIdx = pPlayer.entindex();
	if(iIdx < 1) return;
	EnsureSlot(iIdx);

	bool bEnable = (iVer > 0);
	g_aryActive[uint(iIdx)] = bEnable;
	g_aryVer[uint(iIdx)] = bEnable ? iVer : 0;

	if(bEnable)
	{
		SendHello(pPlayer);
		for(uint i = 0; i < g_aryHandshakeCbs.length(); ++i)
		{
			if(g_aryHandshakeCbs[i] !is null)
				g_aryHandshakeCbs[i](pPlayer);
		}
	}
}

void ProbePlayer(CBasePlayer@ pPlayer)
{
	if(pPlayer is null || !pPlayer.IsConnected() || (pPlayer.pev.flags & FL_FAKECLIENT) != 0)
		return;
	NetworkMessage m(MSG_ONE, NetworkMessages::NetworkMessageType(58), pPlayer.edict());
		m.WriteLong(REQ_ID_BASE + pPlayer.entindex());
		m.WriteString(CVAR_PROTO);
	m.End();
}

void ProbeAllOnline()
{
	for(int i = 1; i <= g_Engine.maxClients; ++i)
	{
		CBasePlayer@ pPlayer = g_PlayerFuncs.FindPlayerByIndex(i);
		if(pPlayer !is null && pPlayer.IsConnected())
			ProbePlayer(pPlayer);
	}
}

void OnClientPutInServer(CBasePlayer@ pPlayer)
{
	if(pPlayer is null) return;
	int iIdx = pPlayer.entindex();
	EnsureSlot(iIdx);
	g_aryActive[uint(iIdx)] = false;
	g_aryVer[uint(iIdx)] = 0;
	ProbePlayer(pPlayer);
	g_Scheduler.SetTimeout("SdivBridgeProbeDelayed", 0.9f, EHandle(pPlayer));
}

void OnClientDisconnect(CBasePlayer@ pPlayer)
{
	if(pPlayer is null) return;
	int iIdx = pPlayer.entindex();
	if(iIdx >= 1 && iIdx < int(g_aryActive.length()))
	{
		g_aryActive[uint(iIdx)] = false;
		g_aryVer[uint(iIdx)] = 0;
	}
}

HookReturnCode HookPutInServer(CBasePlayer@ pPlayer)
{
	OnClientPutInServer(pPlayer);
	return HOOK_CONTINUE;
}

HookReturnCode HookDisconnect(CBasePlayer@ pPlayer)
{
	OnClientDisconnect(pPlayer);
	return HOOK_CONTINUE;
}

HookReturnCode HookMapChange()
{
	g_dicHeadshotAt.deleteAll();
	return HOOK_CONTINUE;
}

HookReturnCode OnQueryCvar2(CBasePlayer@ pPlayer, int requestId, const string&in cvarName, const string&in value)
{
	if(pPlayer is null || cvarName != CVAR_PROTO)
		return HOOK_CONTINUE;
	int iVer = atoi(value);
	SetActive(pPlayer, iVer);
	return HOOK_CONTINUE;
}

void OnCmdHello(const CCommand@ pArgs)
{
	CBasePlayer@ pPlayer = g_ConCommandSystem.GetCurrentPlayer();
	if(pPlayer is null || !pPlayer.IsConnected()) return;
	int iVer = (pArgs.ArgC() >= 2) ? atoi(pArgs.Arg(1)) : 2;
	SetActive(pPlayer, iVer);
}

void OnCmdWidgetOpt(const CCommand@ pArgs)
{
	CBasePlayer@ pPlayer = g_ConCommandSystem.GetCurrentPlayer();
	if(pPlayer is null || !pPlayer.IsConnected() || pArgs.ArgC() < 4) return;
	string szId = pArgs.Arg(1);
	string szOpt = pArgs.Arg(2);
	bool bVal = (atoi(pArgs.Arg(3)) != 0);
	for(uint i = 0; i < g_aryWidgetOptCbs.length(); ++i)
	{
		if(g_aryWidgetOptCbs[i] !is null)
			g_aryWidgetOptCbs[i](pPlayer, szId, szOpt, bVal);
	}
}

// Call once inside your plugin's PluginInit().
// szCapabilities: comma-separated list from: dmg,mobhp,wpn,buff,panel,radar,pvp,widgets (or "*" for all)
void Init(const string&in szServerName, const string&in szCapabilities = "widgets")
{
	g_szServerName = szServerName.IsEmpty() ? "SvenCoop" : szServerName;
	g_szCaps = szCapabilities.IsEmpty() ? "widgets" : szCapabilities;
	if(g_bInited) return;
	g_bInited = true;

	g_Hooks.RegisterHook(Hooks::Player::ClientPutInServer, @HookPutInServer);
	g_Hooks.RegisterHook(Hooks::Player::ClientDisconnect, @HookDisconnect);
	g_Hooks.RegisterHook(Hooks::Player::QueryCvar2, @OnQueryCvar2);
	g_Hooks.RegisterHook(Hooks::Game::MapChange, @HookMapChange);
	@g_pCmdHello = CClientCommand("sdiv_hello", "ProjectSvenDivision Open Bridge handshake", @OnCmdHello);
	@g_pCmdOpt = CClientCommand("sdiv_opt", "ProjectSvenDivision v2 widget option feedback", @OnCmdWidgetOpt);
	g_Scheduler.SetTimeout("SdivBridgeProbeAll", 1.0f);
}

// =========================================================================
// Plug-and-Play Built-in 3D Modules (ZERO sprites / ZERO precache!)
//   Call EnableAutoWorldDmg(true) and/or EnableAutoMobHp(true) in PluginInit().
//   Only players running SvenDivision.dll receive compact wire packets;
//   vanilla players download nothing and see zero overhead.
// =========================================================================

string ResolveMonsterDisplayName(CBaseMonster@ pMob)
{
	if(pMob is null) return "";
	string szName = pMob.m_FormattedName;
	if(!szName.IsEmpty()) return szName;
	string szCls = string(pMob.pev.classname);
	if(szCls.StartsWith("monster_") && szCls.Length() > 8)
		return szCls.SubString(8);
	return szCls;
}

void EnsureCombatHooks()
{
	if(g_bCombatHooked) return;
	g_bCombatHooked = true;
	g_Hooks.RegisterHook(Hooks::Monster::MonsterTraceAttack, @OnAutoTraceAttack);
	g_Hooks.RegisterHook(Hooks::Monster::MonsterTakeDamage, @OnAutoMonsterTakeDamage);
	g_Hooks.RegisterHook(Hooks::Monster::MonsterKilled, @OnAutoMonsterKilled);
}

void EnableAutoWorldDmg(bool bEnable)
{
	g_bAutoWorldDmg = bEnable;
	if(bEnable)
	{
		EnsureCap("dmg");
		EnsureCombatHooks();
	}
}

void EnableAutoMobHp(bool bEnable)
{
	g_bAutoMobHp = bEnable;
	if(bEnable)
	{
		EnsureCap("mobhp");
		EnsureCombatHooks();
	}
}

HookReturnCode OnAutoTraceAttack(CBaseMonster@ pMonster, entvars_t@ pevAttacker, float flDamage,
                                 Vector vecDir, const TraceResult& in ptr, int bitDamageType)
{
	if(!g_bAutoWorldDmg || pMonster is null || pevAttacker is null)
		return HOOK_CONTINUE;
	if(ptr.iHitgroup != HITGROUP_HEAD)
		return HOOK_CONTINUE;
	CBaseEntity@ pAtkEnt = g_EntityFuncs.Instance(pevAttacker);
	CBasePlayer@ pPlayer = cast<CBasePlayer@>(pAtkEnt);
	if(pPlayer is null || !IsActive(pPlayer))
		return HOOK_CONTINUE;
	g_dicHeadshotAt["" + pPlayer.entindex() + ":" + pMonster.entindex()] = g_Engine.time;
	return HOOK_CONTINUE;
}

HookReturnCode OnAutoMonsterTakeDamage(DamageInfo@ info)
{
	if((!g_bAutoWorldDmg && !g_bAutoMobHp) || info is null || info.pVictim is null)
		return HOOK_CONTINUE;
	if(info.flDamage <= 0.0f)
		return HOOK_CONTINUE;

	CBaseMonster@ pMob = cast<CBaseMonster@>(info.pVictim);
	if(pMob is null || pMob.IsPlayer())
		return HOOK_CONTINUE;

	CBasePlayer@ pAttacker = cast<CBasePlayer@>(info.pAttacker);
	float flMaxHp = (pMob.pev.max_health > 0.0f) ? pMob.pev.max_health : pMob.pev.health;
	if(flMaxHp < 1.0f) flMaxHp = 1.0f;
	float flPostHp = pMob.pev.health - info.flDamage;
	if(flPostHp < 0.0f) flPostHp = 0.0f;

	// 1. 3D Floating Damage Number (sent to attacker)
	if(g_bAutoWorldDmg && pAttacker !is null && IsActive(pAttacker))
	{
		int iDmg = int(info.flDamage + 0.5f);
		if(iDmg > 0)
		{
			int iFlags = DMG_NORMAL;
			if(info.flDamage >= flMaxHp * 0.33f) iFlags |= DMG_HEAVY;
			if(flPostHp <= 0.0f) iFlags |= DMG_KILL;
			if(pAttacker.IRelationship(pMob) < R_NO) iFlags |= DMG_ALLY;

			string szHsKey = "" + pAttacker.entindex() + ":" + pMob.entindex();
			float flHsAt = 0.0f;
			if(g_dicHeadshotAt.get(szHsKey, flHsAt))
			{
				g_dicHeadshotAt.delete(szHsKey);
				float flNow = g_Engine.time;
				if(flNow >= flHsAt && (flNow - flHsAt) <= 0.25f)
					iFlags |= DMG_HEADSHOT;
			}

			Vector vecHit = pMob.Center();
			vecHit.z += (pMob.pev.maxs.z - pMob.pev.mins.z) * 0.25f;
			SendDamagePop(pAttacker, vecHit, iDmg, iFlags);
		}
	}

	// 2. 3D Overhead Monster HP Bar (sent to attacker & nearby active SDIV players; client interpolates at 144Hz)
	if(g_bAutoMobHp)
	{
		int iMobIdx = pMob.entindex();
		int iHp = int(flPostHp + 0.5f);
		int iMax = int(flMaxHp + 0.5f);
		if(iMax < iHp) iMax = iHp;
		Vector vecHead = pMob.pev.origin;
		vecHead.z += pMob.pev.maxs.z + 8.0f;
		string szName = ResolveMonsterDisplayName(pMob);
		bool bMachine = (pMob.Classify() == CLASS_MACHINE);
		bool bBoss = (flMaxHp >= 1200.0f);

		for(int i = 1; i <= g_Engine.maxClients; ++i)
		{
			CBasePlayer@ pViewer = g_PlayerFuncs.FindPlayerByIndex(i);
			if(pViewer is null || !IsActive(pViewer))
				continue;
			if(pViewer !is pAttacker && (pViewer.pev.origin - pMob.pev.origin).Length() > 1600.0f)
				continue;
			int iFlags = MOB_HOSTILE;
			if(pViewer.IRelationship(pMob) < R_NO) iFlags |= MOB_ALLY;
			if(bBoss) iFlags |= MOB_BOSS;
			if(bMachine) iFlags |= MOB_MACHINE;
			SendMobHp(pViewer, iMobIdx, vecHead, iHp, iMax, iFlags, szName);
		}
	}

	return HOOK_CONTINUE;
}

HookReturnCode OnAutoMonsterKilled(CBaseMonster@ pMob, CBaseEntity@ pAttacker, int iGib)
{
	if(!g_bAutoMobHp || pMob is null || pMob.IsPlayer())
		return HOOK_CONTINUE;
	int iMobIdx = pMob.entindex();
	for(int i = 1; i <= g_Engine.maxClients; ++i)
	{
		CBasePlayer@ pViewer = g_PlayerFuncs.FindPlayerByIndex(i);
		if(pViewer !is null && IsActive(pViewer))
			ClearMobHp(pViewer, iMobIdx);
	}
	return HOOK_CONTINUE;
}

// ============================== Public Bridge Emitters ==============================

// 1. 3D Floating Damage Number
void SendDamagePop(CBasePlayer@ pPlayer, const Vector&in vecPos, int iDmg, int iFlags = DMG_NORMAL)
{
	if(!IsActive(pPlayer) || iDmg <= 0) return;
	string szMsg = "DMG|" + int(vecPos.x) + "," + int(vecPos.y) + "," + int(vecPos.z)
		+ "|" + iDmg + "|" + iFlags;
	SendRaw(pPlayer, szMsg, false);
}

// 2. Overhead 3D Monster Health Bar (call on hit or ~0.5s tick; client smoothly tracks live entity pos at 144Hz)
void SendMobHp(CBasePlayer@ pPlayer, int iEntIndex, const Vector&in vecHeadPos,
               int iHp, int iMaxHp, int iFlags = MOB_HOSTILE, const string&in szName = "")
{
	if(!IsActive(pPlayer) || iEntIndex <= 0) return;
	string szMsg = "MOBHP|" + iEntIndex + "|"
		+ int(vecHeadPos.x) + "," + int(vecHeadPos.y) + "," + int(vecHeadPos.z)
		+ "|" + iHp + "|" + (iMaxHp > 0 ? iMaxHp : 1) + "|" + iFlags
		+ "|" + TruncateUtf8(Sanitize(szName), 40);
	SendRaw(pPlayer, szMsg, false);
}

void ClearMobHp(CBasePlayer@ pPlayer, int iEntIndex)
{
	if(!IsActive(pPlayer) || iEntIndex <= 0) return;
	SendRaw(pPlayer, "MOBHP|" + iEntIndex + "|0,0,0|0|1|0|", false);
}

// 3. Main-HUD Docked Status Buff Badges
// szPackedBuffs format: "R:16:Gravity;D:-1:Speed" (R=blue/rune, D=orange/buff, -1=permanent; "" clears)
void SendBuffs(CBasePlayer@ pPlayer, const string&in szPackedBuffs)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "BUFF|" + TruncateUtf8(szPackedBuffs, MAX_PAYLOAD - 5), szPackedBuffs.IsEmpty());
}

// 4. Accurate Weapon Clip & Reload Ring Duration
void SendWeaponMeta(CBasePlayer@ pPlayer, int iMaxClip, float flReloadSec)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "WPN|" + iMaxClip + "|" + formatFloat(flReloadSec, "", 0, 2), false);
}

void SendReload(CBasePlayer@ pPlayer, float flDurSec, int iMaxClip, bool bIsShell = false)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "RLD|" + formatFloat(flDurSec, "", 0, 2) + "|" + iMaxClip + "|" + (bIsShell ? 1 : 0), false);
}

// 5. Generic Custom Frosted Tactical Card (fallback / firemode / emergency)
void SendPanel(CBasePlayer@ pPlayer, const string&in szSlotId, int iChannel, float flDuration,
               int iR, int iG, int iB, const string&in szText)
{
	if(!IsActive(pPlayer) || szSlotId.IsEmpty()) return;
	string szSafeSlot = TruncateUtf8(Sanitize(szSlotId), 24);
	string szBody = Sanitize(szText, true);
	string szHeader = "PANEL|" + szSafeSlot + "|" + iChannel + "|"
		+ formatFloat(flDuration, "", 0, 2) + "|" + iR + "," + iG + "," + iB + "|";

	uint iFirstCap = (MAX_PAYLOAD > szHeader.Length()) ? (MAX_PAYLOAD - szHeader.Length()) : 0;
	string szFirst = TruncateUtf8(szBody, iFirstCap);
	SendRaw(pPlayer, szHeader + szFirst, false);

	uint iPos = szFirst.Length();
	string szContHeader = "PANEL+|" + szSafeSlot + "|";
	uint iContCap = (MAX_PAYLOAD > szContHeader.Length()) ? (MAX_PAYLOAD - szContHeader.Length()) : 0;
	int iChunks = 0;
	while(iPos < szBody.Length() && iContCap > 0 && iChunks < 3)
	{
		string szChunk = TruncateUtf8(szBody.SubString(iPos), iContCap);
		if(szChunk.IsEmpty()) break;
		SendRaw(pPlayer, szContHeader + szChunk, false);
		iPos += szChunk.Length();
		iChunks++;
	}
}

void ClearPanel(CBasePlayer@ pPlayer, const string&in szSlotId)
{
	if(!IsActive(pPlayer) || szSlotId.IsEmpty()) return;
	SendRaw(pPlayer, "PANELCLR|" + TruncateUtf8(Sanitize(szSlotId), 24), true);
}

// =========================================================================
// 6. Open Bridge v2 Declarative Building-Block Widgets (Zero C++ Needed!)
//    Server defines custom Division 2 panels in AngelScript; SvenDivision
//    automatically renders them, adds Enable/Scale/Custom Options to Home,
//    adds Free-Drag boxes, and saves preferences per server!
// =========================================================================

// szStyle: "frosted" | "minimal" | "banner" | "frameless" | "frameless_c"
void WidgetDef(CBasePlayer@ pPlayer, const string&in szId, const string&in szStyle,
               float flX, float flY, float flWidthDp, const string&in szAccentHex, const string&in szTitle)
{
	if(!IsActive(pPlayer) || szId.IsEmpty()) return;
	string szMsg = "WDEF|" + TruncateUtf8(Sanitize(szId), 24)
		+ "|" + TruncateUtf8(Sanitize(szStyle), 12)
		+ "|" + formatFloat(flX, "", 0, 1)
		+ "|" + formatFloat(flY, "", 0, 1)
		+ "|" + formatFloat(flWidthDp, "", 0, 0)
		+ "|" + TruncateUtf8(Sanitize(szAccentHex), 10)
		+ "|" + TruncateUtf8(Sanitize(szTitle), 44);
	SendRaw(pPlayer, szMsg, true);
}

// Sends a sandboxed HTML/RML+CSS template (up to 4096B, auto-chunked into WTPL / WTPL+).
// Supports Flexbox, Division 2 utility classes (.u-row/.u-between/.u-bar/.u-fill/.u-pill/.u-dm/...),
// {{key}} / {{key%}} / {{key:cur}} / {{key:max}} / {{cd:sec}} / {{cd:t%}} / {{wpn:wpn}} data bindings,
// and zero-latency opt="<optKey>" / if="<key>" conditional visibility!
void WidgetTemplate(CBasePlayer@ pPlayer, const string&in szId, const string&in szRml)
{
	if(!IsActive(pPlayer) || szId.IsEmpty() || szRml.IsEmpty()) return;
	string szSafeId = TruncateUtf8(Sanitize(szId), 24);
	string szClean = szRml;
	szClean.Replace("|", "/");
	szClean.Replace("\r", " ");
	szClean.Replace("\n", " ");
	szClean.Replace("\t", " ");
	int iGuard = 0;
	while(szClean.Find("  ") != String::INVALID_INDEX && iGuard < 16)
	{
		szClean.Replace("  ", " ");
		++iGuard;
	}
	if(szClean.Length() > 4096) szClean = TruncateUtf8(szClean, 4096);

	uint iOff = 0;
	uint iTotal = szClean.Length();
	bool bFirst = true;
	while(iOff < iTotal)
	{
		string szHead = (bFirst ? "WTPL|" : "WTPL+|") + szSafeId + "|";
		uint iCap = (MAX_PAYLOAD > szHead.Length()) ? (MAX_PAYLOAD - szHead.Length()) : 0;
		if(iCap == 0) break;
		uint iRem = iTotal - iOff;
		string szTail = (iRem > iCap) ? szClean.SubString(iOff, iCap) : szClean.SubString(iOff, iRem);
		if(iRem > iCap) szTail = TruncateUtf8(szTail, iCap);
		if(szTail.IsEmpty()) break;
		SendRaw(pPlayer, szHead + szTail, true);
		iOff += szTail.Length();
		bFirst = false;
	}
}

void ClearTemplateCache()
{
	g_dicTplCache.deleteAll();
}

// Reads an external .html template from scripts/plugins/store/... (cached in RAM; strips BOM & HTML comments)
string LoadTemplateFile(const string&in szPath, bool bForceReload = false)
{
	if(szPath.IsEmpty()) return "";
	if(!bForceReload && g_dicTplCache.exists(szPath))
		return string(g_dicTplCache[szPath]);

	File@ pFile = g_FileSystem.OpenFile(szPath, OpenFile::READ);
	if(pFile is null || !pFile.IsOpen()) return "";

	string szRaw = "";
	bool bFirstLine = true;
	while(!pFile.EOFReached())
	{
		string szLine = "";
		pFile.ReadLine(szLine);
		if(bFirstLine)
		{
			bFirstLine = false;
			if(szLine.Length() >= 3 && uint8(szLine[0]) == 0xEF && uint8(szLine[1]) == 0xBB && uint8(szLine[2]) == 0xBF)
				szLine = (szLine.Length() > 3) ? szLine.SubString(3) : "";
		}
		if(!szLine.IsEmpty())
		{
			if(!szRaw.IsEmpty()) szRaw += " ";
			szRaw += szLine;
		}
	}
	pFile.Close();

	int iCmtGuard = 0;
	while(iCmtGuard < 32)
	{
		uint iStart = szRaw.Find("<!--");
		if(iStart == String::INVALID_INDEX) break;
		uint iEnd = szRaw.Find("-->", iStart + 4);
		if(iEnd == String::INVALID_INDEX)
		{
			szRaw = (iStart > 0) ? szRaw.SubString(0, iStart) : "";
			break;
		}
		string szLeft = (iStart > 0) ? szRaw.SubString(0, iStart) : "";
		string szRight = (iEnd + 3 < szRaw.Length()) ? szRaw.SubString(iEnd + 3) : "";
		szRaw = szLeft + " " + szRight;
		++iCmtGuard;
	}

	szRaw.Replace("|", "/");
	szRaw.Replace("\r", " ");
	szRaw.Replace("\n", " ");
	szRaw.Replace("\t", " ");
	int iSpGuard = 0;
	while(szRaw.Find("  ") != String::INVALID_INDEX && iSpGuard < 16)
	{
		szRaw.Replace("  ", " ");
		++iSpGuard;
	}
	szRaw.Trim();
	g_dicTplCache[szPath] = szRaw;
	return szRaw;
}

bool WidgetTemplateFromFile(CBasePlayer@ pPlayer, const string&in szId, const string&in szPath, bool bForceReload = false)
{
	if(!IsActive(pPlayer) || szId.IsEmpty() || szPath.IsEmpty()) return false;
	string szTpl = LoadTemplateFile(szPath, bForceReload);
	if(szTpl.IsEmpty()) return false;
	WidgetTemplate(pPlayer, szId, szTpl);
	return true;
}

// szType: "hdr" | "text" | "bar" | "meter" | "wpnicon" | "grid" | "hero" | "feed" | "kv" | "pills" | "tagrow" | "row2" | "list" | "timer" | "sep"
void WidgetBlock(CBasePlayer@ pPlayer, const string&in szId, const string&in szType,
                 const string&in szKey, const string&in szLabel,
                 const string&in szColorHex = "", const string&in szExtra = "")
{
	if(!IsActive(pPlayer) || szId.IsEmpty()) return;
	string szMsg = "WBLK|" + TruncateUtf8(Sanitize(szId), 24)
		+ "|" + TruncateUtf8(Sanitize(szType), 10)
		+ "|" + TruncateUtf8(Sanitize(szKey), 20)
		+ "|" + TruncateUtf8(Sanitize(szLabel, true), 48)
		+ "|" + TruncateUtf8(Sanitize(szColorHex), 10)
		+ "|" + TruncateUtf8(Sanitize(szExtra), 36);
	SendRaw(pPlayer, szMsg, true);
}

// Declares a boolean player toggle in Home -> Server Bridge under this widget's card
void WidgetOpt(CBasePlayer@ pPlayer, const string&in szId, const string&in szOptKey,
               bool bDefault, const string&in szLabel)
{
	if(!IsActive(pPlayer) || szId.IsEmpty() || szOptKey.IsEmpty()) return;
	string szMsg = "WOPT|" + TruncateUtf8(Sanitize(szId), 24)
		+ "|" + TruncateUtf8(Sanitize(szOptKey), 20)
		+ "|bool|" + (bDefault ? 1 : 0)
		+ "|" + TruncateUtf8(Sanitize(szLabel), 48);
	SendRaw(pPlayer, szMsg, true);
}

// Pushes live key=value data (flDurSec <= 0 means persistent until WidgetClear)
void WidgetSet(CBasePlayer@ pPlayer, const string&in szId, float flDurSec, const array<string>&in aryKvPairs, bool bReliable = false)
{
	if(!IsActive(pPlayer) || szId.IsEmpty()) return;
	string szSafeId = TruncateUtf8(Sanitize(szId), 24);
	string szHead = "WSET|" + szSafeId + "|" + formatFloat(flDurSec, "", 0, 1);
	string szContHead = "WSET+|" + szSafeId;
	string szBuf = szHead;
	bool bSentFirst = false;

	for(uint i = 0; i < aryKvPairs.length(); ++i)
	{
		string szItem = aryKvPairs[i];
		if(szItem.IsEmpty()) continue;
		if(szBuf.Length() + 1 + szItem.Length() > MAX_PAYLOAD)
		{
			if(bSentFirst || szBuf.Length() > szHead.Length())
			{
				SendRaw(pPlayer, szBuf, bReliable);
				bSentFirst = true;
				szBuf = szContHead;
			}
			uint iCap = (MAX_PAYLOAD > szBuf.Length() + 1) ? (MAX_PAYLOAD - szBuf.Length() - 1) : 0;
			if(szItem.Length() > iCap) szItem = TruncateUtf8(szItem, iCap);
		}
		if(!szItem.IsEmpty()) szBuf += "|" + szItem;
	}
	SendRaw(pPlayer, szBuf, bReliable);
}

void WidgetClear(CBasePlayer@ pPlayer, const string&in szId)
{
	if(!IsActive(pPlayer) || szId.IsEmpty()) return;
	SendRaw(pPlayer, "WCLR|" + TruncateUtf8(Sanitize(szId), 24), true);
}

} // namespace SdivBridge

// Global scheduler forwarders (required by Sven Co-op AngelScript string SetTimeout)
void SdivBridgeProbeDelayed(EHandle hPlayer)
{
	CBasePlayer@ pPlayer = cast<CBasePlayer@>(hPlayer.GetEntity());
	if(pPlayer is null || !pPlayer.IsConnected()) return;
	if(SdivBridge::IsActive(pPlayer))
	{
		SdivBridge::SendHello(pPlayer);
		for(uint i = 0; i < SdivBridge::g_aryHandshakeCbs.length(); ++i)
		{
			if(SdivBridge::g_aryHandshakeCbs[i] !is null)
				SdivBridge::g_aryHandshakeCbs[i](pPlayer);
		}
	}
	else
	{
		SdivBridge::ProbePlayer(pPlayer);
	}
}

void SdivBridgeProbeAll()
{
	SdivBridge::ProbeAllOnline();
}
