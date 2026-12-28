#pragma once

#include "data/hud_state.h"

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

struct weapon_data_s;

namespace sdiv {

struct OwnedWeaponEntry {
    int id = 0;
    int slot = 0;       // 0..9 (display 1..9, 0)
    int slotPos = 0;    // 0..24
    std::string rawName;      // Server command / classname (e.g. "weapon_npw_sc_m16")
    std::string spriteName;   // CustWeapon override or rawName for sprites/<name>.txt lookup
    std::string displayName;  // Clean display label
    int clip = -1;
    int maxClip = 0;
    int ammoType = -1;
    int ammo2Type = -1;
    int reserveAmmo = 0;
    int reserveAmmo2 = 0;
    bool hasAmmo = true;
    bool isActive = false;
};

struct WeaponSelectorView {
    bool visible = false;
    bool fastFlash = false; // Brief confirmation flash on hud_fastswitch >= 1
    float alpha = 0.0f;
    float slideY = 0.0f;
    int selectedSlot = 0;   // 0..9
    int selectedIdxInSlot = 0;
    int totalInSlot = 0;
    std::array<int, 10> slotCounts{};
    std::vector<OwnedWeaponEntry> windowItems; // Up to 5 focused cards in sliding window
    int windowHighlightIdx = 0;                // Highlighted card index within windowItems
    int hiddenLeft = 0;
    int hiddenRight = 0;
};

// Native Division 2 Multi-Weapon Tactical Selector (#8):
//   - Tracks owned weapons from WeaponList + CustWeapon + WeapPickup + CurWeapon + AmmoX + ResetHUD + PostRunCmd
//   - Intercepts slot1..slot10, invnext, invprev, MOUSE1 (equip via "use <classname>"), MOUSE2/ESC (cancel)
//   - Handles 1..25 weapons per slot smoothly via a 5-card horizontal sliding carousel with native weapon silhouettes!
class WeaponSelector {
public:
    static WeaponSelector& Instance();

    void Reset();
    void OnResetHud();
    void OnWeaponDef(const WeaponDef& def);
    void OnCustWeapon(int id, const std::string& spriteDir);
    void OnWeaponSpr(int id, const std::string& sprName);
    void OnWeaponPickup(int id);
    void OnCurWeapon(int state, int id, int clip, int clip2);
    void OnAmmoUpdate(int ammoIdx, int count);
    void SyncPredictionWeapons(const weapon_data_s* weaponDataArray);

    // Called from HUD_Key_Event. Returns true if the Division 2 selector consumed the key.
    bool HandleKeyEvent(int down, int keynum, const char* binding);

    // Called from CL_CreateMove: suppresses IN_ATTACK strictly during the network RTT
    // between clicking LMB to switch weapons and CurWeapon confirming the new weapon deployed.
    bool ShouldSuppressAttack() const { return suppressAttackUntilSwitch_; }

    // Called from HUD_Frame to update fade/expiry animations.
    void Update(double now, float dt);

    bool IsOpen() const { return open_; }
    bool IsVisibleForRender() const { return alpha_ > 0.01f; }
    float GetAlpha() const { return alpha_; }
    float GetSlideY() const { return slideY_; }
    int GetSelectedSlot() const { return selectedSlot_; }
    int GetSelectedWeaponId() const { return selectedWeaponId_; }
    uint32_t GetGridVersion() const { return gridVersion_; }
    uint32_t GetSelectionVersion() const { return selectionVersion_; }
    bool GetWeaponDisplayAndSprite(int id, std::string& outLabel, std::string& outSpritePath) const;
    std::string ResolveSpritePathByName(const std::string& rawName, const std::string& modelPathHint = {}) const;
    WeaponSelectorView BuildView() const;

private:
    WeaponSelector() = default;

    struct WeaponRecord {
        WeaponDef def{};
        std::string custSpriteDir;
        std::string custSpriteName;
        std::string displayName;
        bool owned = false;
        int clip = -1;
        int clip2 = -1;
    };

    static std::string FormatWeaponLabel(const std::string& raw);
    static std::string ResolveSpritePath(const WeaponRecord& rec);
    bool ComputeHasAmmo(const WeaponRecord& rec) const;
    std::vector<int> GetSortedSlotWeaponIds(int slot) const;
    std::vector<int> GetAllSortedOwnedIds() const;
    void EquipWeaponId(int id, double now, bool flashBanner);
    void CloseSelector(double now);

    std::unordered_map<int, WeaponRecord> records_;
    std::unordered_map<int, int> ammoCounts_;

    int activeWeaponId_ = 0;
    int lastWeaponId_ = 0;
    double lastDropAt_ = -100.0;
    bool suppressAttackUntilSwitch_ = false;
    int suppressAttackFromWeaponId_ = 0;
    int suppressAttackKey_ = 0;

    bool open_ = false;
    bool fastFlash_ = false;
    int selectedSlot_ = 0;
    int selectedWeaponId_ = 0;
    double bornAt_ = -100.0;
    double expireAt_ = -100.0;
    float alpha_ = 0.0f;
    float slideY_ = 0.0f;
    uint32_t gridVersion_ = 1;
    uint32_t selectionVersion_ = 1;
};

} // namespace sdiv
