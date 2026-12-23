#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "data/usermsg_hook.h"
#include "data/weapon_tracker.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace sdiv {

ServerBridge& ServerBridge::Instance() {
    static ServerBridge instance;
    return instance;
}

void ServerBridge::Reset() {
    connected_ = false;
    protoVer_ = 0;
    serverName_.clear();
    caps_ = BridgeCap_All;
    xp_ = BridgeXpState{};
    boss_ = BridgeBossState{};
    hit_ = BridgeHitState{};
    weaponSpec_ = WeaponSpecState{};
    panels_.clear();
}

std::string ServerBridge::Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> ServerBridge::Split(const std::string& s, char delim) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

bool ServerBridge::HandleServerPacket(const std::string& payload, double now, bool fromRealServer) {
    if (payload.empty()) return false;
    auto fields = Split(payload, '|');
    if (fields.empty()) return false;

    const std::string& type = fields[0];

    if (type == "HELLO") {
        if (fromRealServer) {
            connected_ = true;
            protoVer_ = (fields.size() >= 2) ? (std::max)(1, std::atoi(fields[1].c_str())) : 1;
        }
        serverName_.clear();
        if (fields.size() >= 3) {
            std::string rawName = Trim(fields[2]);
            if (rawName.size() > 36) rawName.resize(36);
            serverName_ = std::move(rawName);
        }
        caps_ = BridgeCap_All;
        if (fields.size() >= 4) {
            std::string rawCaps = Trim(fields[3]);
            if (!rawCaps.empty() && rawCaps != "*" && rawCaps != "all") {
                uint32_t parsedMask = 0;
                for (const auto& tok : Split(rawCaps, ',')) {
                    std::string c = Trim(tok);
                    for (char& ch : c) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (c == "xp") parsedMask |= BridgeCap_Xp;
                    else if (c == "boss") parsedMask |= BridgeCap_Boss;
                    else if (c == "hit") parsedMask |= BridgeCap_Hit;
                    else if (c == "dmg") parsedMask |= BridgeCap_Dmg;
                    else if (c == "mobhp") parsedMask |= BridgeCap_MobHp;
                    else if (c == "wpn") parsedMask |= BridgeCap_Wpn;
                    else if (c == "buff") parsedMask |= BridgeCap_Buff;
                    else if (c == "panel") parsedMask |= BridgeCap_Panel;
                    else if (c == "radar") parsedMask |= BridgeCap_Radar;
                    else if (c == "pvp") parsedMask |= BridgeCap_Pvp;
                }
                if (parsedMask != 0) {
                    caps_ = parsedMask;
                }
            }
        }
        if (fromRealServer) {
            Log("SvenDivision Open Bridge v%d connected (server='%s', caps=0x%X).\n",
                protoVer_, serverName_.empty() ? "generic" : serverName_.c_str(), caps_);
        }
        return true;
    }

    // Any valid SDIV packet from a real server confirms bridge is live
    if (fromRealServer) {
        connected_ = true;
        if (protoVer_ <= 0) protoVer_ = 1;
    }

    if (type == "XP" && fields.size() >= 7) {
        int prestigeNum = std::atoi(fields[1].c_str());
        int newLevel = std::atoi(fields[2].c_str());
        int newXp = (std::max)(0, std::atoi(fields[3].c_str()));
        int newNeed = (std::max)(1, std::atoi(fields[4].c_str()));
        int deltaXp = std::atoi(fields[5].c_str());
        int leveledUp = std::atoi(fields[6].c_str());
        std::string mult = (fields.size() >= 8) ? Trim(fields[7]) : "";

        float newPct = std::clamp(static_cast<float>(newXp) * 100.0f / static_cast<float>(newNeed), 0.0f, 100.0f);
        bool firstSeen = !xp_.hasXp;
        std::string newPrestige = (prestigeNum > 0) ? ("P" + std::to_string(prestigeNum)) : "";
        const bool isLiveEvent = (deltaXp > 0 || leveledUp > 0);
        const bool recentLive = (!firstSeen && (now - xp_.lastLiveXpAt) >= 0.0 && (now - xp_.lastLiveXpAt) < 4.5);

        if (!isLiveEvent && recentLive && newPrestige == xp_.prestige) {
            if (newLevel < xp_.level || (newLevel == xp_.level && newXp < xp_.xp)) {
                if (!mult.empty() && (xp_.multBadge.empty() || mult.size() >= xp_.multBadge.size())) {
                    xp_.multBadge = mult;
                }
                xp_.expireTime = now + 30.0;
                return true;
            }
        }

        if (isLiveEvent) {
            xp_.lastLiveXpAt = now;
        }

        xp_.active = true;
        xp_.expireTime = now + 30.0;
        xp_.prestige = newPrestige;
        xp_.level = newLevel;
        xp_.hasLevel = (newLevel > 0);
        xp_.hasXp = true;
        xp_.xp = newXp;
        xp_.xpNeed = newNeed;
        if (mult.empty() || xp_.multBadge.empty() || mult.size() >= xp_.multBadge.size() ||
            xp_.multBadge.find(mult) == std::string::npos) {
            xp_.multBadge = mult;
        }

        if (firstSeen) {
            xp_.targetXpPct = newPct;
            xp_.displayXpPct = newPct;
            xp_.gainPreviewPct = newPct;
        } else if (leveledUp > 0) {
            xp_.levelUpActive = true;
            xp_.levelUpLevel = newLevel;
            xp_.levelUpCount = leveledUp;
            xp_.levelUpStartAt = now;
            xp_.levelUpEndAt = now + 4.2;
            xp_.levelUpAlpha = 1.0f;
            xp_.displayXpPct = 0.0f;
            xp_.targetXpPct = newPct;
            xp_.gainPreviewPct = newPct;
        } else {
            xp_.targetXpPct = newPct;
            if (newPct > xp_.gainPreviewPct) {
                xp_.gainPreviewPct = newPct;
            } else if (newPct < xp_.displayXpPct - 0.5f && !recentLive) {
                xp_.displayXpPct = newPct;
                xp_.gainPreviewPct = newPct;
            }
        }

        if (deltaXp > 0) {
            if (now < xp_.gainFadeAt) {
                xp_.recentGainXp += deltaXp;
            } else {
                xp_.recentGainXp = deltaXp;
            }
            xp_.gainFadeAt = now + 2.8;
            xp_.gainAlpha = 1.0f;
        }
        return true;
    }

    if (type == "STK" && fields.size() >= 9) {
        int count = std::atoi(fields[1].c_str());
        int tier = std::atoi(fields[2].c_str());
        std::string tierName = Trim(fields[3]);
        float remainSec = static_cast<float>(std::atof(fields[4].c_str()));
        float maxSec = (std::max)(0.5f, static_cast<float>(std::atof(fields[5].c_str())));
        int addPt = std::atoi(fields[6].c_str());
        float mult = static_cast<float>(std::atof(fields[7].c_str()));
        bool flash = (std::atoi(fields[8].c_str()) != 0);

        xp_.active = true;
        xp_.expireTime = now + 30.0;

        if (count <= 0) {
            xp_.streakActive = false;
            xp_.streakCount = 0;
            xp_.streakRemainSec = 0.0f;
            xp_.streakTimerPct = 0.0f;
            xp_.isMilestoneFlash = false;
        } else {
            const bool isNewKill = (count > xp_.streakCount) || !xp_.streakActive;
            if (count > xp_.streakCount) {
                xp_.streakPop = 1.0f;
            }
            xp_.streakActive = true;
            xp_.summary.active = false;
            xp_.streakCount = count;
            xp_.streakTier = std::clamp(tier, 0, 4);
            xp_.streakTierName = tierName;
            float clampedRem = (std::max)(0.0f, remainSec);
            if (isNewKill || std::fabs(clampedRem - xp_.streakRemainSec) > 0.55f) {
                xp_.streakRemainSec = clampedRem;
            }
            xp_.streakMaxSec = maxSec;
            xp_.streakTimerPct = std::clamp(xp_.streakRemainSec * 100.0f / maxSec, 0.0f, 100.0f);
            xp_.streakAddPt = addPt;
            xp_.streakMult = mult;
            xp_.isMilestoneFlash = flash;
        }
        return true;
    }

    if (type == "KILL" && fields.size() >= 5) {
        KillFeedRow row{};
        row.seq = std::atoi(fields[1].c_str());
        row.mob = Trim(fields[2]);
        std::string rawTags = Trim(fields[3]);
        row.pts = std::atoi(fields[4].c_str());
        row.bornAt = now;
        row.expireAt = now + 4.8;
        row.alpha = 1.0f;

        if (!rawTags.empty()) {
            for (const auto& t : Split(rawTags, '/')) {
                std::string clean = Trim(t);
                if (!clean.empty()) row.tags.push_back(std::move(clean));
            }
        }

        xp_.active = true;
        xp_.expireTime = now + 30.0;
        xp_.killFlash = 1.0f;
        xp_.killRows.push_back(std::move(row));
        while (xp_.killRows.size() > 4) {
            xp_.killRows.erase(xp_.killRows.begin());
        }
        return true;
    }

    if (type == "SUM" && fields.size() >= 7) {
        xp_.active = true;
        xp_.expireTime = now + 30.0;
        xp_.streakActive = false;
        xp_.killRows.clear();

        xp_.summary.active = true;
        xp_.summary.bornAt = now;
        xp_.summary.kills = std::atoi(fields[1].c_str());
        xp_.summary.basePts = std::atoi(fields[2].c_str());
        xp_.summary.mult = static_cast<float>(std::atof(fields[3].c_str()));
        xp_.summary.score = static_cast<float>(std::atof(fields[4].c_str()));
        xp_.summary.totalXp = std::atoi(fields[5].c_str());
        float dur = std::clamp(static_cast<float>(std::atof(fields[6].c_str())), 1.5f, 8.0f);
        xp_.summary.maxSec = dur;
        xp_.summary.expireAt = now + static_cast<double>(dur);
        xp_.summary.remainPct = 100.0f;
        xp_.summary.fallbackLines.clear();
        return true;
    }

    if (type == "ACT" && fields.size() >= 3) {
        ActionFeedRow row{};
        row.kind = Trim(fields[1]);
        row.text = Trim(fields[2]);
        row.bornAt = now;
        row.expireAt = now + 4.6;
        row.alpha = 1.0f;

        if (!row.text.empty()) {
            xp_.active = true;
            xp_.expireTime = now + 30.0;
            xp_.actionRows.push_back(std::move(row));
            while (xp_.actionRows.size() > 4) {
                xp_.actionRows.erase(xp_.actionRows.begin());
            }
        }
        return true;
    }

    if (type == "BUFF") {
        xp_.buffBadges.clear();
        if (fields.size() >= 2 && !fields[1].empty()) {
            for (const auto& entry : Split(fields[1], ';')) {
                auto parts = Split(entry, ':');
                if (parts.size() < 3) continue;
                BridgeBuffItem item{};
                item.isRune = (parts[0] == "R");
                int sec = std::atoi(parts[1].c_str());
                if (sec < 0) {
                    item.isPermanent = true;
                    item.remainSec = -1.0f;
                    item.timeTag = "--";
                } else {
                    item.isPermanent = false;
                    item.remainSec = static_cast<float>(sec);
                    item.timeTag = std::to_string(sec) + "s";
                }
                item.label = Trim(parts[2]);
                if (!item.label.empty()) {
                    xp_.buffBadges.push_back(std::move(item));
                }
            }
        }
        xp_.active = true;
        xp_.expireTime = now + 30.0;
        return true;
    }

    if (type == "BOSS" && fields.size() >= 7) {
        int idx = std::atoi(fields[1].c_str());
        int rawTotal = std::atoi(fields[2].c_str());
        if (rawTotal <= 0) {
            boss_.bosses.clear();
            if (boss_.rankings.empty()) {
                boss_.active = false;
            }
            return true;
        }
        int total = std::clamp(rawTotal, 1, 3);
        std::string affix = Trim(fields[3]);
        std::string name = Trim(fields[4]);
        int hp = (std::max)(0, std::atoi(fields[5].c_str()));
        int maxHp = (std::max)(1, std::atoi(fields[6].c_str()));
        float pct = std::clamp(static_cast<float>(hp) * 100.0f / static_cast<float>(maxHp), 0.0f, 100.0f);

        if (idx >= 0 && idx < 3) {
            if (static_cast<int>(boss_.bosses.size()) != total) {
                boss_.bosses.resize(static_cast<size_t>(total));
            }
            auto& b = boss_.bosses[static_cast<size_t>(idx)];
            bool sameBoss = (b.name == name && !name.empty());
            if (!sameBoss) {
                b.trailPct = pct;
            } else if (pct > b.trailPct) {
                b.trailPct = pct;
            }
            b.affix = affix;
            b.name = name;
            b.hp = hp;
            b.maxHp = maxHp;
            b.pct = pct;

            if (!boss_.active || boss_.fadingOut) {
                boss_.bornAt = now;
                boss_.fadingOut = false;
            }
            boss_.active = true;
            boss_.lastBossSeenAt = now;
            boss_.expireTime = now + 3.0;
        }
        return true;
    }

    if (type == "BRANK" && fields.size() >= 2) {
        boss_.rankings.clear();
        int rank = 1;
        for (const auto& chunk : Split(fields[1], ';')) {
            size_t colon = chunk.rfind(':');
            if (colon == std::string::npos || colon == 0) continue;
            BridgeBossRank rk{};
            rk.rank = rank++;
            rk.name = Trim(chunk.substr(0, colon));
            rk.damage = Trim(chunk.substr(colon + 1));
            if (!rk.name.empty() && rank <= 4) {
                boss_.rankings.push_back(std::move(rk));
            }
        }
        if (!boss_.rankings.empty()) {
            if (!boss_.active || boss_.fadingOut) {
                boss_.bornAt = now;
                boss_.fadingOut = false;
            }
            boss_.active = true;
            boss_.expireTime = now + 3.0;
        }
        return true;
    }

    if (type == "BOSSCLR") {
        if (boss_.active && !boss_.fadingOut) {
            boss_.fadingOut = true;
            for (auto& b : boss_.bosses) { b.hp = 0; b.pct = 0.0f; }
            boss_.expireTime = now + 0.28;
        } else {
            boss_.active = false;
            boss_.bosses.clear();
            boss_.rankings.clear();
        }
        return true;
    }

    if (type == "HIT" && fields.size() >= 10) {
        int idx = std::atoi(fields[1].c_str());
        int total = std::clamp(std::atoi(fields[2].c_str()), 1, 5);
        int flags = std::atoi(fields[3].c_str());
        std::string affix = Trim(fields[4]);
        std::string name = Trim(fields[5]);
        int hp = (std::max)(0, std::atoi(fields[6].c_str()));
        int maxHp = (std::max)(1, std::atoi(fields[7].c_str()));
        int lastDmg = (std::max)(0, std::atoi(fields[8].c_str()));
        std::string extra = Trim(fields[9]);

        if (idx >= 0 && idx < 5) {
            if (static_cast<int>(hit_.targets.size()) != total) {
                hit_.targets.resize(static_cast<size_t>(total));
            }
            auto& t = hit_.targets[static_cast<size_t>(idx)];
            float pct = ((flags & 1) != 0)
                            ? 0.0f
                            : std::clamp(static_cast<float>(hp) * 100.0f / static_cast<float>(maxHp), 0.0f, 100.0f);
            bool same = (t.name == name && !name.empty());
            bool wasDead = same && t.isDead;
            int prevHp = same ? t.hp : -1;
            int prevLastDmg = same ? t.lastDmg : -1;
            if (!same) {
                t.trailPct = pct;
            } else if (pct < t.pct - 0.1f) {
                t.hitFlash = 1.0f;
            } else if (pct > t.trailPct) {
                t.trailPct = pct;
            }
            t.isDead = (flags & 1) != 0;
            t.isAlly = (flags & 2) != 0;
            t.isBreakable = (flags & 4) != 0;
            t.isInvincible = (flags & 8) != 0;
            t.affix = affix;
            t.name = name;
            const bool newKill = (!wasDead && t.isDead);
            const bool newHit = !t.isDead && (!same || hp < prevHp || lastDmg != prevLastDmg);
            if (idx == 0 && newKill) {
                SystemUiRouter::Instance().NotifyTargetKilled(name, now);
            }
            if (idx == 0 && lastDmg > 0 && (newKill || newHit) && IsHitmarkerEnabled()) {
                bool isCrit = (lastDmg >= 80) || (maxHp > 0 && lastDmg * 4 >= maxHp);
                GetHudState().TriggerHitmarker(t.isDead, isCrit, t.isAlly);
            }
            t.hp = hp;
            t.maxHp = maxHp;
            t.lastDmg = lastDmg;
            t.extra = extra;
            t.pct = pct;

            if (!hit_.active || hit_.fadingOut) {
                hit_.bornAt = now;
                hit_.fadingOut = false;
            }
            hit_.active = true;
            hit_.expireTime = now + 5.0;
        }
        return true;
    }

    if (type == "HITCLR") {
        if (hit_.active && !hit_.fadingOut) {
            hit_.fadingOut = true;
            hit_.expireTime = now + 0.24;
        } else {
            hit_.active = false;
            hit_.targets.clear();
        }
        return true;
    }

    if (type == "RLD" && fields.size() >= 4) {
        float dur = static_cast<float>(std::atof(fields[1].c_str()));
        int maxClip = std::atoi(fields[2].c_str());
        bool isShell = (std::atoi(fields[3].c_str()) != 0);
        NotifyServerReload(dur, maxClip, isShell);
        return true;
    }

    if (type == "WPN" && fields.size() >= 3) {
        int maxClip = std::atoi(fields[1].c_str());
        float reloadSec = static_cast<float>(std::atof(fields[2].c_str()));
        NotifyServerWeaponMeta(maxClip, reloadSec);
        return true;
    }

    if (type == "DMG" && fields.size() >= 4) {
        if (IsWorldDmgNumEnabled()) {
            auto xyz = Split(fields[1], ',');
            if (xyz.size() >= 3) {
                float pos[3] = {
                    static_cast<float>(std::atof(xyz[0].c_str())),
                    static_cast<float>(std::atof(xyz[1].c_str())),
                    static_cast<float>(std::atof(xyz[2].c_str()))
                };
                int dmg = std::atoi(fields[2].c_str());
                int flags = std::atoi(fields[3].c_str());
                WorldTracker::Instance().AddWorldDamagePop(pos, dmg, flags, now);
                if ((flags & 2) != 0) {
                    const auto& hud = GetHudState();
                    float d[3] = {pos[0] - hud.viewOrg[0], pos[1] - hud.viewOrg[1], pos[2] - hud.viewOrg[2]};
                    float along = d[0] * hud.viewForward[0] + d[1] * hud.viewForward[1] + d[2] * hud.viewForward[2];
                    if (along > 12.0f && along < 2400.0f) {
                        float px = d[0] - hud.viewForward[0] * along;
                        float py = d[1] - hud.viewForward[1] * along;
                        float pz = d[2] - hud.viewForward[2] * along;
                        if (std::sqrt(px * px + py * py + pz * pz) <= (std::min)(82.0f, 28.0f + along * 0.065f)) {
                            SystemUiRouter::Instance().NotifyTargetKilled("", now);
                        }
                    }
                }
                if (IsHitmarkerEnabled() && dmg > 0) {
                    GetHudState().TriggerHitmarker((flags & 2) != 0, (flags & 9) != 0, (flags & 4) != 0);
                }
            }
        }
        return true;
    }

    if (type == "MOBHP" && fields.size() >= 6) {
        if (IsWorldMobHpEnabled()) {
            int entIdx = std::atoi(fields[1].c_str());
            auto xyz = Split(fields[2], ',');
            if (xyz.size() >= 3) {
                float pos[3] = {
                    static_cast<float>(std::atof(xyz[0].c_str())),
                    static_cast<float>(std::atof(xyz[1].c_str())),
                    static_cast<float>(std::atof(xyz[2].c_str()))
                };
                int hp = std::atoi(fields[3].c_str());
                int maxHp = (std::max)(1, std::atoi(fields[4].c_str()));
                int flags = std::atoi(fields[5].c_str());
                std::string name = (fields.size() >= 7) ? Trim(fields[6]) : "";
                WorldTracker::Instance().OnServerMobHp(entIdx, pos, hp, maxHp, flags, name, now);
            }
        }
        return true;
    }

    if (type == "SQLVL" && fields.size() >= 2) {
        for (const auto& entry : Split(fields[1], ';')) {
            size_t colon = entry.find(':');
            if (colon == std::string::npos || colon == 0) continue;
            int idx = std::atoi(entry.substr(0, colon).c_str());
            int lvl = std::atoi(entry.substr(colon + 1).c_str());
            WorldTracker::Instance().OnSquadLevel(idx, lvl);
        }
        return true;
    }

    if (type == "PVP" && fields.size() >= 2) {
        bool active = (std::atoi(fields[1].c_str()) != 0);
        std::string packed = (fields.size() >= 3) ? fields[2] : "";
        WorldTracker::Instance().OnServerPvpSync(active, packed, now);
        return true;
    }

    if (type == "RADAR" && fields.size() >= 4) {
        uint32_t farMask = static_cast<uint32_t>(std::strtoul(fields[1].c_str(), nullptr, 10));
        uint32_t nearMask = static_cast<uint32_t>(std::strtoul(fields[2].c_str(), nullptr, 10));
        bool inConflict = (std::atoi(fields[3].c_str()) != 0);
        std::string bossPacked = (fields.size() >= 5) ? fields[4] : "";
        WorldTracker::Instance().OnServerRadarSync(farMask, nearMask, inConflict, bossPacked, now);
        return true;
    }

    if (type == "WPNSPEC" && fields.size() >= 12) {
        weaponSpec_ = WeaponSpecState{};
        weaponSpec_.active = true;
        weaponSpec_.rawName = Trim(fields[1]);
        std::string disp = weaponSpec_.rawName;
        size_t slash = disp.find_last_of("/\\");
        if (slash != std::string::npos && slash + 1 < disp.size()) {
            disp = disp.substr(slash + 1);
        }
        constexpr const char* kEnginePrefix = "weapon_";
        constexpr size_t kEnginePrefixLen = 7;
        if (disp.size() > kEnginePrefixLen && _strnicmp(disp.c_str(), kEnginePrefix, kEnginePrefixLen) == 0) {
            disp = disp.substr(kEnginePrefixLen);
        }
        for (char& c : disp) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        weaponSpec_.displayName = disp.empty() ? weaponSpec_.rawName : disp;
        weaponSpec_.category = Trim(fields[2]);
        weaponSpec_.dmg = Trim(fields[3]);
        weaponSpec_.rpm = std::atoi(fields[4].c_str());
        weaponSpec_.clip = std::atoi(fields[5].c_str());
        weaponSpec_.range = std::atoi(fields[6].c_str());
        weaponSpec_.reloadSec = Trim(fields[7]);
        weaponSpec_.deploySec = Trim(fields[8]);
        weaponSpec_.recoilPair = Trim(fields[9]);
        weaponSpec_.spreadPair = Trim(fields[10]);
        weaponSpec_.attCount = std::atoi(fields[11].c_str());
        weaponSpec_.bornAt = now;
        weaponSpec_.expireTime = now + 2.8;
        weaponSpec_.alpha = 0.01f;
        weaponSpec_.slideX = -24.0f;
        return true;
    }

    if (type == "WPNATT" && fields.size() >= 2) {
        if (weaponSpec_.active) {
            weaponSpec_.attachments.clear();
            for (const auto& a : Split(fields[1], ';')) {
                std::string ca = Trim(a);
                if (!ca.empty()) weaponSpec_.attachments.push_back(std::move(ca));
            }
            weaponSpec_.expireTime = now + 2.8;
        }
        return true;
    }

    if (type == "PANEL" && fields.size() >= 6) {
        std::string slotId = Trim(fields[1]);
        int ch = std::atoi(fields[2].c_str());
        float dur = std::clamp(static_cast<float>(std::atof(fields[3].c_str())), 0.5f, 15.0f);
        auto rgb = Split(fields[4], ',');
        int r = (rgb.size() >= 1) ? std::clamp(std::atoi(rgb[0].c_str()), 0, 255) : 255;
        int g = (rgb.size() >= 2) ? std::clamp(std::atoi(rgb[1].c_str()), 0, 255) : 180;
        int b = (rgb.size() >= 3) ? std::clamp(std::atoi(rgb[2].c_str()), 0, 255) : 80;
        std::string rawText = fields[5];

        // Route Breakables structural info cleanly into the unified Target Info card
        if (slotId == "Breakables" && GetTargetInfoMode() == 1) {
            std::string rebuilt;
            for (const auto& l : Split(rawText, '~')) {
                std::string cl = Trim(l);
                if (!cl.empty()) {
                    if (!rebuilt.empty()) rebuilt += "\n";
                    rebuilt += cl;
                }
            }
            if (!rebuilt.empty()) {
                SystemUiRouter::Instance().SetTargetInfo(rebuilt, r, g, b, dur, now);
            }
            return true;
        }

        BridgePanelItem* target = nullptr;
        for (auto& item : panels_) {
            if (item.slotId == slotId) {
                target = &item;
                break;
            }
        }
        if (!target) {
            panels_.push_back(BridgePanelItem{});
            target = &panels_.back();
            target->slotId = slotId;
            target->bornAt = now;
        }
        target->channel = ch;
        target->r = r;
        target->g = g;
        target->b = b;
        target->rawText = rawText;
        target->lines.clear();
        for (const auto& l : Split(target->rawText, '~')) {
            std::string cl = Trim(l);
            if (!cl.empty()) target->lines.push_back(std::move(cl));
        }
        target->updatedAt = now;
        target->expireTime = now + static_cast<double>(dur) + 0.35;
        target->alpha = 1.0f;
        return true;
    }

    if (type == "PANEL+" && fields.size() >= 3) {
        std::string slotId = Trim(fields[1]);
        for (auto& item : panels_) {
            if (item.slotId == slotId) {
                item.rawText += fields[2];
                item.lines.clear();
                for (const auto& l : Split(item.rawText, '~')) {
                    std::string cl = Trim(l);
                    if (!cl.empty()) item.lines.push_back(std::move(cl));
                }
                item.updatedAt = now;
                break;
            }
        }
        return true;
    }

    if (type == "PANELCLR" && fields.size() >= 2) {
        std::string slotId = Trim(fields[1]);
        panels_.erase(
            std::remove_if(panels_.begin(), panels_.end(),
                           [&](const BridgePanelItem& p) { return p.slotId == slotId; }),
            panels_.end());
        return true;
    }

    return false;
}

void ServerBridge::Update(double now, float dt) {
    dt = std::clamp(dt, 0.001f, 0.1f);
    const bool freezePreview = ConfigMenu::Instance().IsDragMode();
    if (freezePreview) {
        if (xp_.active) {
            xp_.expireTime = (std::max)(xp_.expireTime, now + 4.0);
            if (xp_.streakActive) xp_.streakRemainSec = (std::max)(xp_.streakRemainSec, xp_.streakMaxSec * 0.72f);
            for (auto& kr : xp_.killRows) kr.expireAt = (std::max)(kr.expireAt, now + 2.5);
            for (auto& ar : xp_.actionRows) ar.expireAt = (std::max)(ar.expireAt, now + 2.5);
        }
        if (boss_.active && !boss_.fadingOut) boss_.expireTime = (std::max)(boss_.expireTime, now + 2.5);
        if (hit_.active && !hit_.fadingOut) hit_.expireTime = (std::max)(hit_.expireTime, now + 2.5);
        if (weaponSpec_.active) weaponSpec_.expireTime = (std::max)(weaponSpec_.expireTime, now + 2.5);
        for (auto& p : panels_) p.expireTime = (std::max)(p.expireTime, now + 2.5);
    }

    // 1. Animate Division 2 XP bar & popups at 60fps
    if (xp_.active) {
        if (!connected_ && now >= xp_.expireTime) {
            xp_.active = false;
        }

        float diff = xp_.targetXpPct - xp_.displayXpPct;
        if (std::fabs(diff) < 0.05f) {
            xp_.displayXpPct = xp_.targetXpPct;
        } else {
            float speed = (diff > 0.0f) ? (std::max)(18.0f, diff * 4.5f) : (std::max)(30.0f, -diff * 7.0f);
            float step = speed * dt;
            if (std::fabs(diff) <= step) xp_.displayXpPct = xp_.targetXpPct;
            else xp_.displayXpPct += (diff > 0.0f ? step : -step);
        }

        if (xp_.gainPreviewPct < xp_.targetXpPct) {
            xp_.gainPreviewPct = xp_.targetXpPct;
        } else if (xp_.gainPreviewPct > xp_.targetXpPct) {
            xp_.gainPreviewPct = (std::max)(xp_.targetXpPct, xp_.gainPreviewPct - 45.0f * dt);
        }

        if (xp_.recentGainXp > 0) {
            if (now >= xp_.gainFadeAt) {
                xp_.recentGainXp = 0;
                xp_.gainAlpha = 0.0f;
            } else {
                double rem = xp_.gainFadeAt - now;
                xp_.gainAlpha = (rem < 0.6) ? static_cast<float>(rem / 0.6) : 1.0f;
            }
        }

        if (xp_.levelUpActive) {
            if (now >= xp_.levelUpEndAt) {
                xp_.levelUpActive = false;
                xp_.levelUpAlpha = 0.0f;
            } else {
                double elapsed = now - xp_.levelUpStartAt;
                double rem = xp_.levelUpEndAt - now;
                float a = 1.0f;
                if (elapsed < 0.25) a = static_cast<float>(elapsed / 0.25);
                else if (rem < 0.65) a = static_cast<float>(rem / 0.65);
                xp_.levelUpAlpha = std::clamp(a, 0.0f, 1.0f);
            }
        }

        if (xp_.streakPop > 0.0f) {
            xp_.streakPop = (std::max)(0.0f, xp_.streakPop - dt * 4.2f);
        }
        if (xp_.killFlash > 0.0f) {
            xp_.killFlash = (std::max)(0.0f, xp_.killFlash - dt * 2.8f);
        }
        if (xp_.streakActive) {
            xp_.streakEnter = (std::min)(1.0f, xp_.streakEnter + dt * 5.8f);
        } else {
            xp_.streakEnter = 0.0f;
        }
        if (xp_.streakActive && connected_) {
            xp_.streakRemainSec = (std::max)(0.0f, xp_.streakRemainSec - dt);
            xp_.streakTimerPct = std::clamp(xp_.streakRemainSec * 100.0f / (std::max)(0.5f, xp_.streakMaxSec), 0.0f, 100.0f);
            if (xp_.streakRemainSec <= 0.0f) {
                xp_.streakActive = false;
            }
        }

        if (xp_.summary.active) {
            if (now >= xp_.summary.expireAt) {
                xp_.summary.active = false;
            } else {
                float rem = static_cast<float>(xp_.summary.expireAt - now);
                xp_.summary.remainPct = std::clamp(rem * 100.0f / (std::max)(0.5f, xp_.summary.maxSec), 0.0f, 100.0f);
                float age = static_cast<float>(now - xp_.summary.bornAt);
                float inE = std::clamp(age / 0.20f, 0.0f, 1.0f);
                float outE = std::clamp(rem / 0.40f, 0.0f, 1.0f);
                float invIn = 1.0f - inE;
                float easeIn = 1.0f - invIn * invIn * invIn;
                xp_.summary.alpha = easeIn * outE;
                xp_.summary.slideX = (1.0f - easeIn) * 24.0f + (1.0f - outE) * 14.0f;
            }
        }

        for (auto it = xp_.killRows.begin(); it != xp_.killRows.end();) {
            if (now >= it->expireAt) {
                it = xp_.killRows.erase(it);
            } else {
                float age = static_cast<float>(now - it->bornAt);
                float rem = static_cast<float>(it->expireAt - now);
                float inT = std::clamp(age / 0.18f, 0.0f, 1.0f);
                float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
                float outT = std::clamp(rem / 0.50f, 0.0f, 1.0f);
                it->alpha = easeIn * outT;
                it->slideX = (1.0f - easeIn) * 26.0f + (1.0f - outT) * 14.0f;
                ++it;
            }
        }

        for (auto it = xp_.actionRows.begin(); it != xp_.actionRows.end();) {
            if (now >= it->expireAt) {
                it = xp_.actionRows.erase(it);
            } else {
                float age = static_cast<float>(now - it->bornAt);
                float rem = static_cast<float>(it->expireAt - now);
                float inT = std::clamp(age / 0.18f, 0.0f, 1.0f);
                float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
                float outT = std::clamp(rem / 0.50f, 0.0f, 1.0f);
                it->alpha = easeIn * outT;
                it->slideX = (1.0f - easeIn) * 22.0f + (1.0f - outT) * 12.0f;
                ++it;
            }
        }

        for (auto it = xp_.buffBadges.begin(); it != xp_.buffBadges.end();) {
            if (!it->isPermanent) {
                it->remainSec -= dt;
                if (it->remainSec <= 0.0f) {
                    it = xp_.buffBadges.erase(it);
                    continue;
                }
                int sec = static_cast<int>(std::ceil(it->remainSec));
                it->timeTag = std::to_string(sec) + "s";
            }
            ++it;
        }
    }

    // 2. Boss trailing damage bar + smooth drop-in / rise-out
    if (boss_.active) {
        if (now >= boss_.expireTime) {
            boss_.active = false;
            boss_.fadingOut = false;
            boss_.bosses.clear();
            boss_.rankings.clear();
        } else {
            float age = static_cast<float>(now - boss_.bornAt);
            float rem = static_cast<float>(boss_.expireTime - now);
            float inT = std::clamp(age / 0.22f, 0.0f, 1.0f);
            float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
            float outT = std::clamp(rem / (boss_.fadingOut ? 0.28f : 0.35f), 0.0f, 1.0f);
            boss_.alpha = easeIn * outT;
            boss_.slideY = -(1.0f - easeIn) * 14.0f - (1.0f - outT) * 10.0f;

            for (auto& b : boss_.bosses) {
                if (b.trailPct > b.pct) {
                    b.trailPct = (std::max)(b.pct, b.trailPct - 24.0f * dt);
                } else {
                    b.trailPct = b.pct;
                }
            }
        }
    }

    // 3. HitFeedback target trailing damage bar + smooth step-in / step-out
    if (hit_.active) {
        if (now >= hit_.expireTime) {
            hit_.active = false;
            hit_.fadingOut = false;
            hit_.targets.clear();
        } else {
            float age = static_cast<float>(now - hit_.bornAt);
            float rem = static_cast<float>(hit_.expireTime - now);
            float inT = std::clamp(age / 0.15f, 0.0f, 1.0f);
            float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
            float outT = std::clamp(rem / (hit_.fadingOut ? 0.24f : 0.38f), 0.0f, 1.0f);
            hit_.alpha = easeIn * outT;
            hit_.slideY = (1.0f - easeIn) * 10.0f + (1.0f - outT) * 7.0f;

            for (auto& t : hit_.targets) {
                if (t.trailPct > t.pct) {
                    t.trailPct = (std::max)(t.pct, t.trailPct - 35.0f * dt);
                } else {
                    t.trailPct = t.pct;
                }
                if (t.hitFlash > 0.0f) {
                    t.hitFlash = (std::max)(0.0f, t.hitFlash - dt * 4.5f);
                }
            }
        }
    }

    // 4. Weapon Spec Gear Card smooth slide-in / slide-out
    if (weaponSpec_.active) {
        if (now >= weaponSpec_.expireTime) {
            weaponSpec_.active = false;
            weaponSpec_.alpha = 0.0f;
        } else {
            float age = static_cast<float>(now - weaponSpec_.bornAt);
            float rem = static_cast<float>(weaponSpec_.expireTime - now);
            float inT = std::clamp(age / 0.20f, 0.0f, 1.0f);
            float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
            float outT = std::clamp(rem / 0.42f, 0.0f, 1.0f);
            weaponSpec_.alpha = easeIn * outT;
            weaponSpec_.slideX = -(1.0f - easeIn) * 26.0f - (1.0f - outT) * 18.0f;
        }
    }

    // 5. Generic Bridge panels smooth step-in / step-out
    for (auto it = panels_.begin(); it != panels_.end();) {
        if (now >= it->expireTime) {
            it = panels_.erase(it);
        } else {
            float age = static_cast<float>(now - it->bornAt);
            float rem = static_cast<float>(it->expireTime - now);
            float inT = std::clamp(age / 0.16f, 0.0f, 1.0f);
            float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
            float outT = std::clamp(rem / 0.35f, 0.0f, 1.0f);
            it->alpha = easeIn * outT;
            it->slidePx = (1.0f - easeIn) * 14.0f + (1.0f - outT) * 10.0f;
            ++it;
        }
    }
}

const BridgePanelItem* ServerBridge::GetEmergencyPanel() const {
    for (const auto& p : panels_) {
        if (p.slotId == "Emergency" || p.slotId == "Roulette" || p.slotId == "AdminSay") {
            return &p;
        }
    }
    return nullptr;
}

const BridgePanelItem* ServerBridge::GetFiremodePanel() const {
    for (const auto& p : panels_) {
        if (p.slotId == "Firemode" || p.slotId == "NpwFiremode") {
            return &p;
        }
    }
    return nullptr;
}

const BridgePanelItem* ServerBridge::GetWeaponTelemetryPanel() const {
    for (const auto& p : panels_) {
        if (p.slotId == "WeaponHud" || p.slotId == "NpwWeaponHud") return &p;
    }
    for (const auto& p : panels_) {
        if (p.slotId == "WeaponDeploy" || p.slotId == "NpwDeploy") return &p;
    }
    return nullptr;
}

std::vector<const BridgePanelItem*> ServerBridge::GetAuxPanels() const {
    std::vector<const BridgePanelItem*> out;
    for (const auto& p : panels_) {
        if (p.slotId == "Emergency" || p.slotId == "Roulette" || p.slotId == "AdminSay" ||
            p.slotId == "Firemode" || p.slotId == "NpwFiremode" ||
            p.slotId == "WeaponHud" || p.slotId == "NpwWeaponHud" ||
            p.slotId == "WeaponDeploy" || p.slotId == "NpwDeploy") {
            continue;
        }
        out.push_back(&p);
    }
    return out;
}

} // namespace sdiv
