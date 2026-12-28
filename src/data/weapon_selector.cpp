#include "data/weapon_selector.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "render/config_menu.h"

#include <keydefs.h>
#include <weaponinfo.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace sdiv {

namespace {

void PlayWpnSfx(const char* soundPath, float volume = 0.85f) {
    if (g_engfuncs.pfnPlaySoundByName && soundPath && soundPath[0]) {
        g_engfuncs.pfnPlaySoundByName(soundPath, volume);
    }
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

int ParseSlotKey(int keynum, const char* binding) {
    if (binding && std::strncmp(binding, "slot", 4) == 0 &&
        std::isdigit(static_cast<unsigned char>(binding[4]))) {
        int n = std::atoi(binding + 4);
        if (n >= 1 && n <= 10) {
            return n - 1; // 0..9
        }
    }
    if (keynum >= '1' && keynum <= '9') {
        return keynum - '1';
    }
    if (keynum == '0') {
        return 9;
    }
    return -1;
}

} // namespace

WeaponSelector& WeaponSelector::Instance() {
    static WeaponSelector instance;
    return instance;
}

void WeaponSelector::Reset() {
    records_.clear();
    ammoCounts_.clear();
    activeWeaponId_ = 0;
    lastWeaponId_ = 0;
    lastDropAt_ = -100.0;
    suppressAttackUntilSwitch_ = false;
    suppressAttackFromWeaponId_ = 0;
    suppressAttackKey_ = 0;
    open_ = false;
    fastFlash_ = false;
    selectedSlot_ = 0;
    selectedWeaponId_ = 0;
    alpha_ = 0.0f;
    slideY_ = 0.0f;
    ++gridVersion_;
    ++selectionVersion_;
}

void WeaponSelector::OnResetHud() {
    // Do NOT wipe owned flags here; HUD_TxferPredictionData (weapon_data_s[256]) is the
    // authoritative per-frame ownership source on Sven Co-op (same as vanilla CHudAmmo).
    suppressAttackUntilSwitch_ = false;
    suppressAttackFromWeaponId_ = 0;
    suppressAttackKey_ = 0;
    open_ = false;
    fastFlash_ = false;
    selectedWeaponId_ = 0;
    ++gridVersion_;
    ++selectionVersion_;
}

std::string WeaponSelector::ResolveSpritePath(const WeaponRecord& rec) {
    std::string base = !rec.custSpriteName.empty() ? rec.custSpriteName : rec.def.name;
    if (base.empty()) return {};
    if (!rec.custSpriteDir.empty() && base.find('/') == std::string::npos && base.find('\\') == std::string::npos) {
        std::string dir = rec.custSpriteDir;
        while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
        if (!dir.empty()) {
            return dir + "/" + base;
        }
    }
    return base;
}

std::string WeaponSelector::FormatWeaponLabel(const std::string& raw) {
    if (raw.empty()) return "WEAPON";
    std::string s = raw;
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1 < s.size()) {
        s = s.substr(slash + 1);
    }
    constexpr const char* kEnginePrefix = "weapon_";
    constexpr size_t kEnginePrefixLen = 7;
    if (s.size() > kEnginePrefixLen && _strnicmp(s.c_str(), kEnginePrefix, kEnginePrefixLen) == 0) {
        s = s.substr(kEnginePrefixLen);
    }
    for (char& ch : s) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    if (s.size() > 20) s.resize(20);
    return s;
}

void WeaponSelector::OnWeaponDef(const WeaponDef& def) {
    if (def.id <= 0) return;
    auto& rec = records_[def.id];
    int prevClip = rec.clip;
    int prevMaxClip = rec.def.observedMaxClip;
    bool wasOwned = rec.owned;
    std::string prevDir = rec.custSpriteDir;
    std::string prevSpr = rec.custSpriteName;

    rec.def = def;
    if (prevMaxClip > rec.def.observedMaxClip) {
        rec.def.observedMaxClip = prevMaxClip;
    }
    rec.custSpriteDir = std::move(prevDir);
    rec.custSpriteName = std::move(prevSpr);
    rec.owned = wasOwned;
    rec.clip = prevClip;
    rec.displayName = FormatWeaponLabel(!rec.custSpriteName.empty() ? rec.custSpriteName : def.name);
    ++gridVersion_;
}

void WeaponSelector::OnCustWeapon(int id, const std::string& spriteDir) {
    if (id <= 0) return;
    auto& rec = records_[id];
    // Per official Sven Co-op ammo.cpp (MsgFunc_CustWeapon), CustWeapon ALWAYS carries szCustomDirectory.
    if (rec.custSpriteDir != spriteDir) {
        rec.custSpriteDir = spriteDir;
        ++gridVersion_;
    }
}

void WeaponSelector::OnWeaponSpr(int id, const std::string& sprName) {
    if (id <= 0 || sprName.empty()) return;
    auto& rec = records_[id];
    if (rec.custSpriteName != sprName) {
        rec.custSpriteName = sprName;
        rec.displayName = FormatWeaponLabel(sprName);
        ++gridVersion_;
    }
}

void WeaponSelector::OnWeaponPickup(int id) {
    if (id <= 0) return;
    auto& rec = records_[id];
    rec.def.id = id;
    if (!rec.owned) {
        rec.owned = true;
        ++gridVersion_;
    }
}

std::string WeaponSelector::ResolveSpritePathByName(const std::string& rawName, const std::string& modelPathHint) const {
    if (rawName.empty()) return {};
    std::string target = rawName;
    size_t slash = target.find_last_of("/\\");
    if (slash != std::string::npos && slash + 1 < target.size()) {
        target = target.substr(slash + 1);
    }
    const std::string withWpn = (_strnicmp(target.c_str(), "weapon_", 7) == 0)
                                    ? target
                                    : ("weapon_" + target);

    auto toLow = [](std::string s) {
        for (char& c : s) {
            if (c == '\\') c = '/';
            else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    };

    // 1. Exact match against registered WeaponList / CustWeapon records
    for (const auto& kv : records_) {
        const auto& rec = kv.second;
        const bool matchDef = !rec.def.name.empty() &&
                              (_stricmp(rec.def.name.c_str(), target.c_str()) == 0 ||
                               _stricmp(rec.def.name.c_str(), withWpn.c_str()) == 0);
        std::string sprBase = rec.custSpriteName;
        size_t sSl = sprBase.find_last_of("/\\");
        if (sSl != std::string::npos && sSl + 1 < sprBase.size()) sprBase = sprBase.substr(sSl + 1);
        const bool matchSpr = !sprBase.empty() &&
                              (_stricmp(sprBase.c_str(), target.c_str()) == 0 ||
                               _stricmp(sprBase.c_str(), withWpn.c_str()) == 0);
        if (matchDef || matchSpr) {
            std::string resolved = ResolveSpritePath(rec);
            if (!resolved.empty()) return resolved;
        }
    }

    // 2. Smart fuzzy match for third-party / prefixed custom weapons (e.g. w_grease.mdl -> weapon_npw_ins2_greasegun)
    std::string stem = toLow(target);
    if (stem.rfind("weapon_", 0) == 0) stem = stem.substr(7);
    else if (stem.rfind("w_", 0) == 0) stem = stem.substr(2);
    if (stem.size() >= 2 && !records_.empty()) {
        std::vector<std::string> dirHints;
        if (!modelPathHint.empty()) {
            std::string ml = toLow(modelPathHint);
            size_t start = 0;
            while (start < ml.size()) {
                size_t pos = ml.find('/', start);
                if (pos == std::string::npos) break;
                std::string tok = ml.substr(start, pos - start);
                if (tok.size() >= 2 && tok != "models" && tok != "weapon" && tok != "weapons" && tok != "wpn") {
                    dirHints.push_back(std::move(tok));
                }
                start = pos + 1;
            }
        }

        int bestScore = 0;
        std::string bestResolved;
        for (const auto& kv : records_) {
            const auto& rec = kv.second;
            std::string resolved = ResolveSpritePath(rec);
            if (resolved.empty()) continue;
            std::string resLow = toLow(resolved);
            std::string candBase = resLow;
            size_t cSl = candBase.find_last_of('/');
            if (cSl != std::string::npos) candBase = candBase.substr(cSl + 1);
            if (candBase.rfind("weapon_", 0) == 0) candBase = candBase.substr(7);

            int score = 0;
            if (candBase == stem) {
                score = 100;
            } else if (candBase.size() > stem.size() &&
                       candBase.compare(candBase.size() - stem.size(), stem.size(), stem) == 0 &&
                       (candBase[candBase.size() - stem.size() - 1] == '_' || stem.size() >= 4)) {
                score = 86;
            } else if (stem.size() >= 4) {
                size_t p = candBase.find(stem);
                if (p != std::string::npos) {
                    const bool boundary = (p == 0 || candBase[p - 1] == '_');
                    const int extraChars = static_cast<int>(candBase.size() - stem.size());
                    score = (boundary ? 74 : 64) - (std::min)(16, extraChars);
                }
            }
            if (score >= 55) {
                for (const auto& dt : dirHints) {
                    if (resLow.find(dt) != std::string::npos) score += 20;
                }
                if (score > bestScore) {
                    bestScore = score;
                    bestResolved = resolved;
                }
            }
        }
        if (bestScore >= 55 && !bestResolved.empty()) {
            return bestResolved;
        }
    }
    return rawName;
}

bool WeaponSelector::GetWeaponDisplayAndSprite(int id, std::string& outLabel, std::string& outSpritePath) const {
    auto it = records_.find(id);
    if (it == records_.end()) return false;
    const auto& rec = it->second;
    outSpritePath = ResolveSpritePath(rec);
    if (!rec.displayName.empty()) {
        outLabel = rec.displayName;
    } else if (!outSpritePath.empty()) {
        outLabel = FormatWeaponLabel(outSpritePath);
    } else if (!rec.def.name.empty()) {
        outLabel = FormatWeaponLabel(rec.def.name);
    } else {
        return false;
    }
    return true;
}

void WeaponSelector::OnCurWeapon(int state, int id, int clip, int clip2) {
    const double now = GetHudState().elapsedTime;
    if (id <= 0) {
        if (state == 0 && id < 0) {
            // SendNoCurrentWeapon(0, -1, 0, 0) -> weapons stripped / empty hands
            for (auto& kv : records_) {
                kv.second.owned = false;
            }
            activeWeaponId_ = 0;
            open_ = false;
            suppressAttackUntilSwitch_ = false;
            suppressAttackKey_ = 0;
            ++gridVersion_;
        }
        return;
    }

    auto& rec = records_[id];
    rec.def.id = id;
    bool changed = (!rec.owned || rec.clip != clip || rec.clip2 != clip2);
    rec.owned = true;
    rec.clip = clip;
    rec.clip2 = clip2;
    if (clip > rec.def.observedMaxClip) {
        rec.def.observedMaxClip = clip;
    }

    if (state != 0) {
        if (suppressAttackUntilSwitch_ && id != suppressAttackFromWeaponId_) {
            // Server confirmed weapon switch & started Deploy(); release IN_ATTACK guard so
            // holding LMB through Deploy() automatically fires the moment the weapon is ready!
            suppressAttackUntilSwitch_ = false;
            suppressAttackKey_ = 0;
        }
        if (activeWeaponId_ > 0 && activeWeaponId_ != id) {
            // If player just ran "drop" within 0.45s and active weapon switched away, prune dropped gun!
            if ((now - lastDropAt_) <= 0.45) {
                auto prevIt = records_.find(activeWeaponId_);
                if (prevIt != records_.end()) {
                    prevIt->second.owned = false;
                }
                lastDropAt_ = -100.0;
            } else {
                lastWeaponId_ = activeWeaponId_;
            }
            changed = true;
        } else if (activeWeaponId_ != id) {
            changed = true;
        }
        activeWeaponId_ = id;
    }
    if (changed) {
        ++gridVersion_;
    }
}

void WeaponSelector::OnAmmoUpdate(int ammoIdx, int count) {
    if (ammoIdx < 0) return;
    int clamped = (std::max)(0, count);
    auto it = ammoCounts_.find(ammoIdx);
    if (it == ammoCounts_.end() || it->second != clamped) {
        ammoCounts_[ammoIdx] = clamped;
        ++gridVersion_;
    }
}

void WeaponSelector::SyncPredictionWeapons(const weapon_data_s* weaponDataArray) {
    if (!weaponDataArray) return;
    // Authoritative Sven Co-op 5.x ownership table: server GetWeaponData() zeroes all 256 entries
    // and fills weaponDataArray[id].m_iId = id & m_iClip for EVERY owned weapon (vanilla + custom!).
    bool changed = false;
    for (auto& kv : records_) {
        const int id = kv.first;
        if (id <= 0 || id >= 256) continue;
        const weapon_data_s& wd = weaponDataArray[id];
        if (wd.m_iId > 0) {
            if (!kv.second.owned) {
                kv.second.owned = true;
                changed = true;
            }
            if ((wd.m_iClip >= 0 || kv.second.clip < 0) && kv.second.clip != wd.m_iClip) {
                kv.second.clip = wd.m_iClip;
                changed = true;
            }
            if (wd.m_iClip > kv.second.def.observedMaxClip) {
                kv.second.def.observedMaxClip = wd.m_iClip;
            }
        } else if (kv.second.owned) {
            kv.second.owned = false;
            changed = true;
        }
    }
    if (changed) {
        ++gridVersion_;
    }
    if (open_ && selectedWeaponId_ > 0) {
        auto it = records_.find(selectedWeaponId_);
        if (it == records_.end() || !it->second.owned) {
            open_ = false;
            fastFlash_ = false;
        }
    }
}

bool WeaponSelector::ComputeHasAmmo(const WeaponRecord& rec) const {
    if (rec.def.ammo1 < 0 && rec.def.ammo2 < 0) return true; // Melee / infinite
    if (rec.clip > 0 || rec.clip2 > 0) return true;
    if (rec.def.ammo1 >= 0) {
        auto it = ammoCounts_.find(rec.def.ammo1);
        if (it != ammoCounts_.end() && it->second > 0) return true;
    }
    if (rec.def.ammo2 >= 0) {
        auto it = ammoCounts_.find(rec.def.ammo2);
        if (it != ammoCounts_.end() && it->second > 0) return true;
    }
    return false;
}

std::vector<int> WeaponSelector::GetSortedSlotWeaponIds(int slot) const {
    std::vector<int> ids;
    for (const auto& kv : records_) {
        const auto& r = kv.second;
        if (!r.owned || r.def.id <= 0 || r.def.name.empty()) continue;
        if (r.def.slot == slot) {
            ids.push_back(r.def.id);
        }
    }
    std::sort(ids.begin(), ids.end(), [&](int a, int b) {
        const auto& ra = records_.at(a);
        const auto& rb = records_.at(b);
        if (ra.def.slotPos != rb.def.slotPos) return ra.def.slotPos < rb.def.slotPos;
        return a < b;
    });
    return ids;
}

std::vector<int> WeaponSelector::GetAllSortedOwnedIds() const {
    std::vector<int> all;
    for (int s = 0; s < 10; ++s) {
        auto slotIds = GetSortedSlotWeaponIds(s);
        all.insert(all.end(), slotIds.begin(), slotIds.end());
    }
    return all;
}

void WeaponSelector::EquipWeaponId(int id, double now, bool flashBanner) {
    auto it = records_.find(id);
    if (it == records_.end() || it->second.def.name.empty()) return;

    if (g_engfuncs.pfnClientCmd) {
        std::string cmd = "use " + it->second.def.name + "\n";
        g_engfuncs.pfnClientCmd(const_cast<char*>(cmd.c_str()));
    }

    // Play authentic GoldSrc equip sound: always on manual confirm; on fastswitch only when switching weapon
    if (!flashBanner || id != activeWeaponId_) {
        PlayWpnSfx("common/wpn_select.wav", 0.90f);
    }

    if (flashBanner) {
        const int newSlot = std::clamp(it->second.def.slot, 0, 9);
        const bool gridDiff = (!open_ || !fastFlash_ || selectedSlot_ != newSlot);
        const bool selDiff = (selectedWeaponId_ != id);
        if (!open_) bornAt_ = now;
        open_ = true;
        fastFlash_ = true;
        selectedSlot_ = newSlot;
        selectedWeaponId_ = id;
        expireAt_ = now + 1.45;
        if (gridDiff) ++gridVersion_;
        if (selDiff || gridDiff) ++selectionVersion_;
    } else {
        open_ = false;
        fastFlash_ = false;
    }
}

void WeaponSelector::CloseSelector(double /*now*/) {
    if (open_ && !fastFlash_) {
        PlayWpnSfx("common/wpn_hudoff.wav", 0.80f);
    }
    open_ = false;
    fastFlash_ = false;
}

bool WeaponSelector::HandleKeyEvent(int down, int keynum, const char* binding) {
    if (!down && suppressAttackUntilSwitch_ &&
        (keynum == suppressAttackKey_ || keynum == K_MOUSE1)) {
        suppressAttackUntilSwitch_ = false;
        suppressAttackKey_ = 0;
    }
    if (!IsWeaponSelectorEnabled() || !IsVitalsEnabled()) {
        suppressAttackUntilSwitch_ = false;
        suppressAttackKey_ = 0;
        return false;
    }
    const auto& hud = GetHudState();
    if (!hud.inGame || hud.hideCombatHud || ConfigMenu::Instance().IsOpen() ||
        SystemUiRouter::Instance().IsMenuDisplayed()) {
        if (!hud.inGame || hud.hideCombatHud) {
            suppressAttackUntilSwitch_ = false;
            suppressAttackKey_ = 0;
        }
        return false;
    }

    // Spy on "drop" keybind so we immediately prune dropped weapon when CurWeapon switches away
    if (down && binding && std::strstr(binding, "drop") != nullptr) {
        lastDropAt_ = hud.elapsedTime;
        return false;
    }

    const double now = hud.elapsedTime;
    const float fastSwitch = g_engfuncs.pfnGetCvarFloat ? g_engfuncs.pfnGetCvarFloat("hud_fastswitch") : 0.0f;

    // Never swallow key-up events so -attack / -attack2 can never get stuck!
    if (!down) {
        if (suppressAttackUntilSwitch_ &&
            (keynum == suppressAttackKey_ || keynum == K_MOUSE1)) {
            suppressAttackUntilSwitch_ = false;
            suppressAttackKey_ = 0;
        }
        return false;
    }

    // 1. Handle active non-fastFlash selector confirmation / cancellation
    if (open_ && !fastFlash_) {
        const bool isAttackKey = (keynum == K_MOUSE1) || (binding && std::strcmp(binding, "+attack") == 0);
        if (isAttackKey) {
            const int targetId = selectedWeaponId_;
            const int prevActiveId = activeWeaponId_;
            const bool switchingWeapon = (targetId > 0 && targetId != prevActiveId);
            EquipWeaponId(targetId, now, false);
            if (switchingWeapon) {
                // Allow +attack to reach GoldSrc so holding LMB through Deploy() fires immediately
                // once Deploy() finishes (matching vanilla HUD). CL_CreateMove strips IN_ATTACK
                // until CurWeapon confirms the server actually switched off prevActiveId, preventing
                // any accidental shot from the previous weapon during network RTT.
                suppressAttackUntilSwitch_ = true;
                suppressAttackFromWeaponId_ = prevActiveId;
                suppressAttackKey_ = keynum;
                return false;
            }
            return true; // Re-selecting the already-equipped weapon: swallow click so it won't misfire
        }
        if (keynum == K_MOUSE2 || keynum == K_ESCAPE) {
            CloseSelector(now);
            return true;
        }
    }

    // 2. Digit slot keys (slot1..slot10 / 1..9, 0)
    int slot = ParseSlotKey(keynum, binding);
    if (slot >= 0 && slot <= 9) {
        auto slotIds = GetSortedSlotWeaponIds(slot);
        if (slotIds.empty()) {
            return false; // Let engine handle empty slot silently
        }

        int nextId = slotIds[0];
        if (open_ && selectedSlot_ == slot) {
            auto it = std::find(slotIds.begin(), slotIds.end(), selectedWeaponId_);
            if (it != slotIds.end()) {
                size_t idx = static_cast<size_t>(std::distance(slotIds.begin(), it));
                nextId = slotIds[(idx + 1) % slotIds.size()];
            }
        } else {
            // If currently wielding a weapon in this slot and slot has >1 weapons, advance to next!
            auto it = std::find(slotIds.begin(), slotIds.end(), activeWeaponId_);
            if (it != slotIds.end() && slotIds.size() > 1 && fastSwitch >= 1.0f) {
                size_t idx = static_cast<size_t>(std::distance(slotIds.begin(), it));
                nextId = slotIds[(idx + 1) % slotIds.size()];
            } else if (it != slotIds.end()) {
                nextId = *it;
            }
        }

        if (fastSwitch >= 2.0f || (fastSwitch >= 1.0f && slotIds.size() == 1)) {
            EquipWeaponId(nextId, now, true);
        } else {
            const bool wasBrowsing = (open_ && !fastFlash_);
            const bool gridDiff = (!open_ || fastFlash_ || selectedSlot_ != slot);
            const bool selDiff = (selectedWeaponId_ != nextId);
            if (!open_) bornAt_ = now;
            open_ = true;
            fastFlash_ = false;
            selectedSlot_ = slot;
            selectedWeaponId_ = nextId;
            expireAt_ = now + 3.8;
            if (gridDiff) ++gridVersion_;
            if (selDiff || gridDiff) ++selectionVersion_;
            PlayWpnSfx(wasBrowsing ? "common/wpn_moveselect.wav" : "common/wpn_hudon.wav", 0.85f);
        }
        return true;
    }

    // 3. Mouse wheel / invnext / invprev
    const bool isNext = (binding && std::strcmp(binding, "invnext") == 0) ||
                        (!binding && keynum == K_MWHEELDOWN);
    const bool isPrev = (binding && std::strcmp(binding, "invprev") == 0) ||
                        (!binding && keynum == K_MWHEELUP);
    if (isNext || isPrev) {
        auto allIds = GetAllSortedOwnedIds();
        if (allIds.empty()) return false;

        int curRef = open_ ? selectedWeaponId_ : activeWeaponId_;
        int nextId = allIds[0];
        auto it = std::find(allIds.begin(), allIds.end(), curRef);
        if (it != allIds.end()) {
            size_t idx = static_cast<size_t>(std::distance(allIds.begin(), it));
            if (isNext) {
                nextId = allIds[(idx + 1) % allIds.size()];
            } else {
                nextId = allIds[(idx + allIds.size() - 1) % allIds.size()];
            }
        }

        if (fastSwitch >= 1.0f) {
            EquipWeaponId(nextId, now, true);
        } else {
            const bool wasBrowsing = (open_ && !fastFlash_);
            auto recIt = records_.find(nextId);
            const int newSlot = (recIt != records_.end()) ? std::clamp(recIt->second.def.slot, 0, 9) : 0;
            const bool gridDiff = (!open_ || fastFlash_ || selectedSlot_ != newSlot);
            const bool selDiff = (selectedWeaponId_ != nextId);
            if (!open_) bornAt_ = now;
            open_ = true;
            fastFlash_ = false;
            selectedSlot_ = newSlot;
            selectedWeaponId_ = nextId;
            expireAt_ = now + 3.8;
            if (gridDiff) ++gridVersion_;
            if (selDiff || gridDiff) ++selectionVersion_;
            PlayWpnSfx(wasBrowsing ? "common/wpn_moveselect.wav" : "common/wpn_hudon.wav", 0.85f);
        }
        return true;
    }

    return false;
}

void WeaponSelector::Update(double now, float dt) {
    dt = std::clamp(dt, 0.001f, 0.08f);
    if (open_ && now >= expireAt_) {
        open_ = false;
        fastFlash_ = false;
    }

    if (open_) {
        float enterT = std::clamp(static_cast<float>(now - bornAt_) / 0.14f, 0.0f, 1.0f);
        float ease = EaseOutCubic(enterT);
        float rem = static_cast<float>(expireAt_ - now);
        float fadeOut = (rem < 0.30f) ? std::clamp(rem / 0.30f, 0.0f, 1.0f) : 1.0f;
        alpha_ = ease * fadeOut;
        slideY_ = -(1.0f - ease) * 14.0f;
    } else {
        alpha_ = (std::max)(0.0f, alpha_ - dt * 8.0f);
        slideY_ = -(1.0f - alpha_) * 10.0f;
    }
}

WeaponSelectorView WeaponSelector::BuildView() const {
    WeaponSelectorView v{};
    if (alpha_ <= 0.01f || !IsWeaponSelectorEnabled()) {
        return v;
    }

    for (int s = 0; s < 10; ++s) {
        v.slotCounts[static_cast<size_t>(s)] = static_cast<int>(GetSortedSlotWeaponIds(s).size());
    }

    auto slotIds = GetSortedSlotWeaponIds(selectedSlot_);
    if (slotIds.empty()) {
        return v;
    }

    v.visible = true;
    v.fastFlash = fastFlash_;
    v.alpha = alpha_;
    v.slideY = slideY_;
    v.selectedSlot = selectedSlot_;
    v.totalInSlot = static_cast<int>(slotIds.size());

    int selIdx = 0;
    for (int i = 0; i < v.totalInSlot; ++i) {
        if (slotIds[static_cast<size_t>(i)] == selectedWeaponId_) {
            selIdx = i;
            break;
        }
    }
    v.selectedIdxInSlot = selIdx;

    // Full-slot display: return ALL owned weapons in the selected slot so the
    // customizable N-column grid shows every single weapon cleanly without hiding any!
    v.hiddenLeft = 0;
    v.hiddenRight = 0;
    v.windowHighlightIdx = selIdx;

    for (int i = 0; i < v.totalInSlot; ++i) {
        int id = slotIds[static_cast<size_t>(i)];
        const auto& rec = records_.at(id);
        OwnedWeaponEntry e{};
        e.id = id;
        e.slot = rec.def.slot;
        e.slotPos = rec.def.slotPos;
        e.rawName = rec.def.name;
        e.spriteName = ResolveSpritePath(rec);
        e.displayName = rec.displayName.empty() ? FormatWeaponLabel(rec.def.name) : rec.displayName;
        e.clip = rec.clip;
        e.maxClip = rec.def.observedMaxClip;
        e.ammoType = rec.def.ammo1;
        e.ammo2Type = rec.def.ammo2;
        if (rec.def.ammo1 >= 0) {
            auto ait = ammoCounts_.find(rec.def.ammo1);
            if (ait != ammoCounts_.end()) e.reserveAmmo = ait->second;
        }
        if (rec.def.ammo2 >= 0) {
            auto a2it = ammoCounts_.find(rec.def.ammo2);
            if (a2it != ammoCounts_.end()) e.reserveAmmo2 = a2it->second;
        }
        e.hasAmmo = ComputeHasAmmo(rec);
        e.isActive = (id == activeWeaponId_);
        v.windowItems.push_back(std::move(e));
    }
    return v;
}

} // namespace sdiv
