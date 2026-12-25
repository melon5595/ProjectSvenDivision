#include "data/textmsg_hook.h"
#include "adapters/isac_router.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"

#include <cl_entity.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace sdiv {

namespace {

pfnUserMsgHook g_origHudText = nullptr;
pfnUserMsgHook g_origHudTextPro = nullptr;
pfnUserMsgHook g_origTextMsg = nullptr;
pfnUserMsgHook g_origShowMenu = nullptr;
pfnUserMsgHook g_origVoteMenu = nullptr;
pfnUserMsgHook g_origEndVote = nullptr;

// Pre-promotion base handlers (e.g. client.dll) + re-entrancy guards so promoting our UserMsg hooks
// above plugins that hook after HUD_Init (such as CaptionMod when listed earlier in plugins.lst)
// can NEVER cause infinite recursion when that plugin forwards to its saved next pointer.
pfnUserMsgHook g_baseHudText = nullptr;
pfnUserMsgHook g_baseHudTextPro = nullptr;
pfnUserMsgHook g_baseTextMsg = nullptr;
pfnUserMsgHook g_baseShowMenu = nullptr;
pfnUserMsgHook g_baseVoteMenu = nullptr;
pfnUserMsgHook g_baseEndVote = nullptr;

bool g_inHudText = false;
bool g_inHudTextPro = false;
bool g_inTextMsg = false;
bool g_inShowMenu = false;
bool g_inVoteMenu = false;
bool g_inEndVote = false;

struct ScopedReentryGuard {
    bool& flag;
    explicit ScopedReentryGuard(bool& f) : flag(f) { flag = true; }
    ~ScopedReentryGuard() { flag = false; }
};

void PromoteTextMsgHook(const char* name, pfnUserMsgHook myFn, pfnUserMsgHook& origFn, pfnUserMsgHook& baseFn) {
    if (!g_pMetaHookAPI || !myFn) return;
    pfnUserMsgHook cur = g_pMetaHookAPI->HookUserMsg(name, myFn);
    if (!cur || cur == myFn) return;
    if (!baseFn) {
        baseFn = origFn;
    }
    origFn = cur;
    Log("Promoted UserMsg hook '%s' above later plugin (%p -> base %p) for plugins.lst order independence.\n",
        name, reinterpret_cast<void*>(cur), reinterpret_cast<void*>(baseFn));
}

std::string ReadZStringAt(const uint8_t* data, int size, int& pos) {
    std::string out;
    while (pos < size) {
        char c = static_cast<char>(data[pos++]);
        if (c == '\0') break;
        out.push_back(c);
    }
    return out;
}

bool FormatTextMsgBody(const uint8_t* bytes, int size, std::string& outFormatted) {
    int pos = 1;
    std::string mainStr = ReadZStringAt(bytes, size, pos);
    if (mainStr.empty()) return false;

    // Resolve #localization token if possible; if unresolved, pass through to vanilla
    if (mainStr[0] == '#') {
        if (!g_engfuncs.pfnTextMessageGet) return false;
        client_textmessage_t* tm = g_engfuncs.pfnTextMessageGet(mainStr.c_str() + 1);
        if (!tm || !tm->pMessage || !tm->pMessage[0]) {
            return false;
        }
        mainStr = tm->pMessage;
    }

    std::string params[4];
    int paramCount = 0;
    while (pos < size && paramCount < 4) {
        params[paramCount] = ReadZStringAt(bytes, size, pos);
        if (!params[paramCount].empty() && params[paramCount][0] == '#' && g_engfuncs.pfnTextMessageGet) {
            client_textmessage_t* tm = g_engfuncs.pfnTextMessageGet(params[paramCount].c_str() + 1);
            if (tm && tm->pMessage && tm->pMessage[0]) {
                params[paramCount] = tm->pMessage;
            }
        }
        // Strip trailing \r/\n from format parameters (matches SDK StripEndNewlineFromString)
        while (!params[paramCount].empty() &&
               (params[paramCount].back() == '\n' || params[paramCount].back() == '\r')) {
            params[paramCount].pop_back();
        }
        ++paramCount;
    }

    // Substitute %s1..%s4 (GoldSrc numbered tokens) AND sequential bare %s (Sven Co-op UTIL_FormatString, e.g. "Voted %s")
    bool usedNumbered = false;
    for (int i = 0; i < paramCount; ++i) {
        std::string token = "%s" + std::to_string(i + 1);
        size_t at = mainStr.find(token);
        while (at != std::string::npos) {
            mainStr.replace(at, token.size(), params[i]);
            usedNumbered = true;
            at = mainStr.find(token, at + params[i].size());
        }
    }
    if (!usedNumbered && paramCount > 0) {
        int nextParam = 0;
        size_t searchPos = 0;
        while (nextParam < paramCount) {
            size_t at = mainStr.find("%s", searchPos);
            if (at == std::string::npos) break;
            // Skip escaped %%s
            if (at > 0 && mainStr[at - 1] == '%') {
                searchPos = at + 2;
                continue;
            }
            mainStr.replace(at, 2, params[nextParam]);
            searchPos = at + params[nextParam].size();
            ++nextParam;
        }
    }

    outFormatted = std::move(mainStr);
    return true;
}

std::string ReadZString(const void* pbuf, int iSize) {
    if (!pbuf || iSize <= 0) return {};
    const auto* data = static_cast<const char*>(pbuf);
    int len = 0;
    while (len < iSize && data[len] != '\0') {
        ++len;
    }
    return std::string(data, static_cast<size_t>(len));
}

std::string MakeLogPreview(const std::string& s) {
    std::string out;
    out.reserve((std::min)(s.size(), static_cast<size_t>(72)));
    for (char c : s) {
        if (c == '\n' || c == '\r') out += "\\n";
        else out.push_back(c);
        if (out.size() >= 68) {
            out += "...";
            break;
        }
    }
    return out;
}

// Distinguish Sven Co-op engine built-in crosshair target lookup (player_monsterinfo.cpp:
//   channel=3/4, x=0.04, y=0.50..0.63, holdTime=1.75s, Enemy/Friend/Player/Neutral/Breakable/Strength)
// from legacy map game_text that leaked onto ch1..4.
bool LooksLikeEngineCrosshairInfo(const RawHudTextMessage& msg) {
    // Exact engine signature from svencoop_sdk/dlls/player_monsterinfo.cpp:218-248
    if ((msg.channel == 3 || msg.channel == 4) &&
        msg.x >= 0.02f && msg.x <= 0.06f &&
        msg.y >= 0.45f && msg.y <= 0.68f &&
        msg.holdTime >= 1.4f && msg.holdTime <= 2.2f) {
        return true;
    }
    if (msg.channel == 4 && msg.y >= 0.68f) {
        return true;
    }
    const std::string& t = msg.text;
    if (t.rfind("Enemy:", 0) == 0 ||
        t.rfind("Ally:", 0) == 0 ||
        t.rfind("Friend:", 0) == 0 ||
        t.rfind("Player:", 0) == 0 ||
        t.rfind("IMPOSTER:", 0) == 0 ||
        t.rfind("Neutral:", 0) == 0 ||
        t.rfind("Breakable", 0) == 0 ||
        t.rfind("Health:", 0) == 0 ||
        t.rfind("Spectating", 0) == 0 ||
        t.find("\nStrength:") != std::string::npos ||
        t.rfind("\xE7\x8E\xA9\xE5\xAE\xB6", 0) == 0 || // "玩家"
        t.rfind("\xE9\x98\x9F\xE5\x8F\x8B", 0) == 0 || // "队友"
        t.rfind("\xE5\x8F\x8B\xE5\x86\x9B", 0) == 0 || // "友军"
        t.rfind("\xE6\x95\x8C\xE4\xBA\xBA", 0) == 0 || // "敌人"
        t.rfind("\xE8\xA1\x80\xE9\x87\x8F", 0) == 0 || // "血量"
        t.rfind("\xE5\x8F\xAF\xE7\xA0\xB4\xE5\x9D\x8F", 0) == 0) { // "可破坏"
        return true;
    }
    return false;
}

int HandleHudTextCommon(const char* pszName, int iSize, void* pbuf, pfnUserMsgHook origFn) {
    if (!IsPluginEnabled() || (!IsIsacEnabled() && GetTargetInfoMode() == 0)) {
        return origFn ? origFn(pszName, iSize, pbuf) : 1;
    }

    std::string key = ReadZString(pbuf, iSize);
    if (key.empty() || !g_engfuncs.pfnTextMessageGet) {
        return origFn ? origFn(pszName, iSize, pbuf) : 1;
    }

    const char* lookupKey = (key[0] == '#') ? (key.c_str() + 1) : key.c_str();
    client_textmessage_t* tm = g_engfuncs.pfnTextMessageGet(lookupKey);
    if (!tm || !tm->pMessage) {
        return origFn ? origFn(pszName, iSize, pbuf) : 1;
    }

    RawHudTextMessage msg{};
    msg.rawKey = key;
    msg.text = tm->pMessage;
    msg.x = tm->x;
    msg.y = tm->y;
    msg.effect = tm->effect;
    msg.r = tm->r1;
    msg.g = tm->g1;
    msg.b = tm->b1;
    msg.fadeIn = tm->fadein;
    msg.fadeOut = tm->fadeout;
    msg.holdTime = tm->holdtime;
    msg.receivedAt = GetHudState().elapsedTime;

    constexpr const char* kNetPrefix = "__NETMESSAGE__";
    constexpr size_t kNetPrefixLen = 14;
    if (std::strncmp(lookupKey, kNetPrefix, kNetPrefixLen) == 0) {
        msg.isNetMessage = true;
        const char* digits = lookupKey + kNetPrefixLen;
        if (std::isdigit(static_cast<unsigned char>(*digits))) {
            msg.channel = std::atoi(digits);
        }
    } else {
        msg.isNetMessage = false;
        msg.channel = 5;
    }

    bool consumed = DispatchHudTextMessage(msg);
    if (IsDumpHudTextEnabled()) {
        Log("[HudText] ch=%d net=%d proto=%d consumed=%d x=%.2f y=%.2f hold=%.1fs text=\"%s\"\n",
            msg.channel,
            msg.isNetMessage ? 1 : 0,
            ServerBridge::Instance().IsConnected() ? 1 : 0,
            consumed ? 1 : 0,
            msg.x,
            msg.y,
            msg.holdTime,
            MakeLogPreview(msg.text).c_str());
    }

    if (consumed) {
        return 1;
    }
    return origFn ? origFn(pszName, iSize, pbuf) : 1;
}

int MsgFunc_HudText(const char* pszName, int iSize, void* pbuf) {
    if (g_inHudText) {
        return g_baseHudText ? g_baseHudText(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inHudText);
    return HandleHudTextCommon(pszName, iSize, pbuf, g_origHudText);
}

int MsgFunc_HudTextPro(const char* pszName, int iSize, void* pbuf) {
    if (g_inHudTextPro) {
        return g_baseHudTextPro ? g_baseHudTextPro(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inHudTextPro);
    return HandleHudTextCommon(pszName, iSize, pbuf, g_origHudTextPro);
}

int MsgFunc_TextMsg(const char* pszName, int iSize, void* pbuf) {
    if (g_inTextMsg) {
        return g_baseTextMsg ? g_baseTextMsg(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inTextMsg);
    if (pbuf && iSize >= 2) {
        const auto* bytes = static_cast<const uint8_t*>(pbuf);
        const int dest = static_cast<int>(bytes[0]);

        // 1. Open Server Bridge structured protocol channel (\x01SDIV| on HUD_PRINTCONSOLE)
        if (dest == 2 && iSize >= 7) {
            std::string body = ReadZString(bytes + 1, iSize - 1);
            constexpr const char* kPrefix = "\x01SDIV|";
            constexpr size_t kPrefixLen = 6;
            if (body.size() > kPrefixLen && body.compare(0, kPrefixLen, kPrefix) == 0) {
                if (IsBridgeEnabled()) {
                    std::string payload = body.substr(kPrefixLen);
                    while (!payload.empty() && (payload.back() == '\n' || payload.back() == '\r')) {
                        payload.pop_back();
                    }
                    ServerBridge::Instance().HandleServerPacket(payload, GetHudState().elapsedTime, true);
                    if (IsDumpHudTextEnabled()) {
                        Log("[SDIV] %s\n", MakeLogPreview(payload).c_str());
                    }
                }
                // Always swallow \x01SDIV| packets so they never spam the console
                return 1;
            }
        }

        // 2. HUD_PRINTNOTIFY (dest == 1) -> Pass-through spy for local death cause (AGENT DOWN), then Top-Left Notify Stream
        if (dest == 1 && IsPluginEnabled()) {
            std::string formatted;
            if (FormatTextMsgBody(bytes, iSize, formatted)) {
                SystemUiRouter::Instance().TryRecordLocalDeathText(formatted, GetHudState().elapsedTime);
                if (IsNotifyEnabled()) {
                    SystemUiRouter::Instance().AddNotify(formatted, GetHudState().elapsedTime);
                    if (IsDumpHudTextEnabled()) {
                        Log("[Notify] \"%s\"\n", MakeLogPreview(formatted).c_str());
                    }
                    return 1;
                }
            }
        }

        // 3. HUD_PRINTTALK (dest == 3) -> Division 2 Dual-State Chatbox System/Plugin Stream
        if (dest == 3 && IsChatEnabled()) {
            std::string formatted;
            if (FormatTextMsgBody(bytes, iSize, formatted)) {
                SystemUiRouter::Instance().AddChatSystem(formatted, GetHudState().elapsedTime);
                if (g_engfuncs.pfnConsolePrint) {
                    std::string conLine = formatted;
                    if (!conLine.empty() && conLine.back() != '\n') conLine.push_back('\n');
                    g_engfuncs.pfnConsolePrint(conLine.c_str());
                }
                if (IsDumpHudTextEnabled()) {
                    Log("[ChatSys] \"%s\"\n", MakeLogPreview(formatted).c_str());
                }
                return 1;
            }
        }

        // 4. HUD_PRINTCENTER (dest == 4) -> Division 2 Center Holographic Alert (Full UTF-8 CJK!)
        if (dest == 4 && IsPluginEnabled() && IsCenterPrintEnabled()) {
            std::string formatted;
            if (FormatTextMsgBody(bytes, iSize, formatted)) {
                SystemUiRouter::Instance().SetCenterPrint(formatted, GetHudState().elapsedTime);
                if (IsDumpHudTextEnabled()) {
                    Log("[Center] \"%s\"\n", MakeLogPreview(formatted).c_str());
                }
                return 1;
            }
        }
    }
    return g_origTextMsg ? g_origTextMsg(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ShowMenu(const char* pszName, int iSize, void* pbuf) {
    if (g_inShowMenu) {
        return g_baseShowMenu ? g_baseShowMenu(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inShowMenu);
    if (!pbuf || iSize < 4) {
        return g_origShowMenu ? g_origShowMenu(pszName, iSize, pbuf) : 1;
    }

    // Sven Co-op ShowMenu wire format:
    //   Short validSlots, Char displaySec, Byte bitsRaw (bit7 = isASMenu, bits0..6 = needMore), String text
    // ALWAYS track active menu state even when sdiv_textmenu is OFF so WeaponSelector never steals
    // slot1..10 keys from a live vanilla CTextMenu! (Bug #1)
    const auto* bytes = static_cast<const uint8_t*>(pbuf);
    int16_t validSlots = 0;
    std::memcpy(&validSlots, bytes, sizeof(validSlots));
    int displaySec = static_cast<int>(static_cast<int8_t>(bytes[2]));
    int bitsRaw = static_cast<int>(bytes[3]);
    int pos = 4;
    std::string chunk = ReadZStringAt(bytes, iSize, pos);

    SystemUiRouter::Instance().HandleShowMenu(
        static_cast<int>(static_cast<uint16_t>(validSlots)),
        displaySec, bitsRaw, chunk, GetHudState().elapsedTime);

    if (IsDumpHudTextEnabled()) {
        Log("[ShowMenu] slots=0x%X sec=%d as=%d more=%d takeover=%d text=\"%s\"\n",
            static_cast<unsigned>(static_cast<uint16_t>(validSlots)),
            displaySec, (bitsRaw & 0x80) ? 1 : 0, bitsRaw & 0x7F,
            (IsPluginEnabled() && IsTextMenuEnabled()) ? 1 : 0,
            MakeLogPreview(chunk).c_str());
    }

    if (IsPluginEnabled() && IsTextMenuEnabled()) {
        return 1;
    }
    return g_origShowMenu ? g_origShowMenu(pszName, iSize, pbuf) : 1;
}

int MsgFunc_VoteMenu(const char* pszName, int iSize, void* pbuf) {
    if (g_inVoteMenu) {
        return g_baseVoteMenu ? g_baseVoteMenu(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inVoteMenu);
    // Sven Co-op VoteMenu wire format (vgui_VotePanel.cpp:465):
    //   Byte voteType, String voteText, String yesText, String noText
    if (pbuf && iSize >= 2) {
        const auto* bytes = static_cast<const uint8_t*>(pbuf);
        int voteType = static_cast<int>(bytes[0]);
        int pos = 1;
        std::string prompt = ReadZStringAt(bytes, iSize, pos);
        std::string yesStr = (pos < iSize) ? ReadZStringAt(bytes, iSize, pos) : "";
        std::string noStr = (pos < iSize) ? ReadZStringAt(bytes, iSize, pos) : "";

        SystemUiRouter::Instance().HandleVoteMenu(voteType, prompt, yesStr, noStr, GetHudState().elapsedTime);
        if (IsDumpHudTextEnabled()) {
            Log("[VoteMenu] type=%d takeover=%d text=\"%s\" yes=\"%s\" no=\"%s\"\n",
                voteType, (IsPluginEnabled() && IsVoteEnabled()) ? 1 : 0,
                MakeLogPreview(prompt).c_str(), yesStr.c_str(), noStr.c_str());
        }
        if (IsPluginEnabled() && IsVoteEnabled()) {
            return 1; // Suppress vanilla VGUI CVotePopup; render Division 2 Vote Card instead
        }
    }
    return g_origVoteMenu ? g_origVoteMenu(pszName, iSize, pbuf) : 1;
}

int MsgFunc_EndVote(const char* pszName, int iSize, void* pbuf) {
    if (g_inEndVote) {
        return g_baseEndVote ? g_baseEndVote(pszName, iSize, pbuf) : 1;
    }
    ScopedReentryGuard guard(g_inEndVote);
    SystemUiRouter::Instance().HandleEndVote(GetHudState().elapsedTime);
    return g_origEndVote ? g_origEndVote(pszName, iSize, pbuf) : 1;
}

} // namespace

bool DispatchHudTextMessage(const RawHudTextMessage& msg) {
    // Sven Co-op 5.26+ remaps map game_text / map script HudMessage to channels 5..8
    if (msg.channel >= 5 && msg.channel <= 8) {
        if (IsIsacEnabled()) {
            return IsacRouter::Instance().HandleMessage(msg);
        }
        return false;
    }

    // Channels 1..4:
    //   - Engine ch4 crosshair target info (Player/Ally/Enemy/Health) -> Division 2 Target Scanner card!
    //   - When an Open Bridge server is active, server plugins emit zero ch1..4 HudMessages,
    //     so any remaining non-engine ch1..4 message is a legacy map game_text -> route cleanly to ISAC!
    if (msg.channel >= 1 && msg.channel <= 4) {
        if (LooksLikeEngineCrosshairInfo(msg)) {
            int mode = GetTargetInfoMode();
            if (mode == 1) {
                SystemUiRouter::Instance().SetTargetInfo(msg.text, msg.r, msg.g, msg.b, msg.holdTime, msg.receivedAt);
                return true;
            }
            if (mode == 2) {
                return true; // Fully suppress vanilla ch4 crosshair text
            }
            return false; // mode == 0 -> keep vanilla
        }
        if (ServerBridge::Instance().IsConnected() && IsIsacEnabled() && IsLegacyMapIsacEnabled()) {
            return IsacRouter::Instance().HandleMessage(msg);
        }
        return false;
    }

    return false;
}

void InstallTextMsgHooks() {
    if (!g_pMetaHookAPI) return;
    g_origHudText = g_baseHudText = g_pMetaHookAPI->HookUserMsg("HudText", MsgFunc_HudText);
    g_origHudTextPro = g_baseHudTextPro = g_pMetaHookAPI->HookUserMsg("HudTextPro", MsgFunc_HudTextPro);
    g_origTextMsg = g_baseTextMsg = g_pMetaHookAPI->HookUserMsg("TextMsg", MsgFunc_TextMsg);
    g_origShowMenu = g_baseShowMenu = g_pMetaHookAPI->HookUserMsg("ShowMenu", MsgFunc_ShowMenu);
    g_origVoteMenu = g_baseVoteMenu = g_pMetaHookAPI->HookUserMsg("VoteMenu", MsgFunc_VoteMenu);
    g_origEndVote = g_baseEndVote = g_pMetaHookAPI->HookUserMsg("EndVote", MsgFunc_EndVote);
    Log("HudText + TextMsg + ShowMenu + VoteMenu hooks installed (HudText=%p TextMsg=%p ShowMenu=%p VoteMenu=%p).\n",
        reinterpret_cast<void*>(g_origHudText),
        reinterpret_cast<void*>(g_origTextMsg),
        reinterpret_cast<void*>(g_origShowMenu),
        reinterpret_cast<void*>(g_origVoteMenu));
}

void PromoteTextMsgHooksIfNeeded() {
    PromoteTextMsgHook("HudText", MsgFunc_HudText, g_origHudText, g_baseHudText);
    PromoteTextMsgHook("HudTextPro", MsgFunc_HudTextPro, g_origHudTextPro, g_baseHudTextPro);
    PromoteTextMsgHook("TextMsg", MsgFunc_TextMsg, g_origTextMsg, g_baseTextMsg);
    PromoteTextMsgHook("ShowMenu", MsgFunc_ShowMenu, g_origShowMenu, g_baseShowMenu);
    PromoteTextMsgHook("VoteMenu", MsgFunc_VoteMenu, g_origVoteMenu, g_baseVoteMenu);
    PromoteTextMsgHook("EndVote", MsgFunc_EndVote, g_origEndVote, g_baseEndVote);
}

void ResetTextMsgState() {
    IsacRouter::Instance().Reset();
    ServerBridge::Instance().Reset();
    SystemUiRouter::Instance().Reset();
}

void ResetTextMsgStateForInitHud() {
    IsacRouter::Instance().Reset();
    ServerBridge::Instance().ResetTransientForInitHud();
    SystemUiRouter::Instance().Reset();
}

} // namespace sdiv
