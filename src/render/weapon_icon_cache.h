#pragma once

#include "render/gl_api.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace sdiv {

struct CachedWeaponIcon {
    GLuint texId = 0;
    int width = 0;
    int height = 0;
    bool attempted = false;
};

enum class SpriteIconKind : uint8_t {
    Weapon = 0,
    Ammo = 1,
    Ammo2 = 2
};

// Extracts native Sven Co-op / GoldSrc weapon & ammo silhouettes directly from
// sprites/<weapon>.txt ("weapon" / "weapon_s" / "ammo" / "ammo2") + IDSP v2 .spr files via COM_LoadFile.
class WeaponIconCache {
public:
    static WeaponIconCache& Instance();

    void Clear(const gl::Api& gl);
    const CachedWeaponIcon* GetOrLoad(const gl::Api& gl, const std::string& weaponSpriteName,
                                      SpriteIconKind kind = SpriteIconKind::Weapon);
    // Resolves unowned third-party/custom ground weapons (e.g. models/nullplay/weapon/ins2/grease/w_grease.mdl)
    // against local svencoop_addon / svencoop_downloads / svencoop sprites/**/*.txt (indexed lazily once!).
    std::string ResolveByModelPath(const std::string& modelPath, const std::string& fallbackSpriteName);

private:
    WeaponIconCache() = default;

    struct IndexedSpriteEntry {
        std::string relSpriteKey; // Relative to sprites/ without ".txt", forward slashes (e.g. "ins2/smg/weapon_ins2greasegun")
        std::string lowerFull;    // Lowercase relSpriteKey for fast folder token checks
        std::string lowerStem;    // Lowercase filename without "weapon_" prefix
    };

    void EnsureSpriteIndexBuilt();
    bool LoadFromSpriteTxt(const gl::Api& gl, const std::string& weaponSpriteName,
                           SpriteIconKind kind, CachedWeaponIcon& out);
    bool DecodeSprRectToGl(const gl::Api& gl, const std::string& sprRelPath,
                           int rx, int ry, int rw, int rh, CachedWeaponIcon& out);

    std::unordered_map<std::string, CachedWeaponIcon> cache_;
    std::unordered_map<std::string, std::string> modelToSpriteCache_;
    std::vector<IndexedSpriteEntry> spriteIndex_;
    bool spriteIndexBuilt_ = false;
};

} // namespace sdiv
