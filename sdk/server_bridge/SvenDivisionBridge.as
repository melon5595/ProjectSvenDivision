// ============================================================================
// SvenDivisionBridge.as — ProjectSvenDivision Open Server Bridge SDK (v1)
// ============================================================================
// Standalone, zero-dependency Sven Co-op AngelScript helper for ANY server
// wishing to drive ProjectSvenDivision's Division 2 client HUD modules:
//   - 3D Floating Damage Numbers (DMG) & Overhead 3D Monster HP Bars (MOBHP)
//   - Top-Center Boss Health Bars & Top-3 DPS Ranking (BOSS / BRANK)
//   - Multi-Target Hit Feedback Bars (HIT)
//   - XP / Prestige / Killstreak / Kill Feed / Buff Badges (XP / STK / KILL / BUFF)
//   - Weapon Gear Cards & Accurate Reload Ring Duration (WPNSPEC / WPN / RLD)
//   - Custom Frosted Tactical Cards (PANEL / PANELCLR)
//
// Zero Impact on Vanilla Clients:
//   On connect, the server probes client CVar "sdiv_proto_ver" via QueryCvar2.
//   Players WITHOUT ProjectSvenDivision installed receive ZERO bridge packets.
//
// Quick Start (in your own Sven Co-op plugin):
//   #include "SvenDivisionBridge"
//   void PluginInit() {
//       SdivBridge::Init("MyServer", "boss,hit,dmg,mobhp,panel");
//       g_Hooks.RegisterHook(Hooks::Player::ClientPutInServer, @MyOnPutInServer);
//       g_Hooks.RegisterHook(Hooks::Player::ClientDisconnect, @MyOnDisconnect);
//   }
//   HookReturnCode MyOnPutInServer(CBasePlayer@ pPlayer) {
//       SdivBridge::OnClientPutInServer(pPlayer);
//       return HOOK_CONTINUE;
//   }
//   HookReturnCode MyOnDisconnect(CBasePlayer@ pPlayer) {
//       SdivBridge::OnClientDisconnect(pPlayer);
//       return HOOK_CONTINUE;
//   }
//   // Then anywhere (e.g. TakeDamage):
//   //   SdivBridge::SendDamagePop(pAttacker, vecHitPos, iDmg, SdivBridge::DMG_CRIT);
//   //   SdivBridge::SendMobHp(pAttacker, pMob.entindex(), vecHead, iHp, iMaxHp, 0, szName);
// ============================================================================

namespace SdivBridge {

const string CVAR_PROTO    = "sdiv_proto_ver";
const int    REQ_ID_BASE   = 915000;
const int    PROTO_VERSION = 1;
const string WIRE_PREFIX   = "\x01SDIV|";
const uint   MAX_PAYLOAD   = 168; // 6-byte prefix + 168 + '\0' + 1-byte dest < 192B GoldSrc limit

// Bitflags for SendDamagePop()
const int DMG_NORMAL   = 0;
const int DMG_HEAVY    = 1; // bit 0: crit / heavy hit
const int DMG_KILL     = 2; // bit 1: killing blow (red + skull burst)
const int DMG_ALLY     = 4; // bit 2: friendly / heal
const int DMG_HEADSHOT = 8; // bit 3: headshot

// Bitflags for SendMobHp()
const int MOB_HOSTILE = 0;
const int MOB_ALLY    = 1; // bit 0: friendly NPC (cyan bar)
const int MOB_BOSS    = 2; // bit 1: boss / elite (wider SHD orange bar)
const int MOB_MACHINE = 4; // bit 2: mechanical / turret (gold bar)

// Bitflags for SendHit()
const int HIT_DEAD       = 1; // bit 0: target eliminated
const int HIT_ALLY       = 2; // bit 1: friendly unit
const int HIT_BREAKABLE  = 4; // bit 2: func_breakable
const int HIT_INVINCIBLE = 8; // bit 3: invincible target

string g_szServerName = "SvenCoop";
string g_szCaps       = "*";
array<bool> g_aryActive(33, false);
array<int>  g_aryVer(33, 0);
bool g_bInited = false;
CClientCommand@ g_pCmdHello = null;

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

void SetActive(CBasePlayer@ pPlayer, int iVer)
{
	if(pPlayer is null) return;
	int iIdx = pPlayer.entindex();
	if(iIdx < 1) return;
	EnsureSlot(iIdx);

	bool bEnable = (iVer > 0);
	bool bWasActive = g_aryActive[uint(iIdx)];
	g_aryActive[uint(iIdx)] = bEnable;
	g_aryVer[uint(iIdx)] = bEnable ? iVer : 0;

	if(bEnable && !bWasActive)
	{
		string szHello = "HELLO|" + PROTO_VERSION + "|" + TruncateUtf8(Sanitize(g_szServerName), 36);
		if(!g_szCaps.IsEmpty())
			szHello += "|" + TruncateUtf8(Sanitize(g_szCaps), 80);
		SendRaw(pPlayer, szHello, true);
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
	g_Scheduler.SetTimeout("SdivBridgeProbeDelayed", 1.5f, EHandle(pPlayer));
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
	int iVer = (pArgs.ArgC() >= 2) ? atoi(pArgs.Arg(1)) : 1;
	SetActive(pPlayer, iVer);
}

// Call once inside your plugin's PluginInit().
// szCapabilities: comma-separated list from: xp,boss,hit,dmg,mobhp,wpn,buff,panel,radar,pvp (or "*" for all)
void Init(const string&in szServerName, const string&in szCapabilities = "*")
{
	g_szServerName = szServerName.IsEmpty() ? "SvenCoop" : szServerName;
	g_szCaps = szCapabilities.IsEmpty() ? "*" : szCapabilities;
	if(g_bInited) return;
	g_bInited = true;

	g_Hooks.RegisterHook(Hooks::Player::QueryCvar2, @OnQueryCvar2);
	@g_pCmdHello = CClientCommand("sdiv_hello", "ProjectSvenDivision Open Bridge handshake", @OnCmdHello);
	g_Scheduler.SetTimeout("SdivBridgeProbeAll", 1.2f);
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

// 2. Overhead 3D Monster Health Bar (call on hit or ~0.5s tick; client smoothly tracks live entity pos)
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

// 3. Top-Center Boss Health Bar (iIndex: 0..2, iTotal: 1..3) & Top-3 DPS Ranking
void SendBoss(CBasePlayer@ pPlayer, int iIndex, int iTotal,
              const string&in szAffix, const string&in szName, int iHp, int iMaxHp)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "BOSS|" + iIndex + "|" + iTotal
		+ "|" + TruncateUtf8(Sanitize(szAffix), 42)
		+ "|" + TruncateUtf8(Sanitize(szName), 48)
		+ "|" + iHp + "|" + (iMaxHp > 0 ? iMaxHp : 1);
	SendRaw(pPlayer, szMsg, false);
}

// szPackedRanks format: "PlayerA:4820;PlayerB:2190;PlayerC:1040"
void SendBossRank(CBasePlayer@ pPlayer, const string&in szPackedRanks)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "BRANK|" + TruncateUtf8(szPackedRanks, MAX_PAYLOAD - 6), false);
}

void ClearBoss(CBasePlayer@ pPlayer)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "BOSSCLR", true);
}

// 4. Multi-Target Hit Feedback Bars (iIndex: 0..4, iTotal: 1..5)
void SendHit(CBasePlayer@ pPlayer, int iIndex, int iTotal, int iFlags,
             const string&in szAffix, const string&in szName,
             int iHp, int iMaxHp, int iLastDmg, const string&in szExtra = "")
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "HIT|" + iIndex + "|" + iTotal + "|" + iFlags
		+ "|" + TruncateUtf8(Sanitize(szAffix), 30)
		+ "|" + TruncateUtf8(Sanitize(szName), 36)
		+ "|" + iHp + "|" + (iMaxHp > 0 ? iMaxHp : 1) + "|" + iLastDmg
		+ "|" + TruncateUtf8(Sanitize(szExtra), 28);
	SendRaw(pPlayer, szMsg, false);
}

void ClearHit(CBasePlayer@ pPlayer)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "HITCLR", true);
}

// 5. XP / Prestige / Killstreak / Combat Feed / Buff Badges
void SendXp(CBasePlayer@ pPlayer, int iPrestige, int iLevel, int iXp, int iXpNeed,
            int iDeltaXp, int iLeveledUp, const string&in szMultBadge = "")
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "XP|" + iPrestige + "|" + iLevel + "|" + iXp + "|" + (iXpNeed > 0 ? iXpNeed : 1)
		+ "|" + iDeltaXp + "|" + iLeveledUp + "|" + TruncateUtf8(Sanitize(szMultBadge), 48);
	SendRaw(pPlayer, szMsg, (iDeltaXp > 0 || iLeveledUp > 0));
}

void SendStreak(CBasePlayer@ pPlayer, int iCount, int iTier, const string&in szTierName,
                float flRemainSec, float flMaxSec, int iAddPt, float flMult, bool bFlash = false)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "STK|" + iCount + "|" + iTier + "|" + TruncateUtf8(Sanitize(szTierName), 24)
		+ "|" + formatFloat(flRemainSec, "", 0, 2)
		+ "|" + formatFloat(flMaxSec, "", 0, 2)
		+ "|" + iAddPt
		+ "|" + formatFloat(flMult, "", 0, 2)
		+ "|" + (bFlash ? 1 : 0);
	SendRaw(pPlayer, szMsg, false);
}

void SendKill(CBasePlayer@ pPlayer, int iSeq, const string&in szMob, const string&in szTags, int iPts)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "KILL|" + iSeq + "|" + TruncateUtf8(Sanitize(szMob), 44)
		+ "|" + TruncateUtf8(Sanitize(szTags), 48) + "|" + iPts;
	SendRaw(pPlayer, szMsg, false);
}

void SendSummary(CBasePlayer@ pPlayer, int iKills, int iBase, float flMult,
                 float flScore, int iTotalXp, float flDurSec)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "SUM|" + iKills + "|" + iBase
		+ "|" + formatFloat(flMult, "", 0, 2)
		+ "|" + formatFloat(flScore, "", 0, 1)
		+ "|" + iTotalXp
		+ "|" + formatFloat(flDurSec, "", 0, 1);
	SendRaw(pPlayer, szMsg, false);
}

void SendAction(CBasePlayer@ pPlayer, const string&in szKind, const string&in szText)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "ACT|" + TruncateUtf8(Sanitize(szKind), 12) + "|" + TruncateUtf8(Sanitize(szText), 120);
	SendRaw(pPlayer, szMsg, false);
}

// szPackedBuffs format: "R:16:Gravity;D:-1:Speed" (R=blue/rune, D=orange/buff, -1=permanent; "" clears)
void SendBuffs(CBasePlayer@ pPlayer, const string&in szPackedBuffs)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "BUFF|" + TruncateUtf8(szPackedBuffs, MAX_PAYLOAD - 5), szPackedBuffs.IsEmpty());
}

// 6. Weapon Gear Card & Accurate Reload Ring Duration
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

void SendWeaponSpec(CBasePlayer@ pPlayer, const string&in szRawName, const string&in szCategory,
                    const string&in szDmg, int iRpm, int iClip, int iRange,
                    float flReloadSec, float flDeploySec,
                    const string&in szRecoilPair, const string&in szSpreadPair, int iAttCount = 0)
{
	if(!IsActive(pPlayer)) return;
	string szMsg = "WPNSPEC|" + TruncateUtf8(Sanitize(szRawName), 36)
		+ "|" + TruncateUtf8(Sanitize(szCategory), 20)
		+ "|" + TruncateUtf8(Sanitize(szDmg), 16)
		+ "|" + iRpm + "|" + iClip + "|" + iRange
		+ "|" + formatFloat(flReloadSec, "", 0, 2)
		+ "|" + formatFloat(flDeploySec, "", 0, 2)
		+ "|" + TruncateUtf8(Sanitize(szRecoilPair), 16)
		+ "|" + TruncateUtf8(Sanitize(szSpreadPair), 16)
		+ "|" + iAttCount;
	SendRaw(pPlayer, szMsg, false);
}

// szSemicolonList format: "Tactical Mag;12x Scope;Heavy Barrel"
void SendWeaponAtts(CBasePlayer@ pPlayer, const string&in szSemicolonList)
{
	if(!IsActive(pPlayer)) return;
	SendRaw(pPlayer, "WPNATT|" + TruncateUtf8(Sanitize(szSemicolonList), MAX_PAYLOAD - 7), false);
}

// 7. Generic Custom Frosted Tactical Card (left-side Division 2 card for ANY custom server mechanic!)
// Use '\n' inside szText for multi-line content (auto-encoded to '~' and chunked safely).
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

} // namespace SdivBridge

// Global scheduler forwarders (required by Sven Co-op AngelScript string SetTimeout)
void SdivBridgeProbeDelayed(EHandle hPlayer)
{
	CBasePlayer@ pPlayer = cast<CBasePlayer@>(hPlayer.GetEntity());
	if(pPlayer !is null) SdivBridge::ProbePlayer(pPlayer);
}

void SdivBridgeProbeAll()
{
	SdivBridge::ProbeAllOnline();
}
