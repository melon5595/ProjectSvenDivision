#pragma once

#include "render/gl_api.h"

#include <string>
#include <unordered_map>

namespace sdiv {

struct CachedWeaponIcon {
    GLuint texId = 0;
    int width = 0;
    int height = 0;
    bool attempted = false;
};

// Extracts native Sven Co-op / GoldSrc weapon selection silhouettes directly from
// sprites/<weapon>.txt ("weapon" / "weapon_s") + IDSP v2 .spr files via COM_LoadFile.
class WeaponIconCache {
public:
    static WeaponIconCache& Instance();

    void Clear(const gl::Api& gl);
    const CachedWeaponIcon* GetOrLoad(const gl::Api& gl, const std::string& weaponSpriteName);

private:
    WeaponIconCache() = default;

    bool LoadFromSpriteTxt(const gl::Api& gl, const std::string& weaponSpriteName, CachedWeaponIcon& out);
    bool DecodeSprRectToGl(const gl::Api& gl, const std::string& sprRelPath,
                           int rx, int ry, int rw, int rh, CachedWeaponIcon& out);

    std::unordered_map<std::string, CachedWeaponIcon> cache_;
};

} // namespace sdiv
