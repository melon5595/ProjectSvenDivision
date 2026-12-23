#include "render/weapon_icon_cache.h"
#include "core/cvars.h"
#include "core/plugin.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sdiv {

namespace {

#pragma pack(push, 1)
struct GoldSrcSprHeader {
    int32_t ident;          // 0x50534449 "IDSP"
    int32_t version;        // 2
    int32_t type;
    int32_t texFormat;      // 0=NORMAL, 1=ADDITIVE, 2=INDEXALPHA, 3=ALPHTEST
    float boundingRadius;
    int32_t width;
    int32_t height;
    int32_t numFrames;
    float beamLength;
    int32_t syncType;
};

struct GoldSrcSprFrameHeader {
    int32_t originX;
    int32_t originY;
    int32_t width;
    int32_t height;
};
#pragma pack(pop)

constexpr int32_t kIdspMagic = 0x50534449; // "IDSP"

} // namespace

WeaponIconCache& WeaponIconCache::Instance() {
    static WeaponIconCache instance;
    return instance;
}

void WeaponIconCache::Clear(const gl::Api& gl) {
    if (wglGetCurrentContext() && gl.IsLoaded()) {
        for (auto& kv : cache_) {
            if (kv.second.texId) {
                glDeleteTextures(1, &kv.second.texId);
                kv.second.texId = 0;
            }
        }
    }
    cache_.clear();
}

const CachedWeaponIcon* WeaponIconCache::GetOrLoad(const gl::Api& gl, const std::string& weaponSpriteName) {
    if (weaponSpriteName.empty()) return nullptr;

    auto it = cache_.find(weaponSpriteName);
    if (it != cache_.end()) {
        return it->second.texId ? &it->second : nullptr;
    }

    CachedWeaponIcon entry{};
    entry.attempted = true;
    LoadFromSpriteTxt(gl, weaponSpriteName, entry);
    auto res = cache_.emplace(weaponSpriteName, entry);
    return res.first->second.texId ? &res.first->second : nullptr;
}

bool WeaponIconCache::LoadFromSpriteTxt(const gl::Api& gl, const std::string& weaponSpriteName, CachedWeaponIcon& out) {
    if (!g_engfuncs.pfnSPR_GetList) return false;

    // Normalize base name (with and without "weapon_" prefix)
    std::string raw = weaponSpriteName;
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
    if (raw.empty()) return false;

    std::string withWeapon = (raw.rfind("weapon_", 0) == 0 || raw.find('/') != std::string::npos)
                                 ? raw
                                 : ("weapon_" + raw);

    // Build candidate sprite txt paths strictly following vanilla Sven Co-op CHudAmmo rules
    std::vector<std::string> candidates;
    auto addCand = [&](const std::string& p) {
        if (std::find(candidates.begin(), candidates.end(), p) == candidates.end()) {
            candidates.push_back(p);
        }
    };

    if (raw.rfind("sprites/", 0) == 0) {
        addCand(raw.size() >= 4 && raw.substr(raw.size() - 4) == ".txt" ? raw : (raw + ".txt"));
    } else {
        // Engine CustWeapon / WeaponSpr already provide custom subdirectories in `raw` (e.g. "pack/sub/weapon_foo")
        addCand("sprites/" + raw + ".txt");
        addCand("sprites/" + withWeapon + ".txt");
    }

    client_sprite_t* best = nullptr;
    for (const auto& txtPath : candidates) {
        int count = 0;
        std::string mutablePath = txtPath;
        client_sprite_t* list = g_engfuncs.pfnSPR_GetList(mutablePath.data(), &count);
        if (!list || count <= 0) continue;

        client_sprite_t* foundNormal = nullptr;
        client_sprite_t* foundSel = nullptr;
        for (int i = 0; i < count; ++i) {
            if (std::strcmp(list[i].szName, "weapon") == 0) {
                if (!foundNormal || list[i].iRes > foundNormal->iRes) foundNormal = &list[i];
            } else if (std::strcmp(list[i].szName, "weapon_s") == 0) {
                if (!foundSel || list[i].iRes > foundSel->iRes) foundSel = &list[i];
            }
        }
        best = foundNormal ? foundNormal : foundSel;
        if (best) {
            DebugLog("Resolved weapon sprite txt: %s -> %s\n", txtPath.c_str(), best->szSprite);
            break;
        }
    }

    if (!best || !best->szSprite[0]) {
        return false;
    }

    int rx = best->rc.left;
    int ry = best->rc.top;
    int rw = best->rc.right - best->rc.left;
    int rh = best->rc.bottom - best->rc.top;
    if (rw <= 0 || rh <= 0) return false;

    std::string sprPath = best->szSprite;
    if (sprPath.rfind("sprites/", 0) != 0) {
        sprPath = "sprites/" + sprPath;
    }
    if (sprPath.size() < 4 || _stricmp(sprPath.c_str() + sprPath.size() - 4, ".spr") != 0) {
        sprPath += ".spr";
    }

    return DecodeSprRectToGl(gl, sprPath, rx, ry, rw, rh, out);
}

bool WeaponIconCache::DecodeSprRectToGl(const gl::Api& gl, const std::string& sprRelPath,
                                        int rx, int ry, int rw, int rh, CachedWeaponIcon& out) {
    if (!g_engfuncs.COM_LoadFile || !g_engfuncs.COM_FreeFile) return false;

    int fileLen = 0;
    byte* raw = g_engfuncs.COM_LoadFile(sprRelPath.c_str(), 5, &fileLen);
    if (!raw || fileLen < static_cast<int>(sizeof(GoldSrcSprHeader) + 2)) {
        if (raw) g_engfuncs.COM_FreeFile(raw);
        return false;
    }

    bool ok = false;
    do {
        const auto* hdr = reinterpret_cast<const GoldSrcSprHeader*>(raw);
        if (hdr->ident != kIdspMagic || hdr->version != 2 || hdr->numFrames < 1) {
            break;
        }

        size_t pos = sizeof(GoldSrcSprHeader);
        if (pos + 2 > static_cast<size_t>(fileLen)) break;
        uint16_t palCount = 0;
        std::memcpy(&palCount, raw + pos, 2);
        pos += 2;
        if (palCount == 0 || palCount > 256 || pos + static_cast<size_t>(palCount) * 3 > static_cast<size_t>(fileLen)) {
            break;
        }
        const uint8_t* palette = raw + pos;
        pos += static_cast<size_t>(palCount) * 3;

        // Frame 0 group flag (0 = single frame, 1 = group)
        if (pos + 4 > static_cast<size_t>(fileLen)) break;
        int32_t groupType = 0;
        std::memcpy(&groupType, raw + pos, 4);
        pos += 4;
        if (groupType != 0) {
            // Skip group header: int numFrames + float intervals[numFrames]
            if (pos + 4 > static_cast<size_t>(fileLen)) break;
            int32_t subCount = 0;
            std::memcpy(&subCount, raw + pos, 4);
            pos += 4;
            if (subCount <= 0 || pos + static_cast<size_t>(subCount) * 4 > static_cast<size_t>(fileLen)) break;
            pos += static_cast<size_t>(subCount) * 4;
        }

        if (pos + sizeof(GoldSrcSprFrameHeader) > static_cast<size_t>(fileLen)) break;
        GoldSrcSprFrameHeader fhdr{};
        std::memcpy(&fhdr, raw + pos, sizeof(fhdr));
        pos += sizeof(fhdr);

        if (fhdr.width <= 0 || fhdr.height <= 0) break;
        size_t pixelBytes = static_cast<size_t>(fhdr.width) * static_cast<size_t>(fhdr.height);
        if (pos + pixelBytes > static_cast<size_t>(fileLen)) break;
        const uint8_t* indices = raw + pos;

        // Clamp source rect to frame bounds
        int x0 = std::clamp(rx, 0, fhdr.width - 1);
        int y0 = std::clamp(ry, 0, fhdr.height - 1);
        int x1 = std::clamp(rx + rw, x0 + 1, fhdr.width);
        int y1 = std::clamp(ry + rh, y0 + 1, fhdr.height);
        int cw = x1 - x0;
        int ch = y1 - y0;
        if (cw <= 0 || ch <= 0) break;

        // First pass: detect peak luma inside rect so dark additive HUD sprites normalize cleanly
        float maxLuma = 0.0f;
        for (int y = 0; y < ch; ++y) {
            const uint8_t* row = indices + static_cast<size_t>(y0 + y) * static_cast<size_t>(fhdr.width) + x0;
            for (int x = 0; x < cw; ++x) {
                uint8_t idx = row[x];
                if (idx >= palCount) continue;
                if (hdr->texFormat == 3 && idx == 255) continue; // ALPHTEST transparent key
                float luma = (0.299f * palette[idx * 3 + 0] +
                              0.587f * palette[idx * 3 + 1] +
                              0.114f * palette[idx * 3 + 2]) / 255.0f;
                if (luma > maxLuma) maxLuma = luma;
            }
        }
        if (maxLuma < 0.05f) break;

        // Trim transparent margins tightly so the weapon silhouette fills the card cleanly
        int minX = cw, maxX = -1, minY = ch, maxY = -1;
        std::vector<uint8_t> rgba(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4, 0);
        for (int y = 0; y < ch; ++y) {
            const uint8_t* row = indices + static_cast<size_t>(y0 + y) * static_cast<size_t>(fhdr.width) + x0;
            for (int x = 0; x < cw; ++x) {
                uint8_t idx = row[x];
                float alphaF = 0.0f;
                if (idx < palCount) {
                    if (hdr->texFormat == 3) {
                        if (idx != 255) {
                            float l = (0.299f * palette[idx * 3 + 0] +
                                       0.587f * palette[idx * 3 + 1] +
                                       0.114f * palette[idx * 3 + 2]) / 255.0f;
                            alphaF = std::clamp(0.35f + 0.65f * (l / maxLuma), 0.0f, 1.0f);
                        }
                    } else if (hdr->texFormat == 2) {
                        alphaF = static_cast<float>(idx) / 255.0f;
                    } else {
                        // Additive / Normal GoldSrc HUD weapon sprite: strip faint HL1 scanline backdrop (< 22% luma)
                        // so every vanilla & custom weapon silhouette renders razor-clean on Division 2 tiles!
                        float r = palette[idx * 3 + 0] / 255.0f;
                        float g = palette[idx * 3 + 1] / 255.0f;
                        float b = palette[idx * 3 + 2] / 255.0f;
                        float peak = (std::max)(r, (std::max)(g, b));
                        float norm = peak / maxLuma;
                        if (norm > 0.22f) {
                            alphaF = std::clamp(std::pow((norm - 0.22f) / 0.78f, 0.72f), 0.0f, 1.0f);
                        }
                    }
                }

                uint8_t a = static_cast<uint8_t>(std::lround(alphaF * 255.0f));
                if (a >= 14) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                }
                // Premultiplied crisp Division 2 cool-white silhouette
                size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x)) * 4;
                rgba[dst + 0] = static_cast<uint8_t>((246 * a) / 255);
                rgba[dst + 1] = static_cast<uint8_t>((250 * a) / 255);
                rgba[dst + 2] = static_cast<uint8_t>((255 * a) / 255);
                rgba[dst + 3] = a;
            }
        }

        if (maxX < minX || maxY < minY) break;

        // Add 2px transparent padding around trimmed silhouette
        int pad = 2;
        int tw = (maxX - minX + 1) + pad * 2;
        int th = (maxY - minY + 1) + pad * 2;
        std::vector<uint8_t> trimmed(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4, 0);
        for (int y = minY; y <= maxY; ++y) {
            const uint8_t* srcRow = rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(minX)) * 4;
            uint8_t* dstRow = trimmed.data() + (static_cast<size_t>(y - minY + pad) * static_cast<size_t>(tw) + static_cast<size_t>(pad)) * 4;
            std::memcpy(dstRow, srcRow, static_cast<size_t>(maxX - minX + 1) * 4);
        }

        gl::StateGuard guard(gl);
        GLuint tex = 0;
        glGenTextures(1, &tex);
        if (!tex) break;

        gl.ActiveTexture(gl::kTexture0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::kClampToEdge);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::kClampToEdge);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, trimmed.data());

        out.texId = tex;
        out.width = tw;
        out.height = th;
        ok = true;
        DebugLog("Extracted weapon silhouette '%s' (%dx%d)\n", sprRelPath.c_str(), tw, th);
    } while (false);

    g_engfuncs.COM_FreeFile(raw);
    return ok;
}

} // namespace sdiv
