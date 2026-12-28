#include "render/weapon_icon_cache.h"
#include "core/cvars.h"
#include "core/plugin.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <unordered_set>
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
    modelToSpriteCache_.clear();
}

void WeaponIconCache::EnsureSpriteIndexBuilt() {
    if (spriteIndexBuilt_) return;
    spriteIndexBuilt_ = true;

    const std::string& assetRoot = GetAssetRootDir(); // "<gamedir>/svencoop/svendivision"
    if (assetRoot.empty()) return;

    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path gameDir = fs::path(assetRoot).parent_path().parent_path();
    if (gameDir.empty()) return;

    // Scan highest-priority custom folders first (addon -> downloads -> base)
    const fs::path roots[3] = {
        gameDir / "svencoop_addon" / "sprites",
        gameDir / "svencoop_downloads" / "sprites",
        gameDir / "svencoop" / "sprites"
    };

    auto toLowStr = [](std::string s) {
        for (char& c : s) {
            if (c == '\\') c = '/';
            else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    };

    std::unordered_set<std::string> seenKeys;
    spriteIndex_.reserve(512);
    for (const fs::path& sprRoot : roots) {
        if (!fs::exists(sprRoot, ec) || !fs::is_directory(sprRoot, ec)) continue;
        fs::recursive_directory_iterator it(sprRoot, fs::directory_options::skip_permission_denied, ec);
        fs::recursive_directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            fs::path p = it->path();
            std::string ext = toLowStr(p.extension().u8string());
            if (ext != ".txt") continue;

            fs::path rel = fs::relative(p, sprRoot, ec);
            if (ec || rel.empty()) continue;
            std::string relStr = rel.generic_u8string();
            if (relStr.size() <= 4) continue;
            relStr.resize(relStr.size() - 4); // strip ".txt"

            std::string lowFull = toLowStr(relStr);
            if (!seenKeys.insert(lowFull).second) continue;

            std::string base = lowFull;
            size_t sl = base.find_last_of('/');
            if (sl != std::string::npos) base = base.substr(sl + 1);
            // Skip non-weapon top-level system txt files (hud.txt, weapons.txt, etc.)
            if (sl == std::string::npos && base.rfind("weapon_", 0) != 0) continue;
            if (base == "hud" || base == "weapons" || base == "camera") continue;

            IndexedSpriteEntry e{};
            e.relSpriteKey = std::move(relStr);
            e.lowerFull = std::move(lowFull);
            e.lowerStem = (base.rfind("weapon_", 0) == 0) ? base.substr(7) : base;
            spriteIndex_.push_back(std::move(e));
            if (spriteIndex_.size() >= 6000) break;
        }
        if (spriteIndex_.size() >= 6000) break;
    }
    DebugLog("Indexed %zu local weapon sprite .txt files for custom Exotic loot silhouettes.\n", spriteIndex_.size());
}

std::string WeaponIconCache::ResolveByModelPath(const std::string& modelPath, const std::string& fallbackSpriteName) {
    if (modelPath.empty()) return fallbackSpriteName;
    auto cached = modelToSpriteCache_.find(modelPath);
    if (cached != modelToSpriteCache_.end()) {
        return cached->second.empty() ? fallbackSpriteName : cached->second;
    }

    EnsureSpriteIndexBuilt();
    if (spriteIndex_.empty()) {
        modelToSpriteCache_.emplace(modelPath, std::string());
        return fallbackSpriteName;
    }

    auto toLowStr = [](std::string s) {
        for (char& c : s) {
            if (c == '\\') c = '/';
            else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    };

    std::string ml = toLowStr(modelPath);
    size_t lastSl = ml.find_last_of('/');
    std::string base = (lastSl != std::string::npos) ? ml.substr(lastSl + 1) : ml;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);

    std::string stem = base;
    if (stem.rfind("w_", 0) == 0) stem = stem.substr(2);
    else if (stem.rfind("weapon_", 0) == 0) stem = stem.substr(7);

    // Strip common suffix noise like "_world", "_pickup", "_ground"
    for (const char* suf : {"_world", "_pickup", "_ground", "_drop"}) {
        const size_t slen = std::strlen(suf);
        if (stem.size() > slen + 2 && stem.compare(stem.size() - slen, slen, suf) == 0) {
            stem.resize(stem.size() - slen);
        }
    }

    if (stem.size() < 2) {
        modelToSpriteCache_.emplace(modelPath, std::string());
        return fallbackSpriteName;
    }

    std::string compactStem;
    for (char c : stem) {
        if (std::isalnum(static_cast<unsigned char>(c))) compactStem.push_back(c);
    }

    // Collect informative directory tokens from modelPath (e.g. "nullplay", "ins2", "cso", "cs16", "grease")
    std::vector<std::string> dirTokens;
    size_t pos = 0;
    while (pos < ml.size()) {
        size_t next = ml.find('/', pos);
        if (next == std::string::npos) break;
        std::string tok = ml.substr(pos, next - pos);
        if (tok.size() >= 2 && tok != "models" && tok != "weapon" && tok != "weapons" &&
            tok != "wpn" && tok != "world" && tok != "items") {
            dirTokens.push_back(std::move(tok));
        }
        pos = next + 1;
    }

    int bestScore = 0;
    std::string bestKey;
    for (const auto& entry : spriteIndex_) {
        const std::string& cs = entry.lowerStem;
        int score = 0;
        if (cs == stem) {
            score = 100;
        } else if (cs.size() > stem.size() &&
                   cs.compare(cs.size() - stem.size(), stem.size(), stem) == 0 &&
                   (cs[cs.size() - stem.size() - 1] == '_' || stem.size() >= 4)) {
            score = 88;
        } else if (stem.size() >= 4) {
            size_t f = cs.find(stem);
            if (f != std::string::npos) {
                const bool boundary = (f == 0 || cs[f - 1] == '_');
                const int extra = static_cast<int>(cs.size() - stem.size());
                score = (boundary ? 76 : 66) - (std::min)(18, extra);
            }
        }
        if (score == 0 && compactStem.size() >= 4 && compactStem != stem) {
            std::string cCand;
            for (char c : cs) {
                if (std::isalnum(static_cast<unsigned char>(c))) cCand.push_back(c);
            }
            if (cCand.find(compactStem) != std::string::npos) {
                const int extra = static_cast<int>(cCand.size() - compactStem.size());
                score = 68 - (std::min)(18, extra);
            }
        }
        if (score < 55) continue;

        for (const auto& dt : dirTokens) {
            if (entry.lowerFull.find(dt) != std::string::npos) {
                score += 28;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            bestKey = entry.relSpriteKey;
        }
    }

    if (bestScore < 55) bestKey.clear();
    modelToSpriteCache_.emplace(modelPath, bestKey);
    if (!bestKey.empty()) {
        DebugLog("Resolved ground weapon model '%s' -> sprite '%s' (score=%d)\n",
                 modelPath.c_str(), bestKey.c_str(), bestScore);
        return bestKey;
    }
    return fallbackSpriteName;
}

const CachedWeaponIcon* WeaponIconCache::GetOrLoad(const gl::Api& gl, const std::string& weaponSpriteName,
                                                   SpriteIconKind kind) {
    if (weaponSpriteName.empty()) return nullptr;

    std::string cacheKey;
    if (kind == SpriteIconKind::Ammo) cacheKey = "ammo:" + weaponSpriteName;
    else if (kind == SpriteIconKind::Ammo2) cacheKey = "ammo2:" + weaponSpriteName;
    else cacheKey = weaponSpriteName;

    auto it = cache_.find(cacheKey);
    if (it != cache_.end()) {
        return it->second.texId ? &it->second : nullptr;
    }

    CachedWeaponIcon entry{};
    entry.attempted = true;
    LoadFromSpriteTxt(gl, weaponSpriteName, kind, entry);
    auto res = cache_.emplace(std::move(cacheKey), entry);
    return res.first->second.texId ? &res.first->second : nullptr;
}

bool WeaponIconCache::LoadFromSpriteTxt(const gl::Api& gl, const std::string& weaponSpriteName,
                                        SpriteIconKind kind, CachedWeaponIcon& out) {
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

        if (kind == SpriteIconKind::Weapon) {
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
        } else {
            const char* wantName = (kind == SpriteIconKind::Ammo2) ? "ammo2" : "ammo";
            for (int i = 0; i < count; ++i) {
                if (std::strcmp(list[i].szName, wantName) == 0) {
                    if (!best || list[i].iRes > best->iRes) best = &list[i];
                }
            }
        }
        if (best) {
            DebugLog("Resolved %s sprite txt: %s -> %s\n",
                     (kind == SpriteIconKind::Ammo2) ? "ammo2" : ((kind == SpriteIconKind::Ammo) ? "ammo" : "weapon"),
                     txtPath.c_str(), best->szSprite);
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
