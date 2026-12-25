#include "data/usermsg_hook.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/i18n.h"
#include "core/plugin.h"
#include "data/scoreboard_tracker.h"
#include "data/textmsg_hook.h"
#include "data/weapon_selector.h"
#include "data/weapon_tracker.h"
#include "data/world_tracker.h"
#include "render/ui_host.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace sdiv {

namespace {

HudState g_hudState{};
std::unordered_map<int, WeaponDef> g_weapons;
std::unordered_map<int, std::string> g_customWeaponNames;
std::unordered_map<int, int> g_ammoCounts;

pfnUserMsgHook g_origHealth = nullptr;
pfnUserMsgHook g_origBattery = nullptr;
pfnUserMsgHook g_origCurWeapon = nullptr;
pfnUserMsgHook g_origAmmoX = nullptr;
pfnUserMsgHook g_origWeaponList = nullptr;
pfnUserMsgHook g_origCustWeapon = nullptr;
pfnUserMsgHook g_origWeaponSpr = nullptr;
pfnUserMsgHook g_origWeapPickup = nullptr;
pfnUserMsgHook g_origAmmoPickup = nullptr;
pfnUserMsgHook g_origItemPickup = nullptr;
pfnUserMsgHook g_origTimeEnd = nullptr;
pfnUserMsgHook g_origResetHud = nullptr;
pfnUserMsgHook g_origHideHud = nullptr;
pfnUserMsgHook g_origHideWeapon = nullptr;
pfnUserMsgHook g_origDamage = nullptr;
pfnUserMsgHook g_origCreateBlood = nullptr;
pfnUserMsgHook g_origFlashBat = nullptr;
pfnUserMsgHook g_origFlashlight = nullptr;
pfnUserMsgHook g_origScoreInfo = nullptr;
pfnUserMsgHook g_origSetFov = nullptr;
pfnUserMsgHook g_origInitHud = nullptr;
pfnUserMsgHook g_origSayText = nullptr;
pfnUserMsgHook g_baseSayText = nullptr;
bool g_inSayText = false;
pfnUserMsgHook g_origDeathMsg = nullptr;
pfnUserMsgHook g_baseDeathMsg = nullptr;
bool g_inDeathMsg = false;
pfnUserMsgHook g_origCustSpr = nullptr;
pfnUserMsgHook g_origNumDisplay = nullptr;
pfnUserMsgHook g_origUpdateNum = nullptr;
pfnUserMsgHook g_origToggleElem = nullptr;
pfnUserMsgHook g_origServerName = nullptr;
pfnUserMsgHook g_origNextMap = nullptr;
pfnUserMsgHook g_origSpectator = nullptr;
pfnUserMsgHook g_origVoiceMask = nullptr;
pfnUserMsgHook g_origReqState = nullptr;
bool g_batterySaturated = false;

// Cached raw bytes of the last Ecco main NumDisplay message so toggling sdiv_enable / sdiv_ecco_credits
// hot-swaps vanilla "$ 1734097" <-> Division 2 SHD Credits in 0ms!
std::vector<uint8_t> g_cachedEccoNumMsg;
int g_cachedEccoWireChannel = -1;
bool g_lastEccoSuppressed = false;

bool ContainsTokenIgnoreCase(const std::string& haystack, const char* needle) {
    if (!needle || !needle[0]) return false;
    std::string low = haystack;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return low.find(needle) != std::string::npos;
}

bool LooksLikeEccoMainSprite(const std::string& spriteName, int wireChannel, float y) {
    if (ContainsTokenIgnoreCase(spriteName, "ecco") ||
        ContainsTokenIgnoreCase(spriteName, "dollar") ||
        ContainsTokenIgnoreCase(spriteName, "money") ||
        ContainsTokenIgnoreCase(spriteName, "coin") ||
        ContainsTokenIgnoreCase(spriteName, "credit")) {
        return true;
    }
    // Ecco default MoneyHUDChannel = 6 at bottom-right (y >= 0.85) with a sprite icon
    const int localCh = wireChannel & 15;
    if (localCh == 6 && !spriteName.empty() && (y >= 0.85f || y < 0.0f)) {
        return true;
    }
    return false;
}

class MsgReader {
public:
    MsgReader(const void* buf, int size)
        : data_(static_cast<const uint8_t*>(buf)), size_(size > 0 ? size : 0) {}

    bool Ok() const { return ok_; }
    int Remaining() const { return size_ - pos_; }

    int ReadByte() {
        if (pos_ + 1 > size_) { ok_ = false; return 0; }
        return static_cast<int>(data_[pos_++]);
    }

    int ReadChar() {
        if (pos_ + 1 > size_) { ok_ = false; return 0; }
        return static_cast<int>(static_cast<int8_t>(data_[pos_++]));
    }

    int ReadShort() {
        if (pos_ + 2 > size_) { ok_ = false; return 0; }
        int16_t v = 0;
        std::memcpy(&v, data_ + pos_, sizeof(v));
        pos_ += 2;
        return static_cast<int>(v);
    }

    int ReadLong() {
        if (pos_ + 4 > size_) { ok_ = false; return 0; }
        int32_t v = 0;
        std::memcpy(&v, data_ + pos_, sizeof(v));
        pos_ += 4;
        return static_cast<int>(v);
    }

    float ReadFloat() {
        if (pos_ + 4 > size_) { ok_ = false; return 0.0f; }
        float v = 0.0f;
        std::memcpy(&v, data_ + pos_, sizeof(v));
        pos_ += 4;
        return v;
    }

    float ReadCoord() {
        // Sven Co-op 5.x WRITE_COORD is 32-bit int * (1/8) (4 bytes per coord)
        return static_cast<float>(ReadLong()) * 0.125f;
    }

    std::string ReadString() {
        std::string out;
        while (pos_ < size_) {
            char c = static_cast<char>(data_[pos_++]);
            if (c == '\0') return out;
            out.push_back(c);
        }
        return out;
    }

private:
    const uint8_t* data_ = nullptr;
    int size_ = 0;
    int pos_ = 0;
    bool ok_ = true;
};

std::string CleanWeaponDisplayName(const std::string& raw) {
    if (raw.empty()) return "READY";
    std::string s = raw;
    // Strip directory path (e.g. "nullplay/weapon/m16a2" -> "m16a2")
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    // Strip only engine-mandated "weapon_" prefix; preserve all custom pack prefixes & underscores
    constexpr const char* kEnginePrefix = "weapon_";
    constexpr size_t kEnginePrefixLen = 7;
    if (s.size() > kEnginePrefixLen && _strnicmp(s.c_str(), kEnginePrefix, kEnginePrefixLen) == 0) {
        s = s.substr(kEnginePrefixLen);
    }
    for (char& ch : s) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    if (s.size() > 20) {
        s.resize(20);
    }
    return s;
}

void SyncActiveWeaponAmmo() {
    auto it = g_weapons.find(g_hudState.weaponId);
    if (it != g_weapons.end()) {
        std::string rawName = it->second.name;
        auto custIt = g_customWeaponNames.find(g_hudState.weaponId);
        if (custIt != g_customWeaponNames.end() && !custIt->second.empty()) {
            rawName = custIt->second;
        }
        g_hudState.rawWeaponSpriteName = rawName;
        g_hudState.weaponName = CleanWeaponDisplayName(rawName);
        g_hudState.weaponSlot = it->second.slot + 1;
        g_hudState.ammoType = it->second.ammo1;
        g_hudState.ammo2Type = it->second.ammo2;

        if (g_hudState.clip > it->second.observedMaxClip) {
            it->second.observedMaxClip = g_hudState.clip;
        }
        g_hudState.maxClip = it->second.observedMaxClip;

        auto ammo1It = g_ammoCounts.find(g_hudState.ammoType);
        g_hudState.reserveAmmo = (g_hudState.ammoType >= 0 && ammo1It != g_ammoCounts.end())
                                     ? ammo1It->second
                                     : 0;

        auto ammo2It = g_ammoCounts.find(g_hudState.ammo2Type);
        g_hudState.reserveAmmo2 = (g_hudState.ammo2Type >= 0 && ammo2It != g_ammoCounts.end())
                                      ? ammo2It->second
                                      : 0;
    } else {
        auto custIt = g_customWeaponNames.find(g_hudState.weaponId);
        if (custIt != g_customWeaponNames.end() && !custIt->second.empty()) {
            g_hudState.weaponName = CleanWeaponDisplayName(custIt->second);
        } else {
            g_hudState.weaponName = "ARMED";
        }
        g_hudState.weaponSlot = 0;
        g_hudState.ammoType = -1;
        g_hudState.ammo2Type = -1;
        g_hudState.reserveAmmo = 0;
        g_hudState.reserveAmmo2 = 0;
    }
}

int MsgFunc_Health(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int hp = (iSize >= 4) ? r.ReadLong() : ((iSize >= 2) ? r.ReadShort() : r.ReadByte());
    if (r.Ok()) {
        if (hp < g_hudState.health) {
            int lost = g_hudState.health - hp;
            g_hudState.lastDamageTime = static_cast<float>(g_hudState.elapsedTime);
            g_hudState.lastHealthHitAt = g_hudState.elapsedTime;
            g_hudState.lastHitIntensity = std::clamp(0.32f + static_cast<float>(lost) / 48.0f, 0.32f, 1.0f);
        } else if (hp > g_hudState.trailingHealth) {
            g_hudState.trailingHealth = static_cast<float>(hp);
        }
        g_hudState.health = hp;
        if (hp > g_hudState.maxHealth) {
            g_hudState.maxHealth = hp;
        }
        g_hudState.inGame = true;
    }
    return g_origHealth ? g_origHealth(pszName, iSize, pbuf) : 1;
}

int MsgFunc_Battery(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int ap = (iSize >= 2) ? r.ReadShort() : r.ReadByte();
    if (r.Ok()) {
        const int prevArmor = g_hudState.armor;
        // Sven Co-op Battery message is signed int16 (clamps at 32767).
        // When saturated, preserve any higher float armor value learned from ScoreInfo.
        if (ap >= 32767) {
            g_batterySaturated = true;
            if (g_hudState.armor < 32767) {
                g_hudState.armor = 32767;
            }
        } else {
            g_batterySaturated = false;
            g_hudState.armor = (std::max)(0, ap);
        }
        if (g_hudState.armor < prevArmor) {
            int lost = prevArmor - g_hudState.armor;
            if (g_hudState.trailingArmor < static_cast<float>(prevArmor)) {
                g_hudState.trailingArmor = static_cast<float>(prevArmor);
            }
            g_hudState.lastArmorHitAt = g_hudState.elapsedTime;
            g_hudState.lastHitIntensity = (std::max)(
                g_hudState.lastHitIntensity,
                std::clamp(0.30f + static_cast<float>(lost) / 42.0f, 0.30f, 1.0f));
            if (prevArmor > 0 && g_hudState.armor == 0) {
                g_hudState.lastArmorBreakAt = g_hudState.elapsedTime;
                g_hudState.lastHitIntensity = 1.0f;
            }
        } else if (static_cast<float>(g_hudState.armor) > g_hudState.trailingArmor) {
            g_hudState.trailingArmor = static_cast<float>(g_hudState.armor);
        }
        if (g_hudState.armor > g_hudState.maxArmor) {
            g_hudState.maxArmor = g_hudState.armor;
        }
    }
    return g_origBattery ? g_origBattery(pszName, iSize, pbuf) : 1;
}

int MsgFunc_CurWeapon(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op 5.x wire format: Byte state, Short id, Long clip, Long clip2
    MsgReader r(pbuf, iSize);
    int state = r.ReadByte();
    int id = r.ReadShort();
    int clip = r.ReadLong();
    int clip2 = (r.Remaining() >= 4) ? r.ReadLong() : -1;

    if (r.Ok()) {
        WeaponSelector::Instance().OnCurWeapon(state, id, clip, clip2);
        if (state != 0 && id > 0) {
            int oldClip = g_hudState.clip;
            int oldId = g_hudState.weaponId;
            g_hudState.hasActiveWeapon = true;
            g_hudState.weaponId = id;
            if (oldId != id && id > 0) {
                g_hudState.lastWeaponSwitchAt = g_hudState.elapsedTime;
            }
            g_hudState.clip = clip;
            g_hudState.clip2 = clip2;
            if (oldId == id && clip >= 0 && oldClip > clip) {
                g_hudState.lastFireTime = g_hudState.elapsedTime;
            }
            SyncActiveWeaponAmmo();
            NotifyClipChanged(id, oldClip, clip);
            DebugLog("CurWeapon state=%d id=%d clip=%d clip2=%d name=%s reserve=%d\n",
                     state, id, clip, clip2, g_hudState.weaponName.c_str(), g_hudState.reserveAmmo);
        } else if (state == 0 && id == g_hudState.weaponId) {
            g_hudState.hasActiveWeapon = false;
        }
    }
    return g_origCurWeapon ? g_origCurWeapon(pszName, iSize, pbuf) : 1;
}

int MsgFunc_AmmoX(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op 5.x wire format: Byte index, Long count
    MsgReader r(pbuf, iSize);
    int index = r.ReadByte();
    int count = (r.Remaining() >= 4) ? r.ReadLong() : ((r.Remaining() >= 2) ? r.ReadShort() : r.ReadByte());
    if (r.Ok() && index >= 0) {
        if (count < 0) count = 0;
        auto prevIt = g_ammoCounts.find(index);
        if (prevIt != g_ammoCounts.end() && count < prevIt->second) {
            g_hudState.lastFireTime = g_hudState.elapsedTime;
        }
        g_ammoCounts[index] = count;
        WeaponSelector::Instance().OnAmmoUpdate(index, count);
        if (g_hudState.ammoType == index) {
            g_hudState.reserveAmmo = count;
        }
        if (g_hudState.ammo2Type == index) {
            g_hudState.reserveAmmo2 = count;
        }
    }
    return g_origAmmoX ? g_origAmmoX(pszName, iSize, pbuf) : 1;
}

int MsgFunc_WeaponList(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op 5.x wire format:
    // String name, Char ammo1, Long max1, Char ammo2, Long max2, Char slot, Char slotPos, Short id, Byte flags
    MsgReader r(pbuf, iSize);
    WeaponDef def{};
    def.name = r.ReadString();
    def.ammo1 = r.ReadChar();
    def.maxAmmo1 = r.ReadLong();
    if (def.maxAmmo1 == 255) def.maxAmmo1 = -1;
    def.ammo2 = r.ReadChar();
    def.maxAmmo2 = r.ReadLong();
    if (def.maxAmmo2 == 255) def.maxAmmo2 = -1;
    def.slot = r.ReadChar();
    def.slotPos = r.ReadChar();
    def.id = r.ReadShort();
    def.flags = r.ReadByte();

    if (r.Ok() && def.id > 0) {
        auto it = g_weapons.find(def.id);
        if (it != g_weapons.end()) {
            def.observedMaxClip = it->second.observedMaxClip;
        }
        g_weapons[def.id] = def;
        WeaponSelector::Instance().OnWeaponDef(def);
        if (g_hudState.weaponId == def.id) {
            SyncActiveWeaponAmmo();
        }
    }
    return g_origWeaponList ? g_origWeaponList(pszName, iSize, pbuf) : 1;
}

int MsgFunc_CustWeapon(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int id = r.ReadShort();
    std::string name = r.ReadString();
    if (r.Ok() && id > 0) {
        // Per official Sven Co-op ammo.cpp, CustWeapon ALWAYS carries szCustomDirectory (never weapon display name).
        WeaponSelector::Instance().OnCustWeapon(id, name);
        if (g_hudState.weaponId == id) {
            SyncActiveWeaponAmmo();
        }
    }
    return g_origCustWeapon ? g_origCustWeapon(pszName, iSize, pbuf) : 1;
}

int MsgFunc_WeaponSpr(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int id = r.ReadShort();
    std::string sprName = r.ReadString();
    if (r.Ok() && id > 0 && !sprName.empty()) {
        g_customWeaponNames[id] = sprName;
        WeaponSelector::Instance().OnWeaponSpr(id, sprName);
        if (g_hudState.weaponId == id) {
            SyncActiveWeaponAmmo();
        }
    }
    return g_origWeaponSpr ? g_origWeaponSpr(pszName, iSize, pbuf) : 1;
}

std::string ResolveAmmoLabel(int ammoIdx) {
    // Prefer matching an owning weapon's clean name so custom/vanilla ammo reads intuitively
    for (const auto& kv : g_weapons) {
        const auto& w = kv.second;
        if (w.ammo1 == ammoIdx || w.ammo2 == ammoIdx) {
            std::string raw = w.name;
            auto it = g_customWeaponNames.find(w.id);
            if (it != g_customWeaponNames.end() && !it->second.empty()) raw = it->second;
            std::string low = raw;
            for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (w.ammo2 == ammoIdx && (low.find("mp5") != std::string::npos || low.find("m16") != std::string::npos || low.find("9mmar") != std::string::npos)) {
                return "AR GRENADE";
            }
            if (low.find("9mm") != std::string::npos || low.find("glock") != std::string::npos || low.find("uzi") != std::string::npos) return "9MM";
            if (low.find("357") != std::string::npos || low.find("eagle") != std::string::npos) return ".357 MAG";
            if (low.find("shotgun") != std::string::npos) return "BUCKSHOT";
            if (low.find("m16") != std::string::npos || low.find("m249") != std::string::npos || low.find("saw") != std::string::npos) return "5.56MM";
            if (low.find("sniper") != std::string::npos || low.find("m40") != std::string::npos) return "7.62MM";
            if (low.find("crossbow") != std::string::npos) return "BOLTS";
            if (low.find("rpg") != std::string::npos) return "ROCKETS";
            if (low.find("gauss") != std::string::npos || low.find("egon") != std::string::npos) return "URANIUM";
            if (low.find("handgrenade") != std::string::npos) return "GRENADE";
            if (low.find("satchel") != std::string::npos) return "SATCHEL";
            if (low.find("tripmine") != std::string::npos) return "TRIPMINE";
            if (low.find("snark") != std::string::npos) return "SNARK";
            if (low.find("spore") != std::string::npos) return "SPORE";
            return CleanWeaponDisplayName(raw) + " AMMO";
        }
    }
    return "AMMO #" + std::to_string(ammoIdx);
}

int MsgFunc_WeapPickup(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int id = (iSize >= 2) ? r.ReadShort() : r.ReadByte();
    if (r.Ok() && id > 0) {
        WeaponSelector::Instance().OnWeaponPickup(id);
        if (IsPickupFeedEnabled()) {
            std::string label;
            std::string sprPath;
            if (!WeaponSelector::Instance().GetWeaponDisplayAndSprite(id, label, sprPath)) {
                auto it = g_weapons.find(id);
                if (it != g_weapons.end()) sprPath = it->second.name;
                auto cit = g_customWeaponNames.find(id);
                if (cit != g_customWeaponNames.end() && !cit->second.empty()) sprPath = cit->second;
                label = sprPath.empty() ? ("WEAPON #" + std::to_string(id)) : CleanWeaponDisplayName(sprPath);
            }
            g_hudState.AddOrMergePickup("wpn:" + std::to_string(id), PickupKind::Weapon,
                                        label, "../icons/icon_weapon.tga", 1, sprPath);
        }
    }
    return g_origWeapPickup ? g_origWeapPickup(pszName, iSize, pbuf) : 1;
}

int MsgFunc_AmmoPickup(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op wire format: Byte ammoId, Long count
    MsgReader r(pbuf, iSize);
    int ammoId = r.ReadByte();
    int count = (r.Remaining() >= 4) ? r.ReadLong() : ((r.Remaining() >= 2) ? r.ReadShort() : r.ReadByte());
    if (r.Ok() && ammoId >= 0 && count > 0 && IsPickupFeedEnabled()) {
        std::string label = ResolveAmmoLabel(ammoId);
        g_hudState.AddOrMergePickup("ammo:" + std::to_string(ammoId), PickupKind::Ammo,
                                    label, "../icons/icon_ammo.tga", count);
    }
    return g_origAmmoPickup ? g_origAmmoPickup(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ItemPickup(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op wire format: String itemClassname
    MsgReader r(pbuf, iSize);
    std::string cls = r.ReadString();
    if (r.Ok() && !cls.empty() && IsPickupFeedEnabled()) {
        std::string low = cls;
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        PickupKind kind = PickupKind::Item;
        std::string icon = "../icons/icon_item.tga";
        std::string label = CleanWeaponDisplayName(cls);

        if (low.find("battery") != std::string::npos || low.find("armor") != std::string::npos) {
            kind = PickupKind::Armor;
            icon = "../icons/icon_armor.tga";
            label = TrStr("pickup.battery", "HEV \xE6\x8A\xA4\xE7\x94\xB2\xE7\x94\xB5\xE6\xB1\xA0");
        } else if (low.find("health") != std::string::npos || low.find("medkit") != std::string::npos || low.find("antidote") != std::string::npos) {
            kind = PickupKind::Medkit;
            icon = "../icons/icon_medkit.tga";
            label = (low.find("antidote") != std::string::npos)
                        ? TrStr("pickup.antidote", "\xE8\xA7\xA3\xE6\xAF\x92\xE5\x89\x82")
                        : TrStr("pickup.medkit", "\xE6\x80\xA5\xE6\x95\x91\xE5\x8C\x85");
        } else if (low.find("longjump") != std::string::npos) {
            kind = PickupKind::Weapon; // SHD Orange high-value gear
            label = TrStr("pickup.longjump", "\xE9\x95\xBF\xE8\xB7\xB3\xE6\xA8\xA1\xE5\x9D\x97");
        } else if (low.find("suit") != std::string::npos) {
            kind = PickupKind::Armor;
            icon = "../icons/icon_armor.tga";
            label = TrStr("pickup.suit", "HEV \xE9\x98\xB2\xE6\x8A\xA4\xE6\x9C\x8D");
        } else if (low.find("security") != std::string::npos) {
            kind = PickupKind::Weapon;
            label = TrStr("pickup.security", "\xE5\xAE\x89\xE4\xBF\x9D\xE9\x97\xA8\xE7\xA6\x81\xE5\x8D\xA1");
        }

        g_hudState.AddOrMergePickup("item:" + low, kind, label, icon, 1);
    }
    return g_origItemPickup ? g_origItemPickup(pszName, iSize, pbuf) : 1;
}

int MsgFunc_TimeEnd(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int sec = (iSize >= 4) ? r.ReadLong() : r.ReadShort();
    if (r.Ok()) {
        g_hudState.hasTimeEnd = (sec > 0);
        g_hudState.timeEndSec = (std::max)(0, sec);
        g_hudState.timeEndUpdatedAt = g_hudState.elapsedTime;
    }
    return g_origTimeEnd ? g_origTimeEnd(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ResetHUD(const char* pszName, int iSize, void* pbuf) {
    g_hudState.hevHazardExpireAt.fill(-100.0);
    WeaponSelector::Instance().OnResetHud();
    return g_origResetHud ? g_origResetHud(pszName, iSize, pbuf) : 1;
}

int MsgFunc_HideHUD(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int bits = (iSize >= 2) ? r.ReadShort() : r.ReadByte();
    if (r.Ok()) {
        g_hudState.hideHud = bits;
    }
    return g_origHideHud ? g_origHideHud(pszName, iSize, pbuf) : 1;
}

int MsgFunc_HideWeapon(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int bits = r.ReadByte();
    if (r.Ok()) {
        g_hudState.hideHud = bits;
    }
    return g_origHideWeapon ? g_origHideWeapon(pszName, iSize, pbuf) : 0;
}

int MsgFunc_Damage(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op Damage wire format: Byte armor, Byte damage, Long damageBits, Coord[3] from
    MsgReader r(pbuf, iSize);
    int armorLost = r.ReadByte();
    int hpLost = r.ReadByte();
    int dmgBits = r.ReadLong();

    if (r.Ok() && (armorLost + hpLost + dmgBits) > 0) {
        g_hudState.lastDamageTime = static_cast<float>(g_hudState.elapsedTime);

        // Update HEV hazard status icons (exact Sven Co-op DMG_SHOWNHUD bitmasks)
        if (dmgBits != 0) {
            const double exp = g_hudState.elapsedTime + 4.5;
            if ((dmgBits & ((1 << 3) | (1 << 21))) != 0) g_hudState.hevHazardExpireAt[0] = exp; // Burn / SlowBurn
            if ((dmgBits & ((1 << 4) | (1 << 22))) != 0) g_hudState.hevHazardExpireAt[1] = exp; // Freeze / SlowFreeze
            if ((dmgBits & (1 << 8)) != 0)               g_hudState.hevHazardExpireAt[2] = exp; // Shock
            if ((dmgBits & (1 << 14)) != 0)              g_hudState.hevHazardExpireAt[3] = exp; // Drown
            if ((dmgBits & (1 << 16)) != 0)              g_hudState.hevHazardExpireAt[4] = exp; // NerveGas
            if ((dmgBits & (1 << 17)) != 0)              g_hudState.hevHazardExpireAt[5] = exp; // Poison
            if ((dmgBits & (1 << 18)) != 0)              g_hudState.hevHazardExpireAt[6] = exp; // Radiation
            if ((dmgBits & (1 << 20)) != 0)              g_hudState.hevHazardExpireAt[7] = exp; // Acid
        }

        float from[3] = {0.0f, 0.0f, 0.0f};
        bool hasOrigin = false;
        if (r.Remaining() >= 12) {
            from[0] = r.ReadCoord();
            from[1] = r.ReadCoord();
            from[2] = r.ReadCoord();
            hasOrigin = (std::fabs(from[0]) + std::fabs(from[1]) + std::fabs(from[2])) > 0.5f;
        }

        if (hasOrigin) {
            // Find an inactive slot or overwrite the oldest active hit indicator
            size_t slotIdx = 0;
            float oldestTime = 1e30f;
            for (size_t i = 0; i < HudState::kMaxDamageHits; ++i) {
                if (!g_hudState.damageHits[i].active) {
                    slotIdx = i;
                    break;
                }
                if (g_hudState.damageHits[i].startTime < oldestTime) {
                    oldestTime = g_hudState.damageHits[i].startTime;
                    slotIdx = i;
                }
            }
            DamageHit& hit = g_hudState.damageHits[slotIdx];
            hit.active = true;
            hit.hasOrigin = true;
            hit.origin[0] = from[0];
            hit.origin[1] = from[1];
            hit.origin[2] = from[2];
            int totalDmg = armorLost + hpLost;
            hit.intensity = std::clamp(0.35f + static_cast<float>(totalDmg) / 65.0f, 0.35f, 1.0f);
            hit.startTime = static_cast<float>(g_hudState.elapsedTime);
            hit.duration = 1.05f + 0.35f * hit.intensity;
        }
    }
    return g_origDamage ? g_origDamage(pszName, iSize, pbuf) : 1;
}

int MsgFunc_CreateBlood(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op CreateBlood wire format (util.cpp:2015):
    //   Coord x (4B), Coord y (4B), Coord z (4B), Byte color (1B), Byte size (1B) = 14 bytes
    if (pbuf && iSize >= 14 && IsHitmarkerEnabled()) {
        MsgReader r(pbuf, iSize);
        float pos[3] = {r.ReadCoord(), r.ReadCoord(), r.ReadCoord()};
        (void)r.ReadByte(); // palette color
        int size = r.ReadByte();
        if (r.Ok()) {
            WorldTracker::Instance().OnCreateBlood(pos, size, g_hudState.elapsedTime);
        }
    }
    return g_origCreateBlood ? g_origCreateBlood(pszName, iSize, pbuf) : 1;
}

int MsgFunc_FlashBat(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int bat = r.ReadByte();
    if (r.Ok()) {
        g_hudState.flashlightBattery = std::clamp(bat, 0, 100);
    }
    return g_origFlashBat ? g_origFlashBat(pszName, iSize, pbuf) : 1;
}

int MsgFunc_Flashlight(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int on = r.ReadByte();
    int bat = r.ReadByte();
    if (r.Ok()) {
        g_hudState.flashlightOn = (on > 0);
        g_hudState.flashlightBattery = std::clamp(bat, 0, 100);
    }
    return g_origFlashlight ? g_origFlashlight(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ScoreInfo(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op ScoreInfo wire format:
    // Byte clientIndex, Float frags, Long deaths, Float health, Float armor, Byte team, Byte showExtras, Byte isAdmin
    MsgReader r(pbuf, iSize);
    int clientIndex = r.ReadByte();
    float fragsF = r.ReadFloat(); // frags
    int deaths = r.ReadLong();    // deaths
    float hpF = r.ReadFloat();
    float apF = r.ReadFloat();
    int team = (r.Remaining() >= 1) ? r.ReadByte() : 0;
    int showExtras = (r.Remaining() >= 1) ? r.ReadByte() : 1;
    int adminLevel = (r.Remaining() >= 1) ? r.ReadByte() : 0;

    if (r.Ok() && clientIndex >= 1 && clientIndex <= 32) {
        // Sven Co-op ScoreInfo conventions (from svencoop_sdk/dlls/player.cpp):
        //   health == -128.0f -> hidden/init (or hostile PvP player!)
        //   health == -1.0f   -> dead
        //   armor  == -128.0f -> hidden/init; armor == -1.0f -> no HEV suit (0 armor)
        const bool hpHidden = (!std::isfinite(hpF) || hpF <= -100.0f);
        const bool apHidden = (!std::isfinite(apF) || apF <= -100.0f);
        const bool hpKnown = !hpHidden && hpF <= 100000000.0f;
        const bool apKnown = !apHidden && apF <= 100000000.0f;
        int realHp = hpKnown ? ((hpF < 0.0f) ? 0 : static_cast<int>(std::lround(hpF))) : -1;
        int realAp = apKnown ? ((apF < 0.0f) ? 0 : static_cast<int>(std::lround(apF))) : -1;

        WorldTracker::Instance().OnScoreInfo(
            clientIndex, realHp, realAp, team, hpHidden, apHidden, showExtras != 0, g_hudState.elapsedTime);
        ScoreboardTracker::Instance().OnScoreInfo(
            clientIndex, fragsF, deaths, realHp, realAp, team, hpHidden, apHidden, showExtras != 0, adminLevel);

        if (g_engfuncs.GetLocalPlayer) {
            cl_entity_t* local = g_engfuncs.GetLocalPlayer();
            if (local && local->index == clientIndex) {
                if (realAp >= 0 && (g_batterySaturated || realAp > 32767)) {
                    g_hudState.armor = realAp;
                    if (realAp > g_hudState.maxArmor) {
                        g_hudState.maxArmor = realAp;
                    }
                }
                if (realHp > 32767 && g_hudState.health == 32767) {
                    g_hudState.health = realHp;
                }
                // Pure native hitmarker fallback on standard Sven Co-op servers:
                //   1. Disabled completely when Server Bridge authoritative protocol is active.
                //   2. Excludes healing tools (medkit/heal; keeps pipewrench enabled as it deals real melee damage!).
                //   3. Requires a recent local attack window (0.65s hitscan/melee, 2.4s projectiles/explosives)
                //      so reviving/healing/map-bonus frags NEVER false-trigger hitmarkers.
                //   4. Suppresses if crosshair is currently scanning a friendly player/ally.
                if (std::isfinite(fragsF)) {
                    if (g_hudState.hasLocalFrags && fragsF > g_hudState.lastLocalFrags + 0.01f &&
                        !ServerBridge::Instance().IsConnected()) {
                        const double now = g_hudState.elapsedTime;
                        const double sinceHm = now - g_hudState.hitmarker.startTime;
                        const std::string& wName = g_hudState.weaponName;
                        const bool isHealTool =
                            ContainsTokenIgnoreCase(wName, "medkit") ||
                            ContainsTokenIgnoreCase(wName, "heal");
                        const bool isProjectile =
                            ContainsTokenIgnoreCase(wName, "rpg") ||
                            ContainsTokenIgnoreCase(wName, "grenade") ||
                            ContainsTokenIgnoreCase(wName, "satchel") ||
                            ContainsTokenIgnoreCase(wName, "tripmine") ||
                            ContainsTokenIgnoreCase(wName, "crossbow") ||
                            ContainsTokenIgnoreCase(wName, "spore") ||
                            ContainsTokenIgnoreCase(wName, "snark") ||
                            ContainsTokenIgnoreCase(wName, "hornet") ||
                            ContainsTokenIgnoreCase(wName, "displacer");
                        const double attackWindow = isProjectile ? 2.4 : 0.65;
                        const bool recentlyAttacked =
                            (g_hudState.lastFireTime > 0.0) &&
                            ((now - g_hudState.lastFireTime) <= attackWindow);
                        const auto& ti = SystemUiRouter::Instance().GetTargetInfo();
                        const bool aimingAtAlly =
                            ti.active && (ti.kind == TargetKind::Player || ti.kind == TargetKind::Ally);

                        if (IsHitmarkerEnabled() && sinceHm > 0.08 &&
                            !isHealTool && recentlyAttacked && !aimingAtAlly) {
                            bool bigGain = (fragsF - g_hudState.lastLocalFrags) >= 1.5f;
                            g_hudState.TriggerHitmarker(bigGain, false, false);
                        }
                    }
                    g_hudState.lastLocalFrags = fragsF;
                    g_hudState.hasLocalFrags = true;
                }
            }
        }
    }
    return g_origScoreInfo ? g_origScoreInfo(pszName, iSize, pbuf) : 1;
}

int MsgFunc_SetFOV(const char* pszName, int iSize, void* pbuf) {
    MsgReader r(pbuf, iSize);
    int fov = r.ReadByte();
    if (r.Ok()) {
        if (fov <= 0) {
            float defFov = g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("default_fov") : 90.0f;
            g_hudState.fov = (defFov >= 20.0f && defFov <= 150.0f) ? defFov : 90.0f;
        } else {
            g_hudState.fov = static_cast<float>(std::clamp(fov, 10, 150));
        }
    }
    return g_origSetFov ? g_origSetFov(pszName, iSize, pbuf) : 1;
}

int MsgFunc_InitHUD(const char* pszName, int iSize, void* pbuf) {
    // Sven Co-op sends InitHUD on join/changelevel (often right AFTER ClientPutInServer HELLO!);
    // preserve active bridge HELLO session & widget blueprints while clearing transient combat bars.
    ResetUserMsgState();
    ResetTextMsgStateForInitHud();
    UiHost::Instance().OnMapChange();
    return g_origInitHud ? g_origInitHud(pszName, iSize, pbuf) : 1;
}

int MsgFunc_SayText(const char* pszName, int iSize, void* pbuf) {
    if (g_inSayText) {
        return g_baseSayText ? g_baseSayText(pszName, iSize, pbuf) : 1;
    }
    struct SayGuard {
        bool& f;
        explicit SayGuard(bool& flag) : f(flag) { f = true; }
        ~SayGuard() { f = false; }
    } guard(g_inSayText);
    // Pass-through spy for Sven Co-op ClientDisconnect broadcast ("- <name> has left the game\n")
    // AND Division 2 Dual-State Chatbox takeover (sdiv_chat 1) with full console log mirroring!
    if (pbuf && iSize >= 3) {
        MsgReader r(pbuf, iSize);
        int senderIdx = r.ReadByte();
        std::string text = r.ReadString();
        if (senderIdx >= 1 && senderIdx <= 32 &&
            (text.find("has left the game") != std::string::npos ||
             text.find("disconnected") != std::string::npos)) {
            WorldTracker::Instance().OnPlayerDisconnect(senderIdx);
            ScoreboardTracker::Instance().OnPlayerDisconnect(senderIdx);
        }
        if (IsChatEnabled()) {
            SystemUiRouter::Instance().AddChatRawSayText(senderIdx, text, GetHudState().elapsedTime);
            // Mirror into GoldSrc console so ~ console & condump never lose chat records
            if (g_engfuncs.pfnConsolePrint) {
                std::string conLine = text;
                while (!conLine.empty() && static_cast<unsigned char>(conLine.front()) < 0x20) {
                    conLine.erase(conLine.begin());
                }
                if (!conLine.empty()) {
                    if (conLine.back() != '\n') conLine.push_back('\n');
                    g_engfuncs.pfnConsolePrint(conLine.c_str());
                }
            }
            return 1;
        }
    }
    return g_origSayText ? g_origSayText(pszName, iSize, pbuf) : 1;
}

int MsgFunc_CustSpr(const char* pszName, int iSize, void* pbuf) {
    // Exact wire format from svencoop_sdk/dlls/player_hud.cpp:147-159:
    //   Byte ch, Long flags, String spritename, Byte left, Byte top, Short w, Short h,
    //   Float x, Float y, Byte[4] c1, Byte[4] c2, Byte frame, Byte numframes, Float fps,
    //   Float fadein, Float fadeout, Float hold, Float fxtime, Byte effect
    if (pbuf && iSize >= 16) {
        MsgReader r(pbuf, iSize);
        (void)r.ReadByte(); // wire channel
        (void)r.ReadLong(); // flags
        std::string spr = r.ReadString();
        if (r.Ok() && IsHitmarkerEnabled() &&
            (ContainsTokenIgnoreCase(spr, "hitmarker") || ContainsTokenIgnoreCase(spr, "hm_"))) {
            // Suppress vanilla pixel hitmarker sprite (e.g. HitFeedback Sprite ch5/ch7);
            // our 60fps GLSL SDF Hitmarker renders crisply instead (auto-restores on sdiv_hitmarker 0!)
            return 1;
        }
        if (r.Ok() && ContainsTokenIgnoreCase(spr, "firemodes.spr")) {
            (void)r.ReadByte();  // left
            (void)r.ReadByte();  // top
            (void)r.ReadShort(); // width
            (void)r.ReadShort(); // height
            (void)r.ReadFloat(); // x
            (void)r.ReadFloat(); // y
            for (int i = 0; i < 8; ++i) (void)r.ReadByte(); // color1 + color2
            int frame = r.ReadByte();
            (void)r.ReadByte();  // numframes
            (void)r.ReadFloat(); // framerate
            (void)r.ReadFloat(); // fadein
            float fadeout = r.ReadFloat();
            float hold = r.ReadFloat();

            if (r.Ok()) {
                double now = g_hudState.elapsedTime;
                g_hudState.firemode.active = true;
                g_hudState.firemode.weaponId = g_hudState.weaponId;
                g_hudState.firemode.frame = std::clamp(frame, 0, 2);
                g_hudState.firemode.updatedAt = now;
                float dur = (hold > 0.0f ? hold : 1.0f) + std::clamp(fadeout, 0.0f, 2.0f) + 0.35f;
                g_hudState.firemode.holdUntil = now + static_cast<double>(dur);

                if (IsPluginEnabled() && IsVitalsEnabled()) {
                    // Suppress vanilla bottom-right firemodes.spr; unified Division 2 firemode badge renders it!
                    return 1;
                }
            }
        }
    }
    return g_origCustSpr ? g_origCustSpr(pszName, iSize, pbuf) : 1;
}

int MsgFunc_NumDisplay(const char* pszName, int iSize, void* pbuf) {
    // Exact wire format from svencoop_sdk/dlls/player_hud.cpp:173-196:
    //   Byte ch, Long flags, Float value, Byte defdigits, Byte maxdigits,
    //   Float x, Float y, Byte[4] c1, Byte[4] c2, String spritename, Rect, Effect
    if (pbuf && iSize >= 26) {
        MsgReader r(pbuf, iSize);
        int wireCh = r.ReadByte();
        int flags = r.ReadLong();
        float val = r.ReadFloat();
        (void)r.ReadByte(); // defdigits
        (void)r.ReadByte(); // maxdigits
        (void)r.ReadFloat(); // x
        float y = r.ReadFloat();
        for (int i = 0; i < 8; ++i) (void)r.ReadByte(); // color1 + color2
        std::string spr = r.ReadString();

        if (r.Ok()) {
            constexpr int kHudNumPlusSign = (1 << 19); // HUD_NUM_PLUS_SIGN
            const int localCh = wireCh & 15;
            if (LooksLikeEccoMainSprite(spr, wireCh, y)) {
                g_hudState.credits.active = true;
                g_hudState.credits.balance = static_cast<int64_t>(std::llround(static_cast<double>(val)));
                g_hudState.credits.mainChannel = wireCh;
                g_cachedEccoWireChannel = wireCh;
                const auto* raw = static_cast<const uint8_t*>(pbuf);
                g_cachedEccoNumMsg.assign(raw, raw + iSize);

                if (IsEccoCreditsEnabled()) {
                    g_lastEccoSuppressed = true;
                    // Also hide any previously drawn vanilla element on this wire channel
                    if (g_origToggleElem) {
                        uint8_t hideBuf[2] = {static_cast<uint8_t>(wireCh), 0};
                        g_origToggleElem("ToggleElem", 2, hideBuf);
                    }
                    return 1;
                }
                g_lastEccoSuppressed = false;
            } else if (g_hudState.credits.active &&
                       (((flags & kHudNumPlusSign) != 0 && (localCh == 5 || wireCh == g_hudState.credits.deltaChannel)) ||
                        (localCh == 5 && spr.empty() && (y >= 0.78f || y < 0.0f)))) {
                // Ecco MoneyChangedChannel (+amount / -amount popup)
                g_hudState.credits.deltaChannel = wireCh;
                int delta = static_cast<int>(std::lround(val));
                if (delta != 0) {
                    g_hudState.credits.lastDelta = delta;
                    g_hudState.credits.deltaAt = g_hudState.elapsedTime;
                }
                if (IsEccoCreditsEnabled()) {
                    return 1;
                }
            }
        }
    }
    return g_origNumDisplay ? g_origNumDisplay(pszName, iSize, pbuf) : 1;
}

int MsgFunc_UpdateNum(const char* pszName, int iSize, void* pbuf) {
    // Wire format: Byte wireChannel, Float value
    if (pbuf && iSize >= 5) {
        MsgReader r(pbuf, iSize);
        int wireCh = r.ReadByte();
        float val = r.ReadFloat();
        if (r.Ok() && g_hudState.credits.active && wireCh == g_hudState.credits.mainChannel) {
            int64_t newBal = static_cast<int64_t>(std::llround(static_cast<double>(val)));
            int64_t diff = newBal - g_hudState.credits.balance;
            g_hudState.credits.balance = newBal;
            if (diff != 0 && (g_hudState.elapsedTime - g_hudState.credits.deltaAt) > 0.15) {
                g_hudState.credits.lastDelta = static_cast<int>(std::clamp<int64_t>(diff, -99999999, 99999999));
                g_hudState.credits.deltaAt = g_hudState.elapsedTime;
            }
            // Keep cached raw NumDisplay value up to date for 0ms vanilla hot-restore
            if (g_cachedEccoNumMsg.size() >= 9) {
                std::memcpy(g_cachedEccoNumMsg.data() + 5, &val, sizeof(float));
            }
            if (IsEccoCreditsEnabled()) {
                return 1;
            }
        }
    }
    return g_origUpdateNum ? g_origUpdateNum(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ToggleElem(const char* pszName, int iSize, void* pbuf) {
    if (pbuf && iSize >= 2) {
        MsgReader r(pbuf, iSize);
        int wireCh = r.ReadByte();
        int visible = r.ReadByte();
        if (r.Ok() && wireCh == g_hudState.credits.mainChannel) {
            g_hudState.credits.active = (visible != 0);
            if (IsEccoCreditsEnabled()) {
                return 1;
            }
        }
    }
    return g_origToggleElem ? g_origToggleElem(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ServerName(const char* pszName, int iSize, void* pbuf) {
    if (pbuf && iSize > 0) {
        MsgReader r(pbuf, iSize);
        std::string name = r.ReadString();
        if (r.Ok() && !name.empty()) {
            ScoreboardTracker::Instance().OnServerName(name);
        }
    }
    return g_origServerName ? g_origServerName(pszName, iSize, pbuf) : 1;
}

int MsgFunc_NextMap(const char* pszName, int iSize, void* pbuf) {
    if (pbuf && iSize > 0) {
        MsgReader r(pbuf, iSize);
        std::string next = r.ReadString();
        if (r.Ok()) {
            ScoreboardTracker::Instance().OnNextMap(next);
        }
    }
    return g_origNextMap ? g_origNextMap(pszName, iSize, pbuf) : 1;
}

int MsgFunc_Spectator(const char* pszName, int iSize, void* pbuf) {
    if (pbuf && iSize >= 2) {
        MsgReader r(pbuf, iSize);
        int cl = r.ReadByte();
        int isSpec = r.ReadByte();
        if (r.Ok() && cl >= 1 && cl <= 32) {
            ScoreboardTracker::Instance().OnSpectator(cl, isSpec != 0);
        }
    }
    return g_origSpectator ? g_origSpectator(pszName, iSize, pbuf) : 1;
}

int MsgFunc_VoiceMask(const char* pszName, int iSize, void* pbuf) {
    if (pbuf && iSize >= 9) {
        MsgReader r(pbuf, iSize);
        (void)r.ReadLong(); // audible mask
        uint32_t banned = static_cast<uint32_t>(r.ReadLong());
        int modEnable = r.ReadByte();
        if (r.Ok()) {
            ScoreboardTracker::Instance().OnVoiceMask(banned, modEnable);
        }
    }
    return g_origVoiceMask ? g_origVoiceMask(pszName, iSize, pbuf) : 1;
}

int MsgFunc_ReqState(const char* pszName, int iSize, void* pbuf) {
    ScoreboardTracker::Instance().OnReqVoiceState();
    return g_origReqState ? g_origReqState(pszName, iSize, pbuf) : 1;
}

int MsgFunc_DeathMsg(const char* pszName, int iSize, void* pbuf) {
    if (g_inDeathMsg) {
        return g_baseDeathMsg ? g_baseDeathMsg(pszName, iSize, pbuf) : 1;
    }
    struct Guard {
        Guard() { g_inDeathMsg = true; }
        ~Guard() { g_inDeathMsg = false; }
    } guard;

    if (pbuf && iSize >= 2) {
        MsgReader r(pbuf, iSize);
        int killer = r.ReadByte();
        int victim = r.ReadByte();
        std::string weapon = r.ReadString();
        if (r.Ok()) {
            // Pure pass-through spy: records local player's death cause for AGENT DOWN panel only
            SystemUiRouter::Instance().RecordLocalDeathMsg(killer, victim, weapon, g_hudState.elapsedTime);
        }
    }
    return g_origDeathMsg ? g_origDeathMsg(pszName, iSize, pbuf) : 1;
}

} // namespace

HudState& GetHudState() {
    return g_hudState;
}

void InstallUserMsgHooks() {
    if (!g_pMetaHookAPI) return;
    g_origHealth = g_pMetaHookAPI->HookUserMsg("Health", MsgFunc_Health);
    g_origBattery = g_pMetaHookAPI->HookUserMsg("Battery", MsgFunc_Battery);
    g_origCurWeapon = g_pMetaHookAPI->HookUserMsg("CurWeapon", MsgFunc_CurWeapon);
    g_origAmmoX = g_pMetaHookAPI->HookUserMsg("AmmoX", MsgFunc_AmmoX);
    g_origWeaponList = g_pMetaHookAPI->HookUserMsg("WeaponList", MsgFunc_WeaponList);
    g_origCustWeapon = g_pMetaHookAPI->HookUserMsg("CustWeapon", MsgFunc_CustWeapon);
    g_origWeaponSpr = g_pMetaHookAPI->HookUserMsg("WeaponSpr", MsgFunc_WeaponSpr);
    g_origWeapPickup = g_pMetaHookAPI->HookUserMsg("WeapPickup", MsgFunc_WeapPickup);
    g_origAmmoPickup = g_pMetaHookAPI->HookUserMsg("AmmoPickup", MsgFunc_AmmoPickup);
    g_origItemPickup = g_pMetaHookAPI->HookUserMsg("ItemPickup", MsgFunc_ItemPickup);
    g_origTimeEnd = g_pMetaHookAPI->HookUserMsg("TimeEnd", MsgFunc_TimeEnd);
    g_origResetHud = g_pMetaHookAPI->HookUserMsg("ResetHUD", MsgFunc_ResetHUD);
    g_origHideHud = g_pMetaHookAPI->HookUserMsg("HideHUD", MsgFunc_HideHUD);
    g_origHideWeapon = g_pMetaHookAPI->HookUserMsg("HideWeapon", MsgFunc_HideWeapon);
    g_origDamage = g_pMetaHookAPI->HookUserMsg("Damage", MsgFunc_Damage);
    g_origCreateBlood = g_pMetaHookAPI->HookUserMsg("CreateBlood", MsgFunc_CreateBlood);
    g_origFlashBat = g_pMetaHookAPI->HookUserMsg("FlashBat", MsgFunc_FlashBat);
    g_origFlashlight = g_pMetaHookAPI->HookUserMsg("Flashlight", MsgFunc_Flashlight);
    g_origScoreInfo = g_pMetaHookAPI->HookUserMsg("ScoreInfo", MsgFunc_ScoreInfo);
    g_origSetFov = g_pMetaHookAPI->HookUserMsg("SetFOV", MsgFunc_SetFOV);
    g_origInitHud = g_pMetaHookAPI->HookUserMsg("InitHUD", MsgFunc_InitHUD);
    g_origSayText = g_baseSayText = g_pMetaHookAPI->HookUserMsg("SayText", MsgFunc_SayText);
    g_origDeathMsg = g_baseDeathMsg = g_pMetaHookAPI->HookUserMsg("DeathMsg", MsgFunc_DeathMsg);
    // Sven Co-op 5.x client.dll removes HL1's DeathMsg hook, so HookUserMsg returns nullptr.
    // Register directly with the engine so server DeathMsg packets are actually delivered to us!
    if (!g_origDeathMsg && g_engfuncs.pfnHookUserMsg) {
        g_engfuncs.pfnHookUserMsg("DeathMsg", MsgFunc_DeathMsg);
        Log("Registered native engine UserMsg 'DeathMsg' directly (client.dll had no DeathMsg handler).\n");
    }
    g_origCustSpr = g_pMetaHookAPI->HookUserMsg("CustSpr", MsgFunc_CustSpr);
    g_origNumDisplay = g_pMetaHookAPI->HookUserMsg("NumDisplay", MsgFunc_NumDisplay);
    g_origUpdateNum = g_pMetaHookAPI->HookUserMsg("UpdateNum", MsgFunc_UpdateNum);
    g_origToggleElem = g_pMetaHookAPI->HookUserMsg("ToggleElem", MsgFunc_ToggleElem);
    g_origServerName = g_pMetaHookAPI->HookUserMsg("ServerName", MsgFunc_ServerName);
    g_origNextMap = g_pMetaHookAPI->HookUserMsg("NextMap", MsgFunc_NextMap);
    g_origSpectator = g_pMetaHookAPI->HookUserMsg("Spectator", MsgFunc_Spectator);
    g_origVoiceMask = g_pMetaHookAPI->HookUserMsg("VoiceMask", MsgFunc_VoiceMask);
    g_origReqState = g_pMetaHookAPI->HookUserMsg("ReqState", MsgFunc_ReqState);
    DebugLog("Sven Co-op UserMsg hooks installed.\n");
}

void PromoteUserMsgHooksIfNeeded() {
    if (!g_pMetaHookAPI) return;
    pfnUserMsgHook cur = g_pMetaHookAPI->HookUserMsg("SayText", MsgFunc_SayText);
    if (cur && cur != MsgFunc_SayText) {
        if (!g_baseSayText) {
            g_baseSayText = g_origSayText;
        }
        g_origSayText = cur;
        Log("Promoted UserMsg hook 'SayText' above later plugin (%p -> base %p) for plugins.lst order independence.\n",
            reinterpret_cast<void*>(cur), reinterpret_cast<void*>(g_baseSayText));
    }
    pfnUserMsgHook curDeath = g_pMetaHookAPI->HookUserMsg("DeathMsg", MsgFunc_DeathMsg);
    if (curDeath && curDeath != MsgFunc_DeathMsg) {
        if (!g_baseDeathMsg) g_baseDeathMsg = g_origDeathMsg;
        g_origDeathMsg = curDeath;
        Log("Promoted UserMsg hook 'DeathMsg' above later plugin (%p -> base %p).\n",
            reinterpret_cast<void*>(curDeath), reinterpret_cast<void*>(g_baseDeathMsg));
    }
}

void SyncEccoCreditsVisibility() {
    if (g_cachedEccoWireChannel < 0 || !g_hudState.credits.active) {
        return;
    }
    const bool wantSuppress = IsEccoCreditsEnabled();
    if (wantSuppress == g_lastEccoSuppressed) {
        return;
    }
    g_lastEccoSuppressed = wantSuppress;
    if (wantSuppress) {
        if (g_origToggleElem) {
            uint8_t hideBuf[2] = {static_cast<uint8_t>(g_cachedEccoWireChannel), 0};
            g_origToggleElem("ToggleElem", 2, hideBuf);
        }
    } else {
        // Hot-restore vanilla Ecco "$ 1734097" immediately in 0ms!
        if (!g_cachedEccoNumMsg.empty() && g_origNumDisplay) {
            g_origNumDisplay("NumDisplay", static_cast<int>(g_cachedEccoNumMsg.size()), g_cachedEccoNumMsg.data());
        } else if (g_origToggleElem) {
            uint8_t showBuf[2] = {static_cast<uint8_t>(g_cachedEccoWireChannel), 1};
            g_origToggleElem("ToggleElem", 2, showBuf);
        }
    }
}

void ResetUserMsgState() {
    g_hudState.ResetForNewMap();
    g_ammoCounts.clear();
    g_batterySaturated = false;
    g_cachedEccoNumMsg.clear();
    g_cachedEccoWireChannel = -1;
    g_lastEccoSuppressed = false;
    ResetWeaponTracker();
    WeaponSelector::Instance().Reset();
    WorldTracker::Instance().Reset();
    ScoreboardTracker::Instance().ResetForNewMap();
}

} // namespace sdiv
