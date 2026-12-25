#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace sdiv {

struct WeaponDef {
    std::string name;
    int id = 0;
    int ammo1 = -1;
    int maxAmmo1 = -1;
    int ammo2 = -1;
    int maxAmmo2 = -1;
    int slot = 0;
    int slotPos = 0;
    int flags = 0;
    int observedMaxClip = 0;
};

struct DamageHit {
    bool active = false;
    bool hasOrigin = false;
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float intensity = 0.5f;   // 0..1 scaled by damage+armor lost
    float startTime = 0.0f;
    float duration = 1.15f;
};

struct FiremodeOverlayState {
    bool active = false;
    int weaponId = 0; // Weapon ID that reported this firemode (auto-hides when switching guns)
    int frame = 0;    // 0=AUTO, 1=BURST, 2=SEMI (matches INS2 / NullplayWeapon firemodes.spr)
    double updatedAt = -100.0;
    double holdUntil = -100.0;
};

struct EccoCreditsState {
    bool active = false;
    int64_t balance = 0;
    int mainChannel = -1;
    int deltaChannel = -1;
    int lastDelta = 0;
    double deltaAt = -100.0;
};

struct HitmarkerState {
    bool active = false;
    bool isKill = false;
    bool isCrit = false;
    bool isAlly = false;
    double startTime = -100.0;
    float duration = 0.24f;
};

enum class PickupKind : uint8_t {
    Weapon = 0,
    Ammo = 1,
    Armor = 2,
    Medkit = 3,
    Item = 4,
};

struct PickupEntry {
    std::string key;        // Merge key (e.g. "ammo:2", "item:item_battery", "wpn:12")
    PickupKind kind = PickupKind::Item;
    std::string label;      // Display name
    std::string spriteName; // Optional weapon sprite name for $wpn_icon:
    std::string iconPath;   // Pure-white TGA template path (e.g. "../icons/icon_ammo.tga")
    int amount = 1;
    double bornAt = 0.0;
    double updatedAt = 0.0;
    double expireAt = 0.0;
};

struct HudState {
    static constexpr size_t kMaxDamageHits = 6;
    static constexpr size_t kNumHevHazards = 8; // Burn, Freeze, Shock, Drown, Gas, Poison, Rad, Acid

    // Frame / game state
    bool inGame = false;
    bool paused = false;
    bool intermission = false;
    bool spectator = false;
    int spectatorMode = 0;   // iuser1: 1=Locked, 2=FreeChase, 3=Roaming, 4=InEye, 5=MapFree, 6=MapChase
    int spectatorTarget = 0; // iuser2: observed player index (1..32)
    bool hideCombatHud = false; // Spectator, dead, or HIDEHUD_ALL/HEALTH active
    bool isThirdPerson = false;
    int hideHud = 0;

    int screenWidth = 1280;
    int screenHeight = 720;
    double elapsedTime = 0.0;
    float deltaTime = 0.016f;

    // Vitals
    int health = 100;
    int maxHealth = 100;
    float trailingHealth = 100.0f;
    int armor = 0;
    int maxArmor = 100;
    float trailingArmor = 0.0f;
    float lastDamageTime = -10.0f;
    double lastHealthHitAt = -100.0;
    double lastArmorHitAt = -100.0;
    double lastArmorBreakAt = -100.0;
    float lastHitIntensity = 0.0f;

    // Intercepted CustSpr firemodes.spr & NumDisplay Ecco credits
    FiremodeOverlayState firemode{};
    EccoCreditsState credits{};

    // Flashlight
    bool flashlightOn = false;
    int flashlightBattery = 100;

    // Weapon / Ammo
    bool hasActiveWeapon = false;
    int weaponId = 0;
    int weaponSlot = 0;
    double lastWeaponSwitchAt = -100.0;
    std::string weaponName;
    std::string rawWeaponSpriteName; // Raw WeaponList/CustWeapon name for sprites/<name>.txt lookup
    int clip = -1;
    int maxClip = 0;
    int clip2 = -1;
    int ammoType = -1;
    int reserveAmmo = 0;
    int ammo2Type = -1;
    int reserveAmmo2 = 0;

    // Reload & firing animation state (Phase 2)
    bool isReloading = false;
    float reloadProgress = 0.0f;      // 0..1
    float reloadFinishFlash = 0.0f;   // 1..0 brief completion glow
    float fireKick = 0.0f;            // 0..1 crosshair bloom / arc pulse

    // Grace window while player is actively navigating vanilla weapon selector
    double weaponSelectUntil = 0.0;

    // Directional damage hit indicators (Phase 2) & Native SDF Hitmarker (#6)
    std::array<DamageHit, kMaxDamageHits> damageHits{};
    HitmarkerState hitmarker{};
    double lastFireTime = -100.0;
    bool attack2Held = false; // IN_ATTACK2 live state (drives local medkit revive ring progress)
    float lastLocalFrags = -999999.0f;
    bool hasLocalFrags = false;

    // HEV Hazard Status Icons (from Damage DMG_SHOWNHUD bits)
    std::array<double, kNumHevHazards> hevHazardExpireAt{{-100.0, -100.0, -100.0, -100.0, -100.0, -100.0, -100.0, -100.0}};

    // Bottom-Left Division 2 Pickup Feed (1.5s merge window, max 4 rows)
    std::vector<PickupEntry> pickups;

    // Network & Map Telemetry (#4)
    int pingMs = 0;
    int packetLoss = 0;
    bool hasTimeEnd = false;
    int timeEndSec = 0;
    double timeEndUpdatedAt = -100.0;

    void AddOrMergePickup(const std::string& key, PickupKind kind,
                          const std::string& label, const std::string& iconPath,
                          int amount, const std::string& spriteName = {}) {
        const double now = elapsedTime;
        // 1.5s consolidation window for identical ammo/item pickups (anti-spam!)
        for (auto& p : pickups) {
            if (p.key == key && (now - p.updatedAt) <= 1.55) {
                p.amount += (amount > 0 ? amount : 1);
                p.updatedAt = now;
                p.expireAt = now + 3.2;
                if (!spriteName.empty()) p.spriteName = spriteName;
                return;
            }
        }
        PickupEntry e{};
        e.key = key;
        e.kind = kind;
        e.label = label;
        e.iconPath = iconPath;
        e.spriteName = spriteName;
        e.amount = (amount > 0 ? amount : 1);
        e.bornAt = now;
        e.updatedAt = now;
        e.expireAt = now + 3.2;
        pickups.push_back(std::move(e));
        while (pickups.size() > 4) {
            pickups.erase(pickups.begin());
        }
    }

    void TriggerHitmarker(bool isKill, bool isCrit, bool isAlly = false) {
        hitmarker.active = true;
        hitmarker.isKill = isKill;
        hitmarker.isCrit = isCrit;
        hitmarker.isAlly = isAlly;
        hitmarker.startTime = elapsedTime;
        hitmarker.duration = isKill ? 0.34f : (isCrit ? 0.28f : 0.22f);
    }

    // Camera / Motion inputs for 3D perspective & directional projection
    bool hasAngles = false;
    float viewOrg[3] = {0.0f, 0.0f, 0.0f};
    float viewForward[3] = {1.0f, 0.0f, 0.0f};
    float viewRight[3] = {0.0f, -1.0f, 0.0f};
    float viewUp[3] = {0.0f, 0.0f, 1.0f};
    float fov = 90.0f;
    float viewAngles[3] = {0.0f, 0.0f, 0.0f};
    float prevViewAngles[3] = {0.0f, 0.0f, 0.0f};
    float deltaYaw = 0.0f;
    float deltaPitch = 0.0f;
    float localVelRight = 0.0f;
    float localVelUp = 0.0f;
    float localVelForward = 0.0f;
    float horizontalSpeed = 0.0f;
    bool onGround = true;
    bool prevOnGround = true;
    int waterLevel = 0;
    int moveType = 3; // MOVETYPE_WALK
    float lastJumpSpeed = 0.0f;
    float jumpSpeedDelta = 0.0f;
    double lastJumpAt = -100.0;

    void ResetForNewMap() {
        health = 100;
        maxHealth = 100;
        trailingHealth = 100.0f;
        armor = 0;
        maxArmor = 100;
        trailingArmor = 0.0f;
        lastHealthHitAt = -100.0;
        lastArmorHitAt = -100.0;
        lastArmorBreakAt = -100.0;
        lastHitIntensity = 0.0f;
        firemode = FiremodeOverlayState{};
        credits = EccoCreditsState{};
        hitmarker = HitmarkerState{};
        lastFireTime = -100.0;
        lastLocalFrags = -999999.0f;
        hasLocalFrags = false;
        hevHazardExpireAt.fill(-100.0);
        pickups.clear();
        hasTimeEnd = false;
        timeEndSec = 0;
        timeEndUpdatedAt = -100.0;
        flashlightOn = false;
        flashlightBattery = 100;
        hasActiveWeapon = false;
        weaponId = 0;
        weaponSlot = 0;
        weaponName.clear();
        rawWeaponSpriteName.clear();
        clip = -1;
        maxClip = 0;
        clip2 = -1;
        ammoType = -1;
        reserveAmmo = 0;
        ammo2Type = -1;
        reserveAmmo2 = 0;
        isReloading = false;
        reloadProgress = 0.0f;
        reloadFinishFlash = 0.0f;
        fireKick = 0.0f;
        weaponSelectUntil = 0.0;
        for (auto& h : damageHits) {
            h = DamageHit{};
        }
        hideHud = 0;
        spectator = false;
        spectatorMode = 0;
        spectatorTarget = 0;
        hideCombatHud = false;
        hasAngles = false;
        fov = 90.0f;
        deltaYaw = 0.0f;
        deltaPitch = 0.0f;
        localVelRight = 0.0f;
        localVelUp = 0.0f;
        localVelForward = 0.0f;
        horizontalSpeed = 0.0f;
        onGround = true;
        prevOnGround = true;
        waterLevel = 0;
        moveType = 3;
        lastJumpSpeed = 0.0f;
        jumpSpeedDelta = 0.0f;
        lastJumpAt = -100.0;
        isThirdPerson = false;
    }
};

} // namespace sdiv
