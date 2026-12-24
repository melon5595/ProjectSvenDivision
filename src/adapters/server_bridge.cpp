#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "data/weapon_tracker.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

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
    buffBadges_.clear();
    bannerPulseStartAt_ = -100.0;
    panels_.clear();
    widgets_.clear();
}

void ServerBridge::ResetTransientForInitHud() {
    // Preserve HELLO session metadata (connected_/protoVer_/serverName_/caps_) & registered v2 widgets
    // because Sven Co-op often fires InitHUD right AFTER ClientPutInServer HELLO handshake!
    buffBadges_.clear();
    bannerPulseStartAt_ = -100.0;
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
                    if (c == "dmg") parsedMask |= BridgeCap_Dmg;
                    else if (c == "mobhp") parsedMask |= BridgeCap_MobHp;
                    else if (c == "wpn") parsedMask |= BridgeCap_Wpn;
                    else if (c == "buff") parsedMask |= BridgeCap_Buff;
                    else if (c == "panel") parsedMask |= BridgeCap_Panel;
                    else if (c == "radar") parsedMask |= BridgeCap_Radar;
                    else if (c == "pvp") parsedMask |= BridgeCap_Pvp;
                    else if (c == "widgets" || c == "widget") parsedMask |= BridgeCap_Widgets;
                }
                if (parsedMask != 0) {
                    caps_ = parsedMask;
                }
            }
        }
        if (!widgetPrefsLoaded_) {
            LoadWidgetPrefs();
        }
        if (fromRealServer) {
            // Clear any offline preview demo_widget once a real bridge server connects
            widgets_.erase(
                std::remove_if(widgets_.begin(), widgets_.end(),
                               [](const BridgeWidget& w) { return w.id == "demo_widget"; }),
                widgets_.end());
            Log("SvenDivision Open Bridge v%d connected (server='%s', caps=0x%X).\n",
                protoVer_, serverName_.empty() ? "generic" : serverName_.c_str(), caps_);
        }
        return true;
    }

    // Any valid SDIV packet from a real server confirms bridge is live
    if (fromRealServer) {
        connected_ = true;
        if (protoVer_ <= 0) protoVer_ = 2;
    }

    if (type == "BUFF") {
        buffBadges_.clear();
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
                    buffBadges_.push_back(std::move(item));
                }
            }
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

    // ==================== Open Bridge v2: Declarative Building-Block Widgets ====================
    // WDEF|<id>|<style>|<xPct>|<yPct>|<widthDp>|<accentHex>|<title>
    if (type == "WDEF" && fields.size() >= 8) {
        if (!widgetPrefsLoaded_) LoadWidgetPrefs();
        std::string wid = Trim(fields[1]);
        if (wid.empty() || wid.size() > 28) return true;
        // Sanitize id to safe ASCII identifier chars
        for (char& ch : wid) {
            if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-') ch = '_';
        }
        caps_ |= BridgeCap_Widgets;

        BridgeWidget* w = FindWidgetMut(wid);
        if (!w) {
            if (widgets_.size() >= 10) return true; // Safety rail: at most 10 server widgets
            widgets_.push_back(BridgeWidget{});
            w = &widgets_.back();
            w->id = wid;
        }
        std::string sty = Trim(fields[2]);
        for (char& ch : sty) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (sty == "minimal" || sty == "banner" || sty == "frameless" || sty == "frameless_c") {
            w->style = sty;
        } else {
            w->style = "frosted";
        }
        w->defX = std::clamp(static_cast<float>(std::atof(fields[3].c_str())), 0.5f, 99.5f);
        w->defY = std::clamp(static_cast<float>(std::atof(fields[4].c_str())), 1.0f, 96.0f);
        w->widthDp = std::clamp(static_cast<float>(std::atof(fields[5].c_str())), 140.0f, 720.0f);
        std::string acc = Trim(fields[6]);
        w->accentHex = (!acc.empty() && acc[0] == '#' && acc.size() == 7) ? acc : "#4CE0FF";
        w->title = Trim(fields[7]);
        if (w->title.empty()) w->title = wid;
        w->hasWpnIcon = false;
        w->templateRml.clear();
        w->blocks.clear();
        w->options.clear();
        w->valueUpdatedAt.clear();
        return true;
    }

    // WTPL|<id>|<rmlChunk>  /  WTPL+|<id>|<rmlChunk>
    // Sandboxed HTML/RML+CSS template with {{key}} data binding (sent once on handshake, chunked <168B)
    if ((type == "WTPL" || type == "WTPL+") && fields.size() >= 3) {
        BridgeWidget* w = FindWidgetMut(Trim(fields[1]));
        if (!w) return true;
        std::string chunk = fields[2];
        for (size_t i = 3; i < fields.size(); ++i) {
            chunk.push_back('|');
            chunk += fields[i];
        }
        constexpr size_t kMaxTemplateBytes = 4096;
        if (type == "WTPL") {
            w->templateRml = (chunk.size() > kMaxTemplateBytes) ? chunk.substr(0, kMaxTemplateBytes) : std::move(chunk);
        } else if (w->templateRml.size() < kMaxTemplateBytes) {
            size_t rem = kMaxTemplateBytes - w->templateRml.size();
            w->templateRml += (chunk.size() > rem) ? chunk.substr(0, rem) : chunk;
        }
        if (w->templateRml.find("$wpn_icon:") != std::string::npos ||
            w->templateRml.find(":wpn}}") != std::string::npos) {
            w->hasWpnIcon = true;
        }
        return true;
    }

    // WBLK|<id>|<blockType>|<key>|<label>|<colorHex>|<extra>
    if (type == "WBLK" && fields.size() >= 5) {
        BridgeWidget* w = FindWidgetMut(Trim(fields[1]));
        if (!w || w->blocks.size() >= 16) return true;

        std::string btype = Trim(fields[2]);
        for (char& ch : btype) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

        BridgeWidgetBlock blk{};
        if (btype == "hdr" || btype == "header") blk.type = WidgetBlockType::Header;
        else if (btype == "bar") blk.type = WidgetBlockType::Bar;
        else if (btype == "kv") blk.type = WidgetBlockType::Kv;
        else if (btype == "pills" || btype == "tags") blk.type = WidgetBlockType::Pills;
        else if (btype == "timer") blk.type = WidgetBlockType::Timer;
        else if (btype == "sep" || btype == "divider") blk.type = WidgetBlockType::Divider;
        else if (btype == "row2" || btype == "grid2") blk.type = WidgetBlockType::Row2;
        else if (btype == "list" || btype == "rank") blk.type = WidgetBlockType::List;
        else if (btype == "tagrow" || btype == "pillrow") blk.type = WidgetBlockType::TagRow;
        else if (btype == "meter" || btype == "unitbar") blk.type = WidgetBlockType::Meter;
        else if (btype == "wpnicon" || btype == "weapon") blk.type = WidgetBlockType::WpnIcon;
        else if (btype == "grid" || btype == "stats") blk.type = WidgetBlockType::Grid;
        else if (btype == "hero" || btype == "streak") blk.type = WidgetBlockType::Hero;
        else if (btype == "feed" || btype == "log") blk.type = WidgetBlockType::Feed;
        else blk.type = WidgetBlockType::Text;

        if (blk.type == WidgetBlockType::WpnIcon) w->hasWpnIcon = true;

        blk.key = Trim(fields[3]);
        blk.label = fields[4];
        if (fields.size() >= 6) {
            std::string col = Trim(fields[5]);
            if (!col.empty() && col[0] == '#' && col.size() == 7) blk.colorHex = col;
        }
        if (fields.size() >= 7) {
            for (const auto& tok : Split(fields[6], ';')) {
                std::string t = Trim(tok);
                if (t.rfind("opt=", 0) == 0) {
                    blk.optKey = Trim(t.substr(4));
                } else if (t.rfind("desc_opt=", 0) == 0) {
                    blk.descOptKey = Trim(t.substr(9));
                } else if (t.rfind("dmg_opt=", 0) == 0) {
                    blk.dmgOptKey = Trim(t.substr(8));
                } else if (t.rfind("dead_opt=", 0) == 0) {
                    blk.deadOptKey = Trim(t.substr(9));
                } else if (!t.empty()) {
                    blk.styleArg = t;
                }
            }
        }
        w->blocks.push_back(std::move(blk));
        return true;
    }

    // WOPT|<id>|<optKey>|<type>|<defaultVal>|<label>
    if (type == "WOPT" && fields.size() >= 6) {
        BridgeWidget* w = FindWidgetMut(Trim(fields[1]));
        if (!w || w->options.size() >= 8) return true;
        std::string optKey = Trim(fields[2]);
        if (optKey.empty()) return true;
        for (auto& existing : w->options) {
            if (existing.key == optKey) {
                existing.defaultVal = (std::atoi(fields[4].c_str()) != 0);
                existing.label = Trim(fields[5]);
                return true;
            }
        }
        BridgeWidgetOpt opt{};
        opt.key = optKey;
        opt.defaultVal = (std::atoi(fields[4].c_str()) != 0);
        opt.label = Trim(fields[5]);
        if (opt.label.empty()) opt.label = optKey;
        w->options.push_back(std::move(opt));
        return true;
    }

    // WSET|<id>|<durSec>|<k1=v1|k2=v2|...>
    if (type == "WSET" && fields.size() >= 3) {
        BridgeWidget* w = FindWidgetMut(Trim(fields[1]));
        if (!w) return true;
        float dur = static_cast<float>(std::atof(fields[2].c_str()));
        if (!w->active) {
            w->bornAt = now;
            w->alpha = 0.0f;
        }
        w->active = true;
        w->persistent = (dur <= 0.0f);
        w->expireTime = w->persistent ? (now + 86400.0) : (now + static_cast<double>(std::clamp(dur, 0.25f, 120.0f)));
        ApplyWidgetValues(*w, fields, 3, now);
        return true;
    }

    // WSET+|<id>|<k1=v1|k2=v2|...>
    if (type == "WSET+" && fields.size() >= 3) {
        BridgeWidget* w = FindWidgetMut(Trim(fields[1]));
        if (!w) return true;
        ApplyWidgetValues(*w, fields, 2, now);
        return true;
    }

    // WCLR|<id> (or "*")
    if (type == "WCLR" && fields.size() >= 2) {
        std::string wid = Trim(fields[1]);
        for (auto& w : widgets_) {
            if (wid == "*") {
                w.active = false;
                w.persistent = false;
                w.alpha = 0.0f;
            } else if (w.id == wid && w.active) {
                // Smooth 0.35s fade-out & slide-out (matches original HITCLR / BOSSCLR polish!)
                w.persistent = false;
                w.expireTime = (std::min)(w.expireTime, now + 0.35);
            }
        }
        return true;
    }

    return false;
}

void ServerBridge::Update(double now, float dt) {
    dt = std::clamp(dt, 0.001f, 0.1f);
    const bool freezePreview = ConfigMenu::Instance().IsDragMode();
    if (freezePreview) {
        for (auto& p : panels_) p.expireTime = (std::max)(p.expireTime, now + 2.5);
        for (auto& w : widgets_) {
            if (w.active && !w.persistent) w.expireTime = (std::max)(w.expireTime, now + 2.5);
        }
    }

    // 1. Main-HUD docked Buff Badges countdown (BUFF|)
    for (auto it = buffBadges_.begin(); it != buffBadges_.end();) {
        if (!it->isPermanent) {
            it->remainSec -= dt;
            if (it->remainSec <= 0.0f) {
                it = buffBadges_.erase(it);
                continue;
            }
            int sec = static_cast<int>(std::ceil(it->remainSec));
            it->timeTag = std::to_string(sec) + "s";
        }
        ++it;
    }

    // 2. Generic Bridge panels smooth step-in / step-out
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

    // 6. Open Bridge v2 Declarative Widgets (smooth fade-in/out + 60fps local timers & bar trails)
    for (auto& w : widgets_) {
        if (!w.active) continue;
        if (!w.persistent && now >= w.expireTime) {
            w.active = false;
            w.alpha = 0.0f;
            continue;
        }
        float age = static_cast<float>(now - w.bornAt);
        float inT = std::clamp(age / 0.16f, 0.0f, 1.0f);
        float easeIn = 1.0f - (1.0f - inT) * (1.0f - inT) * (1.0f - inT);
        float outT = w.persistent ? 1.0f : std::clamp(static_cast<float>(w.expireTime - now) / 0.35f, 0.0f, 1.0f);
        w.alpha = easeIn * outT;
        w.slidePx = (1.0f - easeIn) * 14.0f + (1.0f - outT) * 10.0f;

        for (auto& blk : w.blocks) {
            if (blk.type == WidgetBlockType::Bar) {
                if (blk.styleArg == "hairline") {
                    float diff = blk.targetPct - blk.smoothPct;
                    if (std::fabs(diff) < 0.05f) {
                        blk.smoothPct = blk.targetPct;
                    } else {
                        float speed = (diff > 0.0f) ? (std::max)(18.0f, diff * 4.5f) : (std::max)(30.0f, -diff * 7.0f);
                        float step = speed * dt;
                        if (std::fabs(diff) <= step) blk.smoothPct = blk.targetPct;
                        else blk.smoothPct += (diff > 0.0f ? step : -step);
                    }
                    if (blk.previewPct < blk.targetPct) blk.previewPct = blk.targetPct;
                    else if (blk.previewPct > blk.targetPct) blk.previewPct = (std::max)(blk.targetPct, blk.previewPct - 45.0f * dt);
                    if (blk.recentDelta > 0) {
                        if (now >= blk.deltaFadeAt) {
                            blk.recentDelta = 0;
                            blk.deltaAlpha = 0.0f;
                        } else {
                            double rem = blk.deltaFadeAt - now;
                            blk.deltaAlpha = (rem < 0.6) ? static_cast<float>(rem / 0.6) : 1.0f;
                        }
                    }
                } else {
                    if (blk.trailPct > blk.smoothPct) {
                        float gap = blk.trailPct - blk.smoothPct;
                        blk.trailPct = (std::max)(blk.smoothPct, blk.trailPct - (std::max)(24.0f, gap * 3.0f) * dt);
                    } else {
                        blk.trailPct = blk.smoothPct;
                    }
                }
            } else if (blk.type == WidgetBlockType::Meter) {
                if (blk.trailPct > blk.smoothPct) {
                    float gap = blk.trailPct - blk.smoothPct;
                    blk.trailPct = (std::max)(blk.smoothPct, blk.trailPct - (std::max)(28.0f, gap * 3.2f) * dt);
                } else {
                    blk.trailPct = blk.smoothPct;
                }
            } else if (blk.type == WidgetBlockType::Text && blk.styleArg == "summary") {
                if (!freezePreview && blk.timerRemain > 0.0f) {
                    blk.timerRemain = (std::max)(0.0f, blk.timerRemain - dt);
                }
            } else if (blk.type == WidgetBlockType::Timer) {
                if (!freezePreview && blk.timerRemain > 0.0f) {
                    blk.timerRemain = (std::max)(0.0f, blk.timerRemain - dt);
                }
            } else if (blk.type == WidgetBlockType::Hero) {
                if (blk.heroPop > 0.0f) blk.heroPop = (std::max)(0.0f, blk.heroPop - dt * 4.2f);
                if (blk.heroFlash > 0.0f) blk.heroFlash = (std::max)(0.0f, blk.heroFlash - dt * 2.8f);
                if (blk.heroLastCount > 0) blk.heroEnter = (std::min)(1.0f, blk.heroEnter + dt * 5.8f);
                else blk.heroEnter = 0.0f;
                if (!freezePreview && blk.timerRemain > 0.0f) {
                    blk.timerRemain = (std::max)(0.0f, blk.timerRemain - dt);
                }
            } else if (blk.type == WidgetBlockType::Feed) {
                for (auto it = blk.feedItems.begin(); it != blk.feedItems.end();) {
                    if (freezePreview) it->expireAt = (std::max)(it->expireAt, now + 2.5);
                    if (now >= it->expireAt) {
                        it = blk.feedItems.erase(it);
                    } else {
                        float fAge = static_cast<float>(now - it->bornAt);
                        float fRem = static_cast<float>(it->expireAt - now);
                        float fIn = std::clamp(fAge / 0.18f, 0.0f, 1.0f);
                        float fEase = 1.0f - (1.0f - fIn) * (1.0f - fIn) * (1.0f - fIn);
                        float fOut = std::clamp(fRem / 0.48f, 0.0f, 1.0f);
                        it->alpha = fEase * fOut;
                        it->slideX = (1.0f - fEase) * 24.0f + (1.0f - fOut) * 14.0f;
                        ++it;
                    }
                }
            }
        }
    }
}

std::string ServerBridge::CurrentServerScope() const {
    if (!serverName_.empty()) {
        std::string s = serverName_;
        for (char& ch : s) {
            if (ch == '[' || ch == ']' || ch == '=' || ch == '\r' || ch == '\n') ch = '_';
        }
        return s;
    }
    return "default";
}

std::string ServerBridge::PrefKey(const std::string& id) const {
    return CurrentServerScope() + "/" + id;
}

BridgeWidget* ServerBridge::FindWidgetMut(const std::string& id) {
    for (auto& w : widgets_) {
        if (w.id == id) return &w;
    }
    return nullptr;
}

const BridgeWidget* ServerBridge::FindWidget(const std::string& id) const {
    for (const auto& w : widgets_) {
        if (w.id == id) return &w;
    }
    return nullptr;
}

void ServerBridge::ApplyWidgetValues(BridgeWidget& w, const std::vector<std::string>& fields, size_t startIdx, double now) {
    for (size_t i = startIdx; i < fields.size(); ++i) {
        const std::string& kv = fields[i];
        size_t eq = kv.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string k = Trim(kv.substr(0, eq));
        std::string v = kv.substr(eq + 1);

        // Special meta keys
        if (k == "_accent") {
            std::string acc = Trim(v);
            if (!acc.empty() && acc[0] == '#' && acc.size() == 7) w.accentHex = acc;
            continue;
        }
        if (k == "_clear") {
            if (std::atoi(v.c_str()) != 0) {
                w.values.clear();
                w.valueUpdatedAt.clear();
            }
            continue;
        }

        w.values[k] = v;
        w.valueUpdatedAt[k] = now;

        for (auto& blk : w.blocks) {
            if (blk.key != k) continue;
            if (blk.type == WidgetBlockType::Bar) {
                if (v.empty()) {
                    blk.smoothPct = 0.0f;
                    blk.targetPct = 0.0f;
                    blk.trailPct = 0.0f;
                    blk.lastEntityKey.clear();
                    continue;
                }
                auto parts = Split(v, ';');
                const std::string& numStr = parts[0];
                float pct = 0.0f;
                size_t sl = numStr.find('/');
                if (sl != std::string::npos) {
                    float cur = static_cast<float>(std::atof(numStr.substr(0, sl).c_str()));
                    float mx = (std::max)(0.001f, static_cast<float>(std::atof(numStr.substr(sl + 1).c_str())));
                    pct = std::clamp(cur * 100.0f / mx, 0.0f, 100.0f);
                } else {
                    pct = std::clamp(static_cast<float>(std::atof(numStr.c_str())), 0.0f, 100.0f);
                }
                if (blk.styleArg == "hairline") {
                    int delta = (parts.size() >= 2) ? std::atoi(parts[1].c_str()) : 0;
                    if (blk.targetPct <= 0.0f && blk.smoothPct <= 0.0f) blk.smoothPct = pct;
                    else if (delta > 0 && pct < blk.smoothPct) {
                        // Level-up XP wraparound: restart smoothly from 0%
                        blk.smoothPct = 0.0f;
                        blk.previewPct = pct;
                    }
                    blk.targetPct = pct;
                    if (delta > 0) {
                        blk.recentDelta = (now < blk.deltaFadeAt) ? (blk.recentDelta + delta) : delta;
                        blk.deltaFadeAt = now + 2.4;
                        blk.deltaAlpha = 1.0f;
                        blk.previewPct = (std::max)(blk.previewPct, pct);
                    }
                } else {
                    std::string entKey = (parts.size() >= 3) ? parts[2] : "";
                    if (!entKey.empty() && entKey != blk.lastEntityKey) {
                        blk.lastEntityKey = entKey;
                        blk.trailPct = pct;
                    } else if (blk.trailPct < pct) {
                        blk.trailPct = pct;
                    }
                    blk.smoothPct = pct;
                }
            } else if (blk.type == WidgetBlockType::Meter) {
                if (v.empty()) {
                    blk.smoothPct = 0.0f;
                    blk.trailPct = 0.0f;
                    blk.lastEntityKey.clear();
                    continue;
                }
                // Format: flags;affix;name;hp/max;lastDmg;extra
                auto parts = Split(v, ';');
                int flags = (parts.size() >= 1) ? std::atoi(parts[0].c_str()) : 0;
                std::string entName = (parts.size() >= 3) ? parts[2] : "";
                float pct = 0.0f;
                if ((flags & 1) != 0) {
                    pct = 0.0f;
                } else if ((flags & 8) != 0) {
                    pct = 100.0f;
                } else if (parts.size() >= 4) {
                    size_t sl = parts[3].find('/');
                    if (sl != std::string::npos) {
                        float cur = static_cast<float>(std::atof(parts[3].substr(0, sl).c_str()));
                        float mx = (std::max)(0.001f, static_cast<float>(std::atof(parts[3].substr(sl + 1).c_str())));
                        pct = std::clamp(cur * 100.0f / mx, 0.0f, 100.0f);
                    }
                }
                if (entName != blk.lastEntityKey) {
                    blk.lastEntityKey = entName;
                    blk.trailPct = pct;
                } else if (blk.trailPct < pct) {
                    blk.trailPct = pct;
                }
                if ((flags & 1) != 0 && blk.smoothPct > 0.0f && !entName.empty()) {
                    SystemUiRouter::Instance().NotifyTargetKilled(entName, now);
                }
                blk.smoothPct = pct;
            } else if (blk.type == WidgetBlockType::Text && blk.styleArg == "banner") {
                if (!v.empty()) {
                    bannerPulseStartAt_ = now;
                }
            } else if (blk.type == WidgetBlockType::Text && blk.styleArg == "summary") {
                if (v.empty()) {
                    blk.timerRemain = 0.0f;
                } else {
                    auto parts = Split(v, ';');
                    float ttl = (parts.size() >= 4) ? static_cast<float>(std::atof(parts[3].c_str())) : 4.0f;
                    ttl = std::clamp(ttl, 0.5f, 30.0f);
                    blk.timerMax = ttl;
                    blk.timerRemain = ttl;
                }
            } else if (blk.type == WidgetBlockType::Timer) {
                size_t sl = v.find('/');
                if (sl != std::string::npos) {
                    blk.timerRemain = (std::max)(0.0f, static_cast<float>(std::atof(v.substr(0, sl).c_str())));
                    blk.timerMax = (std::max)(0.1f, static_cast<float>(std::atof(v.substr(sl + 1).c_str())));
                } else {
                    float rem = (std::max)(0.0f, static_cast<float>(std::atof(v.c_str())));
                    blk.timerRemain = rem;
                    if (rem > blk.timerMax) blk.timerMax = (std::max)(0.1f, rem);
                }
            } else if (blk.type == WidgetBlockType::Hero) {
                // Format: count;tier;tierName;rem/max;subText
                if (v.empty()) {
                    blk.heroLastCount = 0;
                    blk.timerRemain = 0.0f;
                    continue;
                }
                auto parts = Split(v, ';');
                int cnt = (parts.size() >= 1) ? std::atoi(parts[0].c_str()) : 0;
                if (cnt > blk.heroLastCount && cnt > 0) {
                    blk.heroPop = 1.0f;
                    blk.heroFlash = 1.0f;
                }
                blk.heroLastCount = cnt;
                if (parts.size() >= 4) {
                    size_t sl = parts[3].find('/');
                    if (sl != std::string::npos) {
                        blk.timerRemain = (std::max)(0.0f, static_cast<float>(std::atof(parts[3].substr(0, sl).c_str())));
                        blk.timerMax = (std::max)(0.1f, static_cast<float>(std::atof(parts[3].substr(sl + 1).c_str())));
                    }
                }
            } else if (blk.type == WidgetBlockType::Feed) {
                if (v.empty()) {
                    blk.feedItems.clear();
                } else if (v[0] == '+') {
                    // Format: +kind;left;tags;right
                    auto parts = Split(v.substr(1), ';');
                    WidgetFeedEntry fe{};
                    fe.kind = (parts.size() >= 1) ? Trim(parts[0]) : "kill";
                    fe.left = (parts.size() >= 2) ? parts[1] : "";
                    fe.tags = (parts.size() >= 3) ? parts[2] : "";
                    fe.right = (parts.size() >= 4) ? parts[3] : "";
                    fe.bornAt = now;
                    fe.expireAt = now + 5.2;
                    fe.alpha = 0.0f;
                    fe.slideX = 24.0f;
                    blk.feedItems.push_back(std::move(fe));
                    if (blk.feedItems.size() > 5) {
                        blk.feedItems.erase(blk.feedItems.begin());
                    }
                }
            }
        }
    }
}

bool ServerBridge::IsWidgetEnabled(const std::string& id) const {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end() && it->second.hasEnabled) return it->second.enabled;
    return true;
}

float ServerBridge::GetWidgetScale(const std::string& id) const {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end() && it->second.hasScale) return std::clamp(it->second.scale, 0.55f, 1.80f);
    return 1.0f;
}

float ServerBridge::GetWidgetX(const std::string& id) const {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end() && it->second.hasPos) return std::clamp(it->second.xPct, 0.5f, 99.5f);
    if (const BridgeWidget* w = FindWidget(id)) return w->defX;
    return 2.0f;
}

float ServerBridge::GetWidgetY(const std::string& id) const {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end() && it->second.hasPos) return std::clamp(it->second.yPct, 1.0f, 96.0f);
    if (const BridgeWidget* w = FindWidget(id)) return w->defY;
    return 42.0f;
}

bool ServerBridge::GetWidgetOpt(const std::string& id, const std::string& optKey, bool defaultVal) const {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end()) {
        auto oit = it->second.opts.find(optKey);
        if (oit != it->second.opts.end()) return oit->second;
    }
    return defaultVal;
}

void ServerBridge::SetWidgetEnabled(const std::string& id, bool enabled) {
    auto& p = widgetPrefs_[PrefKey(id)];
    p.hasEnabled = true;
    p.enabled = enabled;
    SaveWidgetPrefs();
}

void ServerBridge::SetWidgetScale(const std::string& id, float scale) {
    auto& p = widgetPrefs_[PrefKey(id)];
    p.hasScale = true;
    p.scale = std::clamp(scale, 0.55f, 1.80f);
    SaveWidgetPrefs();
}

void ServerBridge::SetWidgetPos(const std::string& id, float xPct, float yPct) {
    auto& p = widgetPrefs_[PrefKey(id)];
    p.hasPos = true;
    p.xPct = std::clamp(xPct, 0.5f, 99.5f);
    p.yPct = std::clamp(yPct, 1.0f, 96.0f);
    SaveWidgetPrefs();
}

void ServerBridge::ResetWidgetPos(const std::string& id) {
    auto it = widgetPrefs_.find(PrefKey(id));
    if (it != widgetPrefs_.end()) {
        it->second.hasPos = false;
        it->second.hasScale = false;
        SaveWidgetPrefs();
    }
}

void ServerBridge::ResetAllWidgetLayouts() {
    if (!widgetPrefsLoaded_) LoadWidgetPrefs();
    for (auto& kv : widgetPrefs_) {
        kv.second.hasPos = false;
        kv.second.hasScale = false;
    }
    SaveWidgetPrefs();
}

void ServerBridge::ResetAllWidgetPrefs() {
    widgetPrefsLoaded_ = true;
    widgetPrefs_.clear();
    SaveWidgetPrefs();
    if (connected_) {
        for (const auto& w : widgets_) {
            for (const auto& opt : w.options) {
                char cmd[128];
                std::snprintf(cmd, sizeof(cmd), ".sdiv_opt %s %s %d\n",
                              w.id.c_str(), opt.key.c_str(), opt.defaultVal ? 1 : 0);
                if (g_engfuncs.pfnServerCmd) g_engfuncs.pfnServerCmd(cmd);
                else if (g_engfuncs.pfnClientCmd) g_engfuncs.pfnClientCmd(cmd);
            }
        }
    }
}

void ServerBridge::SetWidgetOpt(const std::string& id, const std::string& optKey, bool value) {
    auto& p = widgetPrefs_[PrefKey(id)];
    p.opts[optKey] = value;
    SaveWidgetPrefs();
    // Notify the bridge server via direct pfnServerCmd so AngelScript CClientCommand always receives it
    if (connected_) {
        char cmd[128];
        std::snprintf(cmd, sizeof(cmd), ".sdiv_opt %s %s %d\n", id.c_str(), optKey.c_str(), value ? 1 : 0);
        if (g_engfuncs.pfnServerCmd) {
            g_engfuncs.pfnServerCmd(cmd);
        } else if (g_engfuncs.pfnClientCmd) {
            g_engfuncs.pfnClientCmd(cmd);
        }
    }
}

void ServerBridge::LoadWidgetPrefs() {
    widgetPrefsLoaded_ = true;
    widgetPrefs_.clear();
    const std::string& root = GetAssetRootDir();
    if (root.empty()) return;
    std::filesystem::path file = std::filesystem::path(root) / "bridge_widgets.ini";
    std::ifstream ifs(file);
    if (!ifs.is_open()) return;

    std::string curSection;
    std::string line;
    while (std::getline(ifs, line)) {
        std::string t = Trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        if (t.front() == '[' && t.back() == ']' && t.size() > 2) {
            curSection = Trim(t.substr(1, t.size() - 2));
            continue;
        }
        if (curSection.empty()) continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string k = Trim(t.substr(0, eq));
        std::string v = Trim(t.substr(eq + 1));
        auto& p = widgetPrefs_[curSection];
        if (k == "enabled") {
            p.hasEnabled = true;
            p.enabled = (std::atoi(v.c_str()) != 0);
        } else if (k == "scale") {
            p.hasScale = true;
            p.scale = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.55f, 1.80f);
        } else if (k == "x") {
            p.hasPos = true;
            p.xPct = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.5f, 99.5f);
        } else if (k == "y") {
            p.hasPos = true;
            p.yPct = std::clamp(static_cast<float>(std::atof(v.c_str())), 1.0f, 96.0f);
        } else if (k.rfind("opt.", 0) == 0 && k.size() > 4) {
            p.opts[k.substr(4)] = (std::atoi(v.c_str()) != 0);
        }
    }
}

void ServerBridge::SaveWidgetPrefs() const {
    const std::string& root = GetAssetRootDir();
    if (root.empty()) return;
    std::filesystem::path file = std::filesystem::path(root) / "bridge_widgets.ini";
    std::ofstream ofs(file, std::ios::trunc);
    if (!ofs.is_open()) return;
    ofs << "# ProjectSvenDivision Open Bridge v2 Per-Server Widget Preferences\n";
    for (const auto& kv : widgetPrefs_) {
        const auto& p = kv.second;
        ofs << "\n[" << kv.first << "]\n";
        if (p.hasEnabled) ofs << "enabled=" << (p.enabled ? 1 : 0) << "\n";
        if (p.hasScale) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", p.scale);
            ofs << "scale=" << buf << "\n";
        }
        if (p.hasPos) {
            char xb[32], yb[32];
            std::snprintf(xb, sizeof(xb), "%.2f", p.xPct);
            std::snprintf(yb, sizeof(yb), "%.2f", p.yPct);
            ofs << "x=" << xb << "\n";
            ofs << "y=" << yb << "\n";
        }
        for (const auto& okv : p.opts) {
            ofs << "opt." << okv.first << "=" << (okv.second ? 1 : 0) << "\n";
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
