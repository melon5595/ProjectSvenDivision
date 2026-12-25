#include "data/world_tracker.h"
#include "adapters/server_bridge.h"
#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"
#include "render/ui_host.h"

#include <cl_entity.h>
#include <com_model.h>
#include <event_api.h>
#include <pm_defs.h>
#include <pmtrace.h>
#include <r_studioint.h>
#include <studio.h>
#include <triangleapi.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace sdiv {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kUnitsPerMeter = 39.37f;

// GoldSrc solid & movetype constants (from HLSDK const.h)
constexpr int kSolidNot = 0;
constexpr int kSolidTrigger = 1;
constexpr int kSolidBbox = 2;
constexpr int kSolidSlidebox = 3;

constexpr int kMovetypeNone = 0;
constexpr int kMovetypeStep = 4;
constexpr int kMovetypeFly = 5;
constexpr int kMovetypeToss = 6;

float Dot3(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

bool ContainsSubstring(const char* str, const char* sub) {
    return str && sub && std::strstr(str, sub) != nullptr;
}

bool EndsWithIgnoreCase(const char* str, const char* suffix) {
    if (!str || !suffix) return false;
    size_t n = std::strlen(str);
    size_t m = std::strlen(suffix);
    if (n < m) return false;
    for (size_t i = 0; i < m; ++i) {
        if (std::tolower(static_cast<unsigned char>(str[n - m + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool ContainsAny(const char* lower, const char* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (std::strstr(lower, list[i]) != nullptr) return true;
    }
    return false;
}

// Zero-latency StudioModel death animation detector:
// In Sven Co-op, monsters stay SOLID_SLIDEBOX while playing their death animation (DEAD_DYING)
// and only turn SOLID_NOT after BecomeDead(). Reading the MDL sequence activity/name detects
// death on frame 1 (0ms!) for instant Minimap radar cleanup & native Kill Hitmarker!
bool IsEntityPlayingDeathSequence(const cl_entity_t* ent) {
    if (!ent || !ent->model || ent->model->type != mod_studio || !ent->model->cache.data) {
        return false;
    }
    const auto* hdr = reinterpret_cast<const studiohdr_t*>(ent->model->cache.data);
    if (hdr->id != 0x54534449 || hdr->numseq <= 0 || hdr->seqindex <= 0) {
        return false;
    }
    const int seq = ent->curstate.sequence;
    if (seq < 0 || seq >= hdr->numseq) {
        return false;
    }
    const auto* seqs = reinterpret_cast<const mstudioseqdesc_t*>(
        reinterpret_cast<const uint8_t*>(hdr) + hdr->seqindex);
    const auto& sd = seqs[seq];

    // ACT_DIESIMPLE(11)..ACT_DIEVIOLENT(14), ACT_DIE_HEADSHOT(57)..ACT_DIE_BACKSHOT(60)
    if ((sd.activity >= 11 && sd.activity <= 14) || (sd.activity >= 57 && sd.activity <= 60)) {
        return true;
    }

    char lower[40];
    size_t n = 0;
    for (; n < 32 && sd.label[n]; ++n) {
        lower[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(sd.label[n])));
    }
    lower[n] = '\0';
    return (std::strstr(lower, "die") != nullptr || std::strstr(lower, "death") != nullptr);
}

// Pure client-side living hostile monster classifier using AddToFullPack fields
// (zero server CPU/bandwidth; works on every Sven Co-op server).
bool ClassifyLocalHostileEntity(const cl_entity_t* ent, const char* modelName, bool& outIsBoss) {
    outIsBoss = false;
    if (!ent || !modelName || !modelName[0]) return false;
    if (ent->player) return false;
    if (modelName[0] == '*') return false; // BSP brush entity
    if (!EndsWithIgnoreCase(modelName, ".mdl")) return false;

    const auto& st = ent->curstate;
    // Skip attached models (p_ weapons, hats) and player-owned projectiles/entities
    if (st.aiment != 0 || st.owner != 0) return false;
    // Skip dead corpses (SOLID_NOT), dying animations (0ms frame-1 check), pickups, and invisible helpers
    if (st.solid != kSolidSlidebox && st.solid != kSolidBbox) return false;
    if (IsEntityPlayingDeathSequence(ent)) return false;
    if (st.rendermode != 0 && st.renderamt <= 5) return false;

    const float sx = st.maxs[0] - st.mins[0];
    const float sy = st.maxs[1] - st.mins[1];
    const float sz = st.maxs[2] - st.mins[2];
    if (sx < 10.0f || sy < 10.0f || sz < 10.0f) return false;

    // Lowercase copy on stack (zero heap allocation on hot path)
    char lower[192];
    size_t len = 0;
    for (; modelName[len] && len + 1 < sizeof(lower); ++len) {
        char c = modelName[len];
        if (c == '\\') c = '/';
        lower[len] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    lower[len] = '\0';

    const char* base = std::strrchr(lower, '/');
    base = base ? (base + 1) : lower;

    // Exclude player models, carried/dropped weapons, shells, gibs, props, items, projectiles
    if (std::strstr(lower, "models/player/") != nullptr) return false;
    if ((base[0] == 'w' || base[0] == 'p' || base[0] == 'v') && base[1] == '_') return false;

    static constexpr const char* kNonMonsterTokens[] = {
        "gib", "shell", "ammo", "medkit", "battery", "health", "armor",
        "crate", "barrel", "chair", "table", "tree", "bush", "plant", "rock",
        "lamp", "light", "door", "button", "flag", "sign", "pickup", "item_",
        "prop", "debris", "rubble", "glass", "bottle", "computer", "monitor",
        "missile", "rocket", "grenade", "satchel", "tripmine", "bolt", "spore",
        "snark", "hornet", "chumtoad", "hev", "suit", "crystal", "egg"
    };
    if (ContainsAny(lower, kNonMonsterTokens, sizeof(kNonMonsterTokens) / sizeof(kNonMonsterTokens[0]))) {
        return false;
    }

    // Exclude classic Sven Co-op friendly NPC models & player-built sentries (tracked separately in localAllies_)
    static constexpr const char* kFriendlyNpcTokens[] = {
        "barney", "scientist", "otis", "cleansuit",
        "hgrunt_ally", "hgrunt_medic", "hgrunt_torch", "hgrunt_opfor",
        "medic", "torch", "friendly", "ally", "civilian", "civ_",
        "security", "guard", "gman", "rosenberg", "walter", "einstein",
        "slick", "luther", "holo", "kate", "gina", "colette", "ec_sentry"
    };
    if (ContainsAny(lower, kFriendlyNpcTokens, sizeof(kFriendlyNpcTokens) / sizeof(kFriendlyNpcTokens[0]))) {
        return false;
    }

    static constexpr const char* kStationaryOrBossTokens[] = {
        "turret", "barnacle", "tentacle", "nihilanth", "garg", "big_mom",
        "gonarch", "apache", "osprey", "kingpin", "voltigore", "tor",
        "babygarg", "ichthyosaur", "controller", "stukabat", "boss"
    };
    const bool isKnownStationaryOrBoss = ContainsAny(
        lower, kStationaryOrBossTokens, sizeof(kStationaryOrBossTokens) / sizeof(kStationaryOrBossTokens[0]));

    // Living monsters use MOVETYPE_STEP (ground) or MOVETYPE_FLY (flying/swimming).
    // Stationary/special monsters (turrets, barnacles, tentacles, bosses) only accepted if matched by name
    // so static map props (MOVETYPE_NONE + SOLID_BBOX) NEVER false-trigger!
    bool isMonsterMove = (st.movetype == kMovetypeStep || st.movetype == kMovetypeFly);
    if (!isMonsterMove) {
        if ((st.movetype == kMovetypeNone || st.movetype == kMovetypeToss) && isKnownStationaryOrBoss) {
            isMonsterMove = true;
        } else {
            return false;
        }
    }

    // Detect Boss / High-Threat monster via large bounding box or classic boss model name
    if ((sx >= 88.0f && sy >= 88.0f) || sz >= 110.0f) {
        outIsBoss = true;
    } else {
        static constexpr const char* kBossOnlyTokens[] = {
            "garg", "big_mom", "gonarch", "nihilanth", "apache", "osprey",
            "kingpin", "voltigore", "tor", "babygarg", "tentacle", "boss"
        };
        outIsBoss = ContainsAny(lower, kBossOnlyTokens, sizeof(kBossOnlyTokens) / sizeof(kBossOnlyTokens[0]));
    }
    return true;
}

bool ClassifyLocalAllyNpcEntity(const cl_entity_t* ent, const char* modelName) {
    if (!ent || !modelName || !modelName[0]) return false;
    if (ent->player) return false;
    if (modelName[0] == '*') return false;
    if (!EndsWithIgnoreCase(modelName, ".mdl")) return false;

    const auto& st = ent->curstate;
    if (st.aiment != 0 || st.owner != 0) return false;
    if (st.solid != kSolidSlidebox && st.solid != kSolidBbox) return false;
    if (IsEntityPlayingDeathSequence(ent)) return false;
    if (st.rendermode != 0 && st.renderamt <= 5) return false;

    const float sx = st.maxs[0] - st.mins[0];
    const float sy = st.maxs[1] - st.mins[1];
    const float sz = st.maxs[2] - st.mins[2];
    if (sx < 10.0f || sy < 10.0f || sz < 10.0f) return false;

    char lower[192];
    size_t len = 0;
    for (; modelName[len] && len + 1 < sizeof(lower); ++len) {
        char c = modelName[len];
        if (c == '\\') c = '/';
        lower[len] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    lower[len] = '\0';

    const char* base = std::strrchr(lower, '/');
    base = base ? (base + 1) : lower;
    if (std::strstr(lower, "models/player/") != nullptr) return false;
    if ((base[0] == 'w' || base[0] == 'p' || base[0] == 'v') && base[1] == '_') return false;

    static constexpr const char* kFriendlyNpcTokens[] = {
        "barney", "scientist", "otis", "cleansuit",
        "hgrunt_ally", "hgrunt_medic", "hgrunt_torch", "hgrunt_opfor",
        "medic", "torch", "friendly", "ally", "civilian", "civ_",
        "security", "guard", "gman", "rosenberg", "walter", "einstein",
        "slick", "luther", "holo", "kate", "gina", "colette", "ec_sentry"
    };
    if (!ContainsAny(lower, kFriendlyNpcTokens, sizeof(kFriendlyNpcTokens) / sizeof(kFriendlyNpcTokens[0]))) {
        return false;
    }
    const bool isSentry = (std::strstr(lower, "sentry") != nullptr);
    if (st.movetype != kMovetypeStep && st.movetype != kMovetypeFly &&
        !(isSentry && (st.movetype == kMovetypeNone || st.movetype == kMovetypeToss))) {
        return false;
    }
    return true;
}

std::string CleanMonsterModelName(const char* modelName) {
    if (!modelName || !modelName[0]) return {};
    std::string low;
    for (const char* p = modelName; *p; ++p) {
        char c = (*p == '\\') ? '/' : *p;
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    size_t slash = low.find_last_of('/');
    std::string base = (slash != std::string::npos) ? low.substr(slash + 1) : low;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);

    static constexpr struct { const char* key; const char* pretty; } kMap[] = {
        {"hgrunt_medic", "Medic"}, {"hgrunt_torch", "Torch"},
        {"hgrunt_ally", "Grunt"}, {"hgrunt_opfor", "Grunt"},
        {"barney", "Barney"}, {"scientist", "Scientist"}, {"cleansuit", "Scientist"},
        {"otis", "Otis"}, {"gman", "G-Man"}, {"bgman", "G-Man"}, {"rosenberg", "Rosenberg"},
        {"ec_sentry", "Sentry"}, {"friendly", "Ally"},
        {"diablo", "Panthereye"}, {"panthereye", "Panthereye"}, {"chumtoad", "Chumtoad"},
        {"zombie", "Zombie"}, {"agrunt", "Alien Grunt"}, {"hgrunt", "Human Grunt"},
        {"houndeye", "Houndeye"}, {"bullsquid", "Bullsquid"}, {"headcrab", "Headcrab"},
        {"islave", "Vortigaunt"}, {"vortigaunt", "Vortigaunt"}, {"garg", "Gargantua"},
        {"babygarg", "Baby Garg"}, {"gonome", "Gonome"}, {"pitdrone", "Pit Drone"},
        {"pit_drone", "Pit Drone"}, {"shocktrooper", "Shock Trooper"}, {"voltigore", "Voltigore"},
        {"controller", "Controller"}, {"ichthyosaur", "Ichthyosaur"}, {"kingpin", "Kingpin"},
        {"tor", "Tor"}, {"apache", "Apache"}, {"osprey", "Osprey"}, {"turret", "Turret"},
        {"miniturret", "Mini Turret"}, {"sentry", "Sentry"}, {"hassassin", "Assassin"},
        {"big_mom", "Gonarch"}, {"gonarch", "Gonarch"}, {"nihilanth", "Nihilanth"},
        {"barnacle", "Barnacle"}, {"tentacle", "Tentacle"}, {"stukabat", "Stukabat"},
        {"rgrunt", "Robo Grunt"}, {"hwgrunt", "Heavy Grunt"}, {"strooper", "Shock Trooper"}
    };
    for (const auto& kv : kMap) {
        if (base.find(kv.key) != std::string::npos) {
            return kv.pretty;
        }
    }
    // Generic tidy title-case from model basename (e.g. "hw_soldier" -> "Hw Soldier")
    std::string out;
    bool cap = true;
    for (char c : base) {
        if (c == '_' || c == '-') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            cap = true;
        } else {
            out.push_back(cap ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c);
            cap = false;
        }
        if (out.size() >= 18) break;
    }
    return out;
}

float TraceGroundFloorZ(const float pos[3], float maxDrop = 72.0f) {
    if (!g_engfuncs.pEventAPI || !g_engfuncs.pEventAPI->EV_PlayerTrace) {
        return pos[2];
    }
    if (g_engfuncs.pEventAPI->EV_SetTraceHull) {
        g_engfuncs.pEventAPI->EV_SetTraceHull(2); // point hull
    }
    float s[3] = {pos[0], pos[1], pos[2] + 10.0f};
    float e[3] = {pos[0], pos[1], pos[2] - maxDrop};
    pmtrace_t tr{};
    g_engfuncs.pEventAPI->EV_PlayerTrace(s, e, PM_STUDIO_IGNORE | PM_GLASS_IGNORE, -1, &tr);
    if (tr.fraction < 0.99f && !tr.allsolid) {
        return tr.endpos[2];
    }
    return pos[2];
}

bool ContainsIgnoreCaseAscii(const std::string& haystack, const char* needle) {
    if (!needle || !needle[0]) return false;
    const size_t nLen = std::strlen(needle);
    if (haystack.size() < nLen) return false;
    for (size_t i = 0; i + nLen <= haystack.size(); ++i) {
        bool ok = true;
        for (size_t j = 0; j < nLen; ++j) {
            if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

bool ClassifyLootPickup(const cl_entity_t* ent, const char* modelName, LootKind& outKind) {
    if (!ent || !modelName || !modelName[0]) return false;
    if (ent->player || ent->index <= 32) return false;
    if (modelName[0] == '*') return false;
    if (!EndsWithIgnoreCase(modelName, ".mdl")) return false;

    const auto& st = ent->curstate;
    // All Sven Co-op pickups (CBasePlayerWeapon / CBasePlayerAmmo / CItem) use SOLID_TRIGGER (1),
    // unattached (aiment == 0, owner == 0), and visible (!EF_NODRAW).
    if ((st.effects & 0x80) != 0) return false; // EF_NODRAW
    if (st.aiment != 0 || st.owner != 0) return false;
    if (st.solid != kSolidTrigger) return false;
    if (st.rendermode != 0 && st.renderamt <= 12) return false;

    char lower[192];
    size_t len = 0;
    for (; modelName[len] && len + 1 < sizeof(lower); ++len) {
        char c = modelName[len];
        if (c == '\\') c = '/';
        lower[len] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    lower[len] = '\0';

    const char* base = std::strrchr(lower, '/');
    base = base ? (base + 1) : lower;

    // Exclude live planted satchel (SOLID_TRIGGER + sequence == 1), player models, gibs, props
    if (std::strcmp(base, "w_satchel.mdl") == 0 && st.sequence == 1) return false;
    if (std::strstr(lower, "models/player/") != nullptr) return false;
    if ((base[0] == 'p' || base[0] == 'v') && base[1] == '_') return false;

    static constexpr const char* kExcludeTokens[] = {
        "gib", "debris", "rubble", "crate", "barrel", "door", "button",
        "chair", "table", "lamp", "light", "tree", "bush", "rock", "sign",
        "flag", "keycard", "key_", "crystal", "egg", "hornet"
    };
    if (ContainsAny(base, kExcludeTokens, sizeof(kExcludeTokens) / sizeof(kExcludeTokens[0]))) {
        return false;
    }

    // 1. Health / Medkit (Gear-Set Emerald Green)
    static constexpr const char* kMedkitTokens[] = {
        "medkit", "health", "firstaid", "medpack", "bandage", "syringe", "stim"
    };
    if (ContainsAny(base, kMedkitTokens, sizeof(kMedkitTokens) / sizeof(kMedkitTokens[0]))) {
        outKind = LootKind::Medkit;
        return true;
    }

    // 2. Armor / Battery / HEV Suit (Tactical Cyan-Blue)
    static constexpr const char* kArmorTokens[] = {
        "battery", "armor", "kevlar", "vest", "hev", "w_suit", "longjump"
    };
    if (ContainsAny(base, kArmorTokens, sizeof(kArmorTokens) / sizeof(kArmorTokens[0]))) {
        outKind = LootKind::Armor;
        return true;
    }

    // 3. Ammo Boxes / Clips / Shells (Superior Purple, compact height)
    static constexpr const char* kAmmoTokens[] = {
        "ammo", "clip", "box", "shotbox", "argrenade", "isotope",
        "spore_ammo", "shells", "buckshot", "magazine", "mag_", "cartridge",
        "bullets", "rounds", "cell", "uranium"
    };
    if (ContainsAny(base, kAmmoTokens, sizeof(kAmmoTokens) / sizeof(kAmmoTokens[0]))) {
        outKind = LootKind::Ammo;
        return true;
    }

    // 4. Weapons (w_*.mdl):
    //    - Gold (HIGH-END / Weapon): Official vanilla Sven Co-op / HL1 / OpFor weapons
    //    - Coral-Red (EXOTIC / HeavyWeapon): Non-vanilla custom weapons (CSO / CS1.6 / INS2 / NPW / map custom weapons)
    if (base[0] == 'w' && base[1] == '_') {
        static constexpr const char* kVanillaScModels[] = {
            "w_crowbar.mdl", "w_pipe_wrench.mdl", "w_9mmhandgun.mdl", "w_357.mdl",
            "w_desert_eagle.mdl", "w_eagle.mdl", "w_9mmar.mdl", "w_mp5.mdl",
            "w_m16.mdl", "w_shotgun.mdl", "w_crossbow.mdl", "w_rpg.mdl",
            "w_gauss.mdl", "w_egon.mdl", "w_hgun.mdl", "w_grenade.mdl",
            "w_fgrenade.mdl", "w_satchel.mdl", "w_tripmine.mdl", "w_sqknest.mdl",
            "w_squeak.mdl", "w_uzi.mdl", "w_2uzis.mdl", "w_uzi_gold.mdl",
            "w_2uzis_gold.mdl", "w_saw.mdl", "w_m249.mdl", "w_m40a1.mdl",
            "w_sniper.mdl", "w_minigun.mdl", "w_shock.mdl", "w_shock_rifle.mdl",
            "w_spore_launcher.mdl", "w_displacer.mdl", "w_bgrap.mdl",
            "w_flamethrower.mdl", "w_svencoop_pickup.mdl",
            // Vanilla HL/SC item pickups that also start with w_
            "w_flashlight.mdl", "w_flare.mdl", "w_antidote.mdl", "w_adrenaline.mdl",
            "w_oxygen.mdl", "w_rad.mdl", "w_security.mdl", "w_hazmat.mdl", "w_silencer.mdl"
        };
        auto isVanillaDir = [&]() -> bool {
            // Directly under "models/w_*.mdl" (no extra subdirectory)
            const char* afterModels = (std::strncmp(lower, "models/", 7) == 0) ? (lower + 7) : lower;
            const char* subSlash = std::strchr(afterModels, '/');
            if (!subSlash) return true;
            // Official Sven Co-op / HL / OpFor / Blue Shift / HD-pack model directories
            const size_t dirLen = static_cast<size_t>(subSlash - afterModels);
            static constexpr const char* kVanillaDirs[] = {"hl", "hlclassic", "opfor", "bshift", "valve_hd"};
            for (const char* d : kVanillaDirs) {
                if (std::strlen(d) == dirLen && std::strncmp(afterModels, d, dirLen) == 0) {
                    return std::strchr(subSlash + 1, '/') == nullptr;
                }
            }
            return false;
        };
        bool isVanillaWeapon = false;
        if (isVanillaDir()) {
            for (const char* wm : kVanillaScModels) {
                if (std::strcmp(base, wm) == 0) {
                    isVanillaWeapon = true;
                    break;
                }
            }
        }
        outKind = isVanillaWeapon ? LootKind::Weapon : LootKind::HeavyWeapon;
        return true;
    }

    return false;
}

std::string CleanLootDisplayName(const char* modelName, LootKind kind) {
    if (!modelName || !modelName[0]) {
        if (kind == LootKind::Medkit) return "MEDKIT";
        if (kind == LootKind::Armor) return "HEV BATTERY";
        if (kind == LootKind::Ammo) return "AMMO";
        return "WEAPON";
    }
    std::string low;
    for (const char* p = modelName; *p; ++p) {
        char c = (*p == '\\') ? '/' : *p;
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    size_t slash = low.find_last_of('/');
    std::string base = (slash != std::string::npos) ? low.substr(slash + 1) : low;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);

    static constexpr struct { const char* key; const char* pretty; } kLootNames[] = {
        {"w_shotgun", "SPAS-12 SHOTGUN"}, {"w_9mmar", "MP5 / 9MMAR"}, {"w_9mmhandgun", "GLOCK 17"},
        {"w_357", ".357 PYTHON"}, {"w_eagle", "DESERT EAGLE"}, {"w_desert_eagle", "DESERT EAGLE"},
        {"w_rpg", "RPG LAUNCHER"}, {"w_gauss", "TAU CANNON"}, {"w_egon", "GLUON GUN"},
        {"w_m16", "M16A2 RIFLE"}, {"w_m40a1", "M40A1 SNIPER"}, {"w_saw", "M249 SAW"},
        {"w_m249", "M249 SAW"}, {"w_minigun", "M134 MINIGUN"}, {"w_crossbow", "CROSSBOW"},
        {"w_crowbar", "CROWBAR"}, {"w_pipe_wrench", "PIPE WRENCH"}, {"w_uzis", "DUAL UZI"},
        {"w_uzi", "UZI SMG"}, {"w_displacer", "DISPLACER CANNON"}, {"w_shock", "SHOCK ROACH"},
        {"w_spore_launcher", "SPORE LAUNCHER"}, {"w_grenade", "FRAG GRENADE"}, {"w_satchel", "SATCHEL CHARGE"},
        {"w_tripmine", "LASER TRIPMINE"}, {"w_snark", "SNARK NEST"}, {"w_medkit", "MEDKIT"},
        {"w_battery", "HEV BATTERY"}, {"w_suit", "HEV SUIT"}, {"w_longjump", "LONG JUMP MODULE"},
        {"w_shotbox", "12G BUCKSHOT"}, {"w_9mmarclip", "9MM AMMO"}, {"w_9mmclip", "9MM CLIP"},
        {"w_357ammobox", ".357 AMMO"}, {"w_argrenade", "M203 GRENADES"}, {"w_rpgammo", "RPG ROCKET"},
        {"w_gaussammo", "URANIUM CELLS"}, {"w_chainammo", "AMMO CRATE"}, {"w_crossbow_clip", "CROSSBOW BOLTS"},
        {"w_m40a1clip", "7.62MM CLIP"}, {"w_saw_clip", "5.56MM BOX"}
    };
    for (const auto& kv : kLootNames) {
        if (base == kv.key) return kv.pretty;
    }
    if (base.rfind("w_", 0) == 0) base = base.substr(2);
    std::string out;
    for (char c : base) {
        if (c == '_' || c == '-') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
        if (out.size() >= 20) break;
    }
    return out.empty() ? "SUPPLY" : out;
}

std::string GuessWeaponSpriteName(const char* modelName, LootKind kind) {
    if (kind != LootKind::Weapon && kind != LootKind::HeavyWeapon && kind != LootKind::Medkit) {
        return {};
    }
    if (!modelName || !modelName[0]) return {};
    std::string low;
    for (const char* p = modelName; *p; ++p) {
        char c = (*p == '\\') ? '/' : *p;
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    size_t slash = low.find_last_of('/');
    std::string base = (slash != std::string::npos) ? low.substr(slash + 1) : low;
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base.resize(dot);

    static constexpr struct { const char* mdl; const char* spr; } kAliases[] = {
        {"w_9mmar", "weapon_9mmAR"}, {"w_9mmhandgun", "weapon_9mmhandgun"},
        {"w_shotgun", "weapon_shotgun"}, {"w_357", "weapon_357"},
        {"w_eagle", "weapon_eagle"}, {"w_desert_eagle", "weapon_eagle"},
        {"w_rpg", "weapon_rpg"}, {"w_gauss", "weapon_gauss"},
        {"w_egon", "weapon_egon"}, {"w_m16", "weapon_m16"},
        {"w_m40a1", "weapon_sniperrifle"}, {"w_saw", "weapon_m249"},
        {"w_m249", "weapon_m249"}, {"w_minigun", "weapon_minigun"},
        {"w_crossbow", "weapon_crossbow"}, {"w_crowbar", "weapon_crowbar"},
        {"w_pipe_wrench", "weapon_pipewrench"}, {"w_uzis", "weapon_uzi"},
        {"w_uzi", "weapon_uzi"}, {"w_displacer", "weapon_displacer"},
        {"w_shock", "weapon_shockrifle"}, {"w_spore_launcher", "weapon_sporelauncher"},
        {"w_grenade", "weapon_handgrenade"}, {"w_satchel", "weapon_satchel"},
        {"w_tripmine", "weapon_tripmine"}, {"w_snark", "weapon_snark"},
        {"w_medkit", "weapon_medkit"}
    };
    for (const auto& kv : kAliases) {
        if (base == kv.mdl) return kv.spr;
    }
    if (base.rfind("w_", 0) == 0 && base.size() > 2) {
        return "weapon_" + base.substr(2);
    }
    return {};
}

} // namespace

WorldTracker& WorldTracker::Instance() {
    static WorldTracker instance;
    return instance;
}

void WorldTracker::Reset() {
    for (auto& s : scoreSlots_) s = RawScoreSlot{};
    for (auto& p : livePoses_) p = LivePlayerPose{};
    for (auto& h : pvpHostiles_) h = PvpHostileSlot{};
    for (int& lvl : squadLevels_) lvl = 0;
    for (float& off : tm3dStackOffY_) off = 0.0f;
    for (bool& shown : tm3dWasShown_) shown = false;
    lastUpdateDt_ = 0.016f;
    serverPvpActive_ = false;
    lastPvpSyncAt_ = -100.0;
    serverPvpOffAt_ = -100.0;
    squad2D_.clear();
    squad3D_.clear();
    totalTeammates_ = 0;
    mobBars_.clear();
    renderMobBars_.clear();
    dmgPops_.clear();
    grenades_.clear();
    renderGrenades_.clear();
    radarBlips_.clear();
    localHostiles_.clear();
    localAllies_.clear();
    lootItems_.clear();
    downedRings_.clear();
    for (auto& d : downedSlots_) d = DownedAgentRing{};
    previewDownedRing_ = DownedAgentRing{};
    radarState_ = RadarServerState{};
    trackedBreakableEnt_ = 0;
    trackedBreakableSeenAt_ = -100.0;
}

void WorldTracker::OnPlayerDisconnect(int clientIndex) {
    if (clientIndex < 1 || clientIndex > 32) return;
    scoreSlots_[clientIndex] = RawScoreSlot{};
    livePoses_[clientIndex] = LivePlayerPose{};
    pvpHostiles_[clientIndex] = PvpHostileSlot{};
    squadLevels_[clientIndex] = 0;
    tm3dStackOffY_[clientIndex] = 0.0f;
    tm3dWasShown_[clientIndex] = false;
    downedSlots_[clientIndex] = DownedAgentRing{};
}

SquadColorRgb WorldTracker::GetSquadColor(int playerIndex, int colorMode) {
    if (colorMode == 1) return SquadColorRgb{76, 224, 255, "#4CE0FF"};  // 统一友军青
    if (colorMode == 2) return SquadColorRgb{255, 140, 30, "#FF8C1E"};  // 统一全境橙
    static constexpr SquadColorRgb kPalette[10] = {
        {56, 216, 255, "#38D8FF"},  // SHD 青蓝
        {76, 232, 138, "#4CE88A"},  // 战术翡翠
        {255, 162, 40, "#FFA228"},  // 全境亮橙
        {184, 124, 255, "#B87CFF"}, // 电光紫
        {255, 224, 66, "#FFE042"},  // 警戒金黄
        {255, 112, 200, "#FF70C8"}, // 洋红
        {82, 242, 214, "#52F2D6"},  // 薄荷青
        {156, 232, 56, "#9CE838"},  // 酸橙绿
        {120, 166, 255, "#78A6FF"}, // 天际蓝
        {255, 184, 140, "#FFB88C"}  // 暖杏橙
    };
    int idx = (playerIndex > 0) ? ((playerIndex - 1) % 10) : 0;
    return kPalette[idx];
}

void WorldTracker::OnTargetInfoBreakable(double now) {
    if (!g_engfuncs.pEventAPI || !g_engfuncs.pEventAPI->EV_PlayerTrace ||
        !g_engfuncs.pEventAPI->EV_IndexFromTrace || !g_engfuncs.GetEntityByIndex) {
        return;
    }
    const auto& hud = GetHudState();
    float start[3] = {hud.viewOrg[0], hud.viewOrg[1], hud.viewOrg[2]};
    float end[3] = {
        start[0] + hud.viewForward[0] * 1024.0f,
        start[1] + hud.viewForward[1] * 1024.0f,
        start[2] + hud.viewForward[2] * 1024.0f
    };
    if (g_engfuncs.pEventAPI->EV_SetTraceHull) {
        g_engfuncs.pEventAPI->EV_SetTraceHull(2); // point hull
    }
    pmtrace_t tr{};
    g_engfuncs.pEventAPI->EV_PlayerTrace(start, end, PM_NORMAL, -1, &tr);
    if (tr.fraction < 1.0f && tr.ent > 0) {
        int entIdx = g_engfuncs.pEventAPI->EV_IndexFromTrace(&tr);
        if (entIdx > 0) {
            cl_entity_t* ent = g_engfuncs.GetEntityByIndex(entIdx);
            if (ent && !ent->player &&
                ((ent->model && ent->model->name[0] == '*') || entIdx > 32)) {
                trackedBreakableEnt_ = entIdx;
                trackedBreakableSeenAt_ = now;
            }
        }
    }
}

bool WorldTracker::LookupPlayerMaxVitals(const std::string& name, int& outMaxHp, int& outMaxAp) const {
    int lvl = 0;
    float dist = -1.0f;
    return LookupPlayerTargetMeta(name, outMaxHp, outMaxAp, lvl, dist);
}

bool WorldTracker::LookupPlayerTargetMeta(const std::string& name, int& outMaxHp, int& outMaxAp,
                                          int& outLevel, float& outDistMeters) const {
    if (name.empty() || !g_engfuncs.pfnGetPlayerInfo) return false;
    const auto& hud = GetHudState();
    for (int i = 1; i <= 32; ++i) {
        hud_player_info_t info{};
        g_engfuncs.pfnGetPlayerInfo(i, &info);
        if (!info.name || !info.name[0]) continue;
        if (name == info.name) {
            if (scoreSlots_[i].valid) {
                outMaxHp = (std::max)(100, scoreSlots_[i].maxHealth);
                outMaxAp = (std::max)(100, scoreSlots_[i].maxArmor);
            } else {
                outMaxHp = GetBaseMaxHealth();
                outMaxAp = GetBaseMaxArmor();
            }
            outLevel = squadLevels_[i];
            outDistMeters = -1.0f;
            if (livePoses_[i].valid && (hud.elapsedTime - livePoses_[i].lastSeenAt <= 1.2)) {
                float dx = livePoses_[i].origin[0] - hud.viewOrg[0];
                float dy = livePoses_[i].origin[1] - hud.viewOrg[1];
                float dz = livePoses_[i].origin[2] - hud.viewOrg[2];
                outDistMeters = std::sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMeter;
            }
            return true;
        }
    }
    return false;
}

void WorldTracker::OnSquadLevel(int clientIndex, int level) {
    if (clientIndex < 1 || clientIndex > 32) return;
    squadLevels_[clientIndex] = (std::max)(0, level);
}

void WorldTracker::OnServerPvpSync(bool active, const std::string& packed, double now) {
    for (int i = 0; i < 33; ++i) {
        pvpHostiles_[i] = PvpHostileSlot{};
    }
    if (!active) {
        serverPvpActive_ = false;
        serverPvpOffAt_ = now;
        // Immediately clear stale PvP-hidden ScoreInfo flags so teammates snap back to Squad Roster in 0ms
        for (int i = 1; i <= 32; ++i) {
            if (scoreSlots_[i].hpHidden || scoreSlots_[i].apHidden || scoreSlots_[i].team >= 16) {
                scoreSlots_[i].hpHidden = false;
                scoreSlots_[i].apHidden = false;
                scoreSlots_[i].showExtras = true;
                scoreSlots_[i].team = 0;
                if (scoreSlots_[i].health < 0) scoreSlots_[i].health = 100;
            }
        }
        return;
    }

    serverPvpActive_ = true;
    lastPvpSyncAt_ = now;

    // Parse "idx:hp:ap;idx:hp:ap"
    size_t pos = 0;
    while (pos < packed.size()) {
        size_t semi = packed.find(';', pos);
        std::string entry = (semi == std::string::npos) ? packed.substr(pos) : packed.substr(pos, semi - pos);
        size_t c1 = entry.find(':');
        if (c1 != std::string::npos) {
            size_t c2 = entry.find(':', c1 + 1);
            int idx = std::atoi(entry.substr(0, c1).c_str());
            if (idx >= 1 && idx <= 32) {
                int hp = (c2 != std::string::npos)
                             ? std::atoi(entry.substr(c1 + 1, c2 - c1 - 1).c_str())
                             : std::atoi(entry.substr(c1 + 1).c_str());
                int ap = (c2 != std::string::npos) ? std::atoi(entry.substr(c2 + 1).c_str()) : 0;
                pvpHostiles_[idx].isHostile = true;
                pvpHostiles_[idx].health = (std::max)(0, hp);
                pvpHostiles_[idx].armor = (std::max)(0, ap);
            }
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
}

void WorldTracker::OnServerRadarSync(uint32_t farMask16, uint32_t nearMask8, bool inConflict,
                                     const std::string& bossPacked, double now) {
    radarState_.serverActive = true;
    radarState_.farMask16 = farMask16;
    radarState_.nearMask8 = nearMask8;
    radarState_.inConflict = inConflict;
    radarState_.lastSyncAt = now;
    radarState_.bossOffsetsMeters.clear();

    size_t pos = 0;
    while (pos < bossPacked.size()) {
        size_t semi = bossPacked.find(';', pos);
        std::string item = (semi == std::string::npos) ? bossPacked.substr(pos) : bossPacked.substr(pos, semi - pos);
        size_t comma = item.find(',');
        if (comma != std::string::npos) {
            float dx = static_cast<float>(std::atof(item.substr(0, comma).c_str()));
            float dy = static_cast<float>(std::atof(item.substr(comma + 1).c_str()));
            radarState_.bossOffsetsMeters.emplace_back(dx, dy);
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
}

bool WorldTracker::IsEntityMarkedAllyByMobBar(const float pos[3]) const {
    for (const auto& mb : mobBars_) {
        if (!mb.isAlly) continue;
        float dx = mb.worldPos[0] - pos[0];
        float dy = mb.worldPos[1] - pos[1];
        float dz = mb.worldPos[2] - pos[2];
        if (dx * dx + dy * dy <= 72.0f * 72.0f && std::fabs(dz) <= 140.0f) {
            return true;
        }
    }
    return false;
}

bool WorldTracker::IsInConflict() const {
    const auto& hud = GetHudState();
    const double now = hud.elapsedTime;
    if (radarState_.serverActive && (now - radarState_.lastSyncAt <= 3.0) && radarState_.inConflict) {
        return true;
    }
    if (static_cast<float>(now) - hud.lastDamageTime < 4.5f && hud.lastDamageTime > 0.0f) {
        return true;
    }
    for (const auto& mb : mobBars_) {
        if (!mb.isAlly && mb.targetRatio > 0.01f && mb.distUnits <= 1600.0f) {
            return true;
        }
    }
    for (const auto& h : localHostiles_) {
        if (IsEntityMarkedAllyByMobBar(h.worldPos)) continue;
        float dx = h.worldPos[0] - hud.viewOrg[0];
        float dy = h.worldPos[1] - hud.viewOrg[1];
        if (dx * dx + dy * dy <= 1600.0f * 1600.0f) {
            return true;
        }
    }
    for (const auto& rb : radarBlips_) {
        if (rb.isRogue) return true;
    }
    return false;
}

void WorldTracker::OnScoreInfo(int clientIndex, int hp, int ap, int team,
                               bool hpHidden, bool apHidden, bool showExtras, double now) {
    if (clientIndex < 1 || clientIndex > 32) return;
    auto& slot = scoreSlots_[clientIndex];
    slot.valid = true;
    slot.hpHidden = hpHidden;
    slot.apHidden = apHidden;
    slot.showExtras = showExtras;
    if (!hpHidden && hp >= 0) {
        slot.health = hp;
        if (slot.health > slot.maxHealth) slot.maxHealth = slot.health;
        if (slot.maxHealth < 100) slot.maxHealth = 100;
    } else if (hpHidden) {
        // Clear stale friendly HP when player turns hostile/PvP so old numbers never freeze on HUD
        slot.health = -1;
    }
    if (!apHidden && ap >= 0) {
        slot.armor = ap;
        if (slot.armor > slot.maxArmor) slot.maxArmor = slot.armor;
        if (slot.maxArmor < 100) slot.maxArmor = 100;
    } else if (apHidden) {
        slot.armor = 0;
    }
    slot.team = team;
    slot.updatedAt = now;
}

void WorldTracker::AddWorldDamagePop(const float pos[3], int damage, int flags, double now) {
    if (damage <= 0) return;

    const auto& hud = GetHudState();
    const int motion = GetDmgNumMotion();
    rngState_ = rngState_ * 1664525u + 1013904223u;
    float r1 = static_cast<float>((rngState_ >> 16) & 0xFFu) / 255.0f;
    rngState_ = rngState_ * 1664525u + 1013904223u;
    float r2 = static_cast<float>((rngState_ >> 16) & 0xFFu) / 255.0f;

    popSideToggle_ = !popSideToggle_;
    float sideSign = popSideToggle_ ? 1.0f : -1.0f;
    const bool isKill = (flags & 2) != 0;

    WorldDamagePop pop{};
    pop.active = true;
    pop.damage = damage;
    pop.flags = flags;
    pop.motionStyle = motion;
    pop.startTime = now;

    if (motion == 1) {
        // Style 1: Vertical Smooth Float (minimal lateral jitter, crisp vertical climb)
        float jitter = (r1 - 0.5f) * 14.0f;
        pop.worldPos[0] = pos[0] + hud.viewRight[0] * jitter;
        pop.worldPos[1] = pos[1] + hud.viewRight[1] * jitter;
        pop.worldPos[2] = pos[2] + 10.0f + r2 * 6.0f;
        pop.velRight = 0.0f;
        pop.velUp = isKill ? 58.0f : 48.0f;
        pop.duration = isKill ? 1.05f : 0.88f;
    } else if (motion == 2) {
        // Style 2: Gravity Fountain Bounce (energetic upward launch + parabolic drop)
        float spread = sideSign * (8.0f + r1 * 12.0f);
        pop.worldPos[0] = pos[0] + hud.viewRight[0] * spread;
        pop.worldPos[1] = pos[1] + hud.viewRight[1] * spread;
        pop.worldPos[2] = pos[2] + 8.0f;
        pop.velRight = sideSign * (34.0f + r1 * 38.0f);
        pop.velUp = isKill ? 124.0f : (96.0f + r2 * 24.0f);
        pop.duration = isKill ? 1.08f : 0.90f;
    } else if (motion == 3) {
        // Style 3: Burst Pop & Hold (rapid outward snap then brakes sharply to hover cleanly)
        float sideOffset = sideSign * (14.0f + r1 * 10.0f);
        pop.worldPos[0] = pos[0] + hud.viewRight[0] * sideOffset;
        pop.worldPos[1] = pos[1] + hud.viewRight[1] * sideOffset;
        pop.worldPos[2] = pos[2] + 8.0f + r2 * 10.0f;
        pop.velRight = sideSign * (92.0f + r1 * 34.0f);
        pop.velUp = isKill ? 86.0f : (62.0f + r2 * 20.0f);
        pop.duration = isKill ? 1.05f : 0.86f;
    } else {
        // Style 0 (Default): Division 2 Side Arc (outward sweep clear of monster head)
        float sideOffset = sideSign * (18.0f + r1 * 12.0f);
        pop.worldPos[0] = pos[0] + hud.viewRight[0] * sideOffset;
        pop.worldPos[1] = pos[1] + hud.viewRight[1] * sideOffset;
        pop.worldPos[2] = pos[2] + 8.0f + r2 * 8.0f;
        pop.velRight = sideSign * (46.0f + r1 * 22.0f);
        pop.velUp = isKill ? 76.0f : 62.0f;
        pop.duration = isKill ? 1.05f : 0.85f;
    }

    if (dmgPops_.size() >= 48) {
        dmgPops_.erase(dmgPops_.begin());
    }
    dmgPops_.push_back(pop);

    // Instant 0ms depletion for one-shot kills: snap nearest 3D monster bar to 0% immediately!
    if (isKill && !mobBars_.empty()) {
        WorldMobBar* nearest = nullptr;
        float bestDistSq = 110.0f * 110.0f;
        for (auto& bar : mobBars_) {
            float dx = bar.worldPos[0] - pos[0];
            float dy = bar.worldPos[1] - pos[1];
            float dz = bar.worldPos[2] - pos[2];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < bestDistSq) {
                bestDistSq = d2;
                nearest = &bar;
            }
        }
        if (nearest) {
            nearest->targetRatio = 0.0f;
            nearest->displayRatio = 0.0f;
            // Keep brief white depletion flash (~0.20s) then expire cleanly
            nearest->lastSeenAt = (std::min)(nearest->lastSeenAt, now - 0.18);
        }
    }
}

void WorldTracker::AddSampleGrenade(double now) {
    const auto& hud = GetHudState();
    // Remove old preview grenades first
    grenades_.erase(
        std::remove_if(grenades_.begin(), grenades_.end(),
                       [](const TrackedGrenade& g) { return g.isPreview; }),
        grenades_.end());

    // 1. Front close lethal grenade (~3.5m ahead)
    TrackedGrenade front{};
    front.entIndex = -101;
    front.armed = true;
    front.isPreview = true;
    front.worldPos[0] = hud.viewOrg[0] + hud.viewForward[0] * 138.0f + hud.viewRight[0] * 26.0f;
    front.worldPos[1] = hud.viewOrg[1] + hud.viewForward[1] * 138.0f + hud.viewRight[1] * 26.0f;
    front.worldPos[2] = hud.viewOrg[2] + hud.viewForward[2] * 138.0f - 18.0f;
    front.firstSeenAt = now;
    front.lastSeenAt = now;
    front.expireAt = now + 5.0;
    grenades_.push_back(front);

    // 2. Rear-left off-screen grenade (~6.2m behind-left) to demonstrate directional arrow ring
    TrackedGrenade rear{};
    rear.entIndex = -102;
    rear.armed = true;
    rear.isPreview = true;
    rear.worldPos[0] = hud.viewOrg[0] - hud.viewForward[0] * 190.0f - hud.viewRight[0] * 150.0f;
    rear.worldPos[1] = hud.viewOrg[1] - hud.viewForward[1] * 190.0f - hud.viewRight[1] * 150.0f;
    rear.worldPos[2] = hud.viewOrg[2] - 12.0f;
    rear.firstSeenAt = now;
    rear.lastSeenAt = now;
    rear.expireAt = now + 5.0;
    grenades_.push_back(rear);
}

void WorldTracker::AddSampleWorldVfx(double now) {
    const auto& hud = GetHudState();
    // Horizontal forward & right vectors so sample ring & pillars sit naturally on the floor ahead
    float fwdX = hud.viewForward[0];
    float fwdY = hud.viewForward[1];
    float fwdLen = std::hypot(fwdX, fwdY);
    if (fwdLen > 0.001f) { fwdX /= fwdLen; fwdY /= fwdLen; }
    else { fwdX = 1.0f; fwdY = 0.0f; }
    float rightX = fwdY;
    float rightY = -fwdX;

    // 1. Sample Downed Agent Revive Ring 2.8m ahead (animates 0 -> 100% green fill + emerald burst!)
    previewDownedRing_ = DownedAgentRing{};
    previewDownedRing_.playerIndex = -201;
    previewDownedRing_.active = true;
    previewDownedRing_.isPreview = true;
    previewDownedRing_.worldPos[0] = hud.viewOrg[0] + fwdX * 112.0f;
    previewDownedRing_.worldPos[1] = hud.viewOrg[1] + fwdY * 112.0f;
    previewDownedRing_.worldPos[2] = hud.viewOrg[2] - 28.0f;
    previewDownedRing_.floorZ = TraceGroundFloorZ(previewDownedRing_.worldPos, 110.0f);
    previewDownedRing_.hasFloorZ = true;
    previewDownedRing_.downSince = now;
    previewDownedRing_.lastSeenAt = now;
    previewDownedRing_.expireAt = now + 7.0;
    previewDownedRing_.beingRevived = true;
    previewDownedRing_.reviveProgress = 0.0f;

    // 2. Sample 5 color-coded Division 2 Loot Pillars fanned in an arc 4.2m ahead
    lootItems_.erase(
        std::remove_if(lootItems_.begin(), lootItems_.end(),
                       [](const TrackedLootItem& item) { return item.isPreview; }),
        lootItems_.end());

    static constexpr LootKind kKinds[5] = {
        LootKind::Ammo, LootKind::Armor, LootKind::Weapon, LootKind::HeavyWeapon, LootKind::Medkit
    };
    static constexpr const char* kPreviewNames[5] = {
        "9MM AMMO BOX", "HEV BATTERY", "SPAS-12 SHOTGUN", "EXOTIC CUSTOM WPN", "MEDKIT"
    };
    static constexpr const char* kPreviewSprites[5] = {
        "", "", "weapon_shotgun", "weapon_m16", "weapon_medkit"
    };
    for (int i = 0; i < 5; ++i) {
        const float sideOff = static_cast<float>(i - 2) * 44.0f;
        const float fwdOff = 178.0f - std::fabs(static_cast<float>(i - 2)) * 10.0f;
        TrackedLootItem item{};
        item.entIndex = -301 - i;
        item.kind = kKinds[i];
        item.displayName = kPreviewNames[i];
        item.weaponSpriteName = kPreviewSprites[i];
        item.isPreview = true;
        item.worldPos[0] = hud.viewOrg[0] + fwdX * fwdOff + rightX * sideOff;
        item.worldPos[1] = hud.viewOrg[1] + fwdY * fwdOff + rightY * sideOff;
        item.worldPos[2] = hud.viewOrg[2] - 28.0f;
        item.floorZ = TraceGroundFloorZ(item.worldPos, 110.0f);
        item.hasFloorZ = true;
        item.lastSeenAt = now;
        item.expireAt = now + 7.0;
        lootItems_.push_back(item);
    }
}

void WorldTracker::OnCreateBlood(const float pos[3], int size, double now) {
    if (!IsHitmarkerEnabled() || ServerBridge::Instance().IsConnected()) {
        return;
    }
    auto& hud = GetHudState();
    // Require genuine local player combat fire within the last 0.50s (RMB ADS never updates lastFireTime!)
    if ((now - hud.lastFireTime) > 0.50 && hud.fireKick <= 0.03f) {
        return;
    }
    // Check that the blood burst happened right along the local player's crosshair ray
    float d[3] = {
        pos[0] - hud.viewOrg[0],
        pos[1] - hud.viewOrg[1],
        pos[2] - hud.viewOrg[2]
    };
    float along = d[0] * hud.viewForward[0] + d[1] * hud.viewForward[1] + d[2] * hud.viewForward[2];
    if (along < 12.0f || along > 2400.0f) {
        return;
    }
    float px = d[0] - hud.viewForward[0] * along;
    float py = d[1] - hud.viewForward[1] * along;
    float pz = d[2] - hud.viewForward[2] * along;
    float perp = std::sqrt(px * px + py * py + pz * pz);
    float maxPerp = (std::min)(52.0f, 16.0f + along * 0.042f);
    if (perp <= maxPerp) {
        // Avoid overwriting a fresh kill hitmarker within 0.14s
        if (hud.hitmarker.active && hud.hitmarker.isKill && (now - hud.hitmarker.startTime) < 0.14) {
            return;
        }
        bool isHeavy = (size >= 11);
        hud.TriggerHitmarker(false, isHeavy, false);
    }
}

void WorldTracker::OnNativeCrosshairTarget(const std::string& name, bool /*isHostile*/, bool isAlly,
                                           int /*health*/, int /*maxHealth*/, double /*now*/) {
    if (name.empty() || mobBars_.empty()) return;
    const auto& hud = GetHudState();

    // Stamp exact monster display name onto the closest visible HurtPopNumber 3D bar right along the crosshair ray
    WorldMobBar* bestBar = nullptr;
    float bestScore = 1e9f;
    for (auto& bar : mobBars_) {
        if (bar.isAlly != isAlly) continue; // Never cross-contaminate ally vs hostile names!
        float targetPt[3] = {bar.worldPos[0], bar.worldPos[1], bar.worldPos[2] - 24.0f};
        float d[3] = {
            targetPt[0] - hud.viewOrg[0],
            targetPt[1] - hud.viewOrg[1],
            targetPt[2] - hud.viewOrg[2]
        };
        float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len < 16.0f || len > 1900.0f) continue;
        float dot = (d[0] * hud.viewForward[0] + d[1] * hud.viewForward[1] + d[2] * hud.viewForward[2]) / len;
        if (dot <= 0.990f) continue; // Tight ~8 deg crosshair cone
        if (!HasWorldLineOfSight(hud.viewOrg, targetPt)) continue;
        // Prefer tightest angular alignment, tie-broken by closer monster
        float score = (1.0f - dot) * 4000.0f + len * 0.02f;
        if (score < bestScore) {
            bestScore = score;
            bestBar = &bar;
        }
    }
    if (bestBar) {
        bestBar->crosshairName = name;
    }
}

bool WorldTracker::ProjectWorldToScreen(const float worldPos[3], int viewportWidth, int viewportHeight,
                                        float& outX, float& outY, float& outDistUnits) {
    if (viewportWidth <= 0 || viewportHeight <= 0) return false;
    const auto& s = GetHudState();

    float delta[3] = {
        worldPos[0] - s.viewOrg[0],
        worldPos[1] - s.viewOrg[1],
        worldPos[2] - s.viewOrg[2]
    };
    float depth = Dot3(delta, s.viewForward);
    if (depth <= 8.0f) {
        return false;
    }
    outDistUnits = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);

    // Primary path: use the engine / MetaHookSv Renderer.dll exact gWorldToScreen matrix!
    // Guarantees 100% pixel-locked alignment regardless of default_fov, zoom, bob, punchangle, or 3P.
    if (g_engfuncs.pTriAPI && g_engfuncs.pTriAPI->WorldToScreen) {
        float w[3] = {worldPos[0], worldPos[1], worldPos[2]};
        float ndc[3] = {0.0f, 0.0f, 0.0f};
        int clipped = g_engfuncs.pTriAPI->WorldToScreen(w, ndc);
        if (clipped != 0) {
            return false;
        }
        if (ndc[0] < -1.08f || ndc[0] > 1.08f || ndc[1] < -1.08f || ndc[1] > 1.08f) {
            return false;
        }
        outX = (0.5f + 0.5f * ndc[0]) * static_cast<float>(viewportWidth);
        outY = (0.5f - 0.5f * ndc[1]) * static_cast<float>(viewportHeight);
        return true;
    }

    // Fallback projection if pTriAPI is unavailable
    float cx = Dot3(delta, s.viewRight);
    float cy = Dot3(delta, s.viewUp);
    float fovDeg = std::clamp(s.fov, 10.0f, 150.0f);
    float tanHalf43 = std::tan(fovDeg * 0.5f * (kPi / 180.0f));
    float tanHalfY = tanHalf43 * 0.75f;
    float aspect = static_cast<float>(viewportWidth) / static_cast<float>(viewportHeight);
    float tanHalfX = tanHalfY * aspect;

    float ndcX = cx / (depth * tanHalfX);
    float ndcY = cy / (depth * tanHalfY);
    if (ndcX < -1.08f || ndcX > 1.08f || ndcY < -1.08f || ndcY > 1.08f) {
        return false;
    }
    outX = (0.5f + 0.5f * ndcX) * static_cast<float>(viewportWidth);
    outY = (0.5f - 0.5f * ndcY) * static_cast<float>(viewportHeight);
    return true;
}

// Trace against BOTH static worldspawn BSP AND solid brush entities (func_wall, func_breakable crates, func_door),
// while ignoring studio models (players/monsters -> zero close-range flickering!) and transparent glass!
bool WorldTracker::HasWorldLineOfSight(const float start[3], const float end[3]) {
    if (!g_engfuncs.pEventAPI || !g_engfuncs.pEventAPI->EV_PlayerTrace) {
        return true;
    }
    if (g_engfuncs.pEventAPI->EV_SetTraceHull) {
        g_engfuncs.pEventAPI->EV_SetTraceHull(2); // point hull
    }
    float s[3] = {start[0], start[1], start[2]};
    float e[3] = {end[0], end[1], end[2]};
    pmtrace_t tr{};
    g_engfuncs.pEventAPI->EV_PlayerTrace(s, e, PM_STUDIO_IGNORE | PM_GLASS_IGNORE, -1, &tr);
    return tr.fraction >= 0.98f;
}

bool WorldTracker::OnAddEntity(int /*type*/, cl_entity_t* ent, const char* modelName) {
    if (!IsPluginEnabled() || !ent) {
        return true;
    }

    const double now = GetHudState().elapsedTime;

    // 0. Record exact render-frame interpolated 3D position for every visible teammate
    //    AND apply MetaHookSv Renderer.dll post-process teammate glow outline (fx 30/31/32)!
    if (ent->player && ent->index >= 1 && ent->index <= 32) {
        cl_entity_t* local = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
        if (!local || local->index != ent->index) {
            auto& pose = livePoses_[ent->index];
            pose.valid = true;
            pose.hasCorpseModel = ((ent->curstate.effects & 0x80) == 0); // !EF_NODRAW
            pose.weaponModelIndex = ent->curstate.weaponmodel;
            pose.origin[0] = ent->origin[0];
            pose.origin[1] = ent->origin[1];
            pose.origin[2] = ent->origin[2];
            pose.headZ = (ent->curstate.usehull == 1) ? 34.0f : 50.0f;
            pose.lastSeenAt = now;

            // Pure-client MetaHookSv Renderer.dll Teammate Glow Outline (friendly teammates only; NEVER PvP hostiles!)
            if (UiHost::Instance().HasMetaRenderer() && IsAllyGlowEnabled() &&
                ent->curstate.rendermode == 0 && ent->curstate.renderfx == 0) {
                const int localIdx = local ? local->index : 0;
                const bool localScoreValid = (localIdx >= 1 && localIdx <= 32 && scoreSlots_[localIdx].valid);
                const int localTeam = localScoreValid ? scoreSlots_[localIdx].team : 0;
                const auto& sc = scoreSlots_[ent->index];

                bool isRogue = false;
                const bool pvpProtoFresh = serverPvpActive_ && (now - lastPvpSyncAt_ <= 2.5);
                const bool pvpJustEnded = (!serverPvpActive_ && (now - serverPvpOffAt_ <= 4.0));
                if (pvpProtoFresh) {
                    isRogue = pvpHostiles_[ent->index].isHostile;
                } else if (!pvpJustEnded && sc.valid) {
                    const bool teamMismatch = localScoreValid && (sc.team != localTeam) && (sc.team != 0 || localTeam != 0);
                    const bool hiddenByPvp = sc.hpHidden && sc.apHidden && sc.showExtras;
                    isRogue = teamMismatch || hiddenByPvp;
                }
                const bool isAlive = (!sc.valid || sc.health != 0);

                if (!isRogue && isAlive) {
                    const auto& hud = GetHudState();
                    float dx = ent->origin[0] - hud.viewOrg[0];
                    float dy = ent->origin[1] - hud.viewOrg[1];
                    float dz = ent->origin[2] - hud.viewOrg[2];
                    float distMeters = std::sqrt(dx * dx + dy * dy + dz * dz) / kUnitsPerMeter;
                    float maxDist = GetAllyGlowMaxDistMeters();
                    if (maxDist >= 199.0f || distMeters <= maxDist) {
                        const int gMode = GetAllyGlowMode();
                        // MetaHookSv Renderer.dll enginedef.h:
                        //   30 = kRenderFxPostProcessGlow (visible only)
                        //   31 = kRenderFxPostProcessGlowWallHack (always through walls)
                        //   32 = kRenderFxPostProcessGlowWallHackBehindWallOnly (behind walls only)
                        ent->curstate.renderfx = (gMode == 0) ? 32 : ((gMode == 1) ? 31 : 30);
                        SquadColorRgb col = GetSquadColor(ent->index, GetAllyGlowColorMode());
                        ent->curstate.rendercolor.r = col.r;
                        ent->curstate.rendercolor.g = col.g;
                        ent->curstate.rendercolor.b = col.b;
                        ent->curstate.renderamt = static_cast<int>(std::lround(GetAllyGlowThick()));
                    }
                }
            }
        }
    }

    if (!modelName || !modelName[0]) {
        return true;
    }

    // 1. Intercept HurtPopNumber monster overhead health bar sprite
    if (IsWorldMobHpEnabled() && ContainsSubstring(modelName, "hurtpopnumber/healthbarfix.spr")) {
        // When the connected Open Bridge server declares MobHp capability, MOBHP| packets drive all
        // 3D monster bars authoritatively — suppress the legacy sprite immediately to prevent duplicate bars
        // on tall/large monsters (e.g. Baby Gargantua whose server absmax.z sits far above client maxs.z).
        if (ServerBridge::Instance().IsConnected() && ServerBridge::Instance().HasCap(BridgeCap_MobHp)) {
            return false;
        }
        float ratio = std::clamp(ent->curstate.frame / 10.0f, 0.0f, 1.0f);
        uint8_t r = ent->curstate.rendercolor.r;
        uint8_t g = ent->curstate.rendercolor.g;
        uint8_t b = ent->curstate.rendercolor.b;
        bool isAlly = (g > 150 && r < 120);
        bool isMachine = (r < 110 && g < 110 && b < 110);

        WorldMobBar* target = nullptr;
        for (auto& bar : mobBars_) {
            if (bar.entIndex == ent->index) {
                target = &bar;
                break;
            }
        }
        if (!target) {
            if (mobBars_.size() >= 48) {
                mobBars_.erase(mobBars_.begin());
            }
            mobBars_.push_back(WorldMobBar{});
            target = &mobBars_.back();
            target->entIndex = ent->index;
            target->displayRatio = ratio;
            target->trailRatio = ratio;
        } else {
            // Detect recycled sprite entity index (teleported to a different monster or faction flipped)
            float jx = ent->origin[0] - target->worldPos[0];
            float jy = ent->origin[1] - target->worldPos[1];
            float jz = ent->origin[2] - target->worldPos[2];
            if ((jx * jx + jy * jy + jz * jz) > (72.0f * 72.0f) ||
                target->isAlly != isAlly || (now - target->lastSeenAt) > 0.22) {
                target->crosshairName.clear();
                target->displayName.clear();
                target->isBoss = false;
                target->displayRatio = ratio;
                target->trailRatio = ratio;
            }
        }

        target->worldPos[0] = ent->origin[0];
        target->worldPos[1] = ent->origin[1];
        target->worldPos[2] = ent->origin[2];
        target->targetRatio = ratio;
        if (ratio > target->trailRatio) {
            target->trailRatio = ratio;
        }
        target->spriteScale = (ent->curstate.scale > 0.01f) ? ent->curstate.scale : 0.22f;
        target->r = r;
        target->g = g;
        target->b = b;
        target->isAlly = isAlly;
        target->isMachine = isMachine;
        target->lastSeenAt = now;

        return false; // Suppress vanilla blurry sprite for SvenDivision players
    }

    // 2. Intercept HurtPopNumber blocky damage number sprites when SDIV protocol drives 3D numbers
    if (IsWorldDmgNumEnabled() &&
        ServerBridge::Instance().IsConnected() &&
        ContainsSubstring(modelName, "hurtpopnumber/num.spr")) {
        return false;
    }

    // 2b. Pure-client Native Grenade / Explosive Hazard Tracking (zero server plugin required!)
    //     Verified against svencoop_sdk:
    //       - ALL weapon/ammo pickups (weapon_handgrenade, weapon_satchel, ammo_ARgrenades, ammo_sporeclip)
    //         inherit CBasePhysicsObject::FallInit() -> solid == SOLID_TRIGGER (1), sequence == 0.
    //       - ALL live projectiles (CGrenade::ShootTimed/ShootContact, CRpgRocket, CSporeGrenade,
    //         in-flight CSatchelCharge) have solid == SOLID_BBOX (2) or SOLID_SLIDEBOX (3).
    //       - Planted live CSatchelCharge transitions to SOLID_TRIGGER (1) with sequence == 1.
    if (IsGrenadeWarnEnabled() && !ent->player && ent->index > 32 &&
        (ent->curstate.effects & 0x80) == 0 && // !EF_NODRAW
        (ent->curstate.effects & 8) == 0 &&    // !EF_ROTATE
        modelName[0] != '*') {
        std::string lowerMdl(modelName);
        for (char& ch : lowerMdl) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        if (lowerMdl.size() > 4 && lowerMdl.substr(lowerMdl.size() - 4) == ".mdl") {
            size_t slash = lowerMdl.find_last_of("/\\");
            std::string base = (slash != std::string::npos) ? lowerMdl.substr(slash + 1) : lowerMdl;

            // Never track pickup-only ammo/box models (e.g. w_argrenade.mdl, spore_ammo.mdl, w_rpgammo.mdl)
            const bool isPickupOnlyModel =
                (base == "w_argrenade.mdl" || base == "spore_ammo.mdl" ||
                 base.find("ammo") != std::string::npos ||
                 base.find("clip") != std::string::npos ||
                 base.find("box") != std::string::npos);

            const bool isSatchel = (base == "w_satchel.mdl");
            const bool isDirectProj =
                (base == "rpgrocket.mdl" || base == "hvr.mdl" || base == "grenade.mdl" ||
                 base == "spore.mdl" || base == "m79_grenade.mdl" || base == "40mm_grenade.mdl");
            const bool isExplosiveModel =
                !isPickupOnlyModel &&
                (isDirectProj || base == "w_grenade.mdl" || isSatchel ||
                 base == "mortar.mdl" || base == "hegrenade.mdl" ||
                 ((base.rfind("w_", 0) == 0) &&
                  (base.find("grenade") != std::string::npos ||
                   base.find("frag") != std::string::npos ||
                   base.find("m67") != std::string::npos)));

            if (isExplosiveModel) {
                constexpr int kSolidTrigger = 1;
                const bool isLiveSolid =
                    (ent->curstate.solid == kSolidBbox || ent->curstate.solid == kSolidSlidebox);
                const bool isPlantedSatchel =
                    isSatchel && (ent->curstate.solid == kSolidTrigger) && (ent->curstate.sequence == 1);

                if (isLiveSolid || isPlantedSatchel) {
                    TrackedGrenade* slot = nullptr;
                    for (auto& g : grenades_) {
                        if (!g.isPreview && g.entIndex == ent->index) {
                            slot = &g;
                            break;
                        }
                    }
                    if (!slot) {
                        if (grenades_.size() >= 16) {
                            grenades_.erase(grenades_.begin());
                        }
                        TrackedGrenade g{};
                        g.entIndex = ent->index;
                        g.armed = true;
                        g.isSatchel = isSatchel;
                        g.isDirectProj = isDirectProj;
                        g.hasMotion = !isDirectProj;
                        g.approaching = !isDirectProj;
                        for (int k = 0; k < 3; ++k) {
                            g.initialPos[k] = ent->origin[k];
                            g.initialAng[k] = ent->angles[k];
                            g.prevPos[k] = ent->origin[k];
                            g.worldPos[k] = ent->origin[k];
                        }
                        g.firstSeenAt = now;
                        g.lastSeenAt = now;
                        g.prevPosAt = now;
                        g.expireAt = now + (isSatchel ? 20.0 : 5.5);
                        grenades_.push_back(g);
                    } else {
                        for (int k = 0; k < 3; ++k) {
                            slot->worldPos[k] = ent->origin[k];
                        }
                        slot->lastSeenAt = now;
                        if (slot->isDirectProj) {
                            const double dtPos = now - slot->prevPosAt;
                            if (dtPos >= 0.015) {
                                float vx = ent->origin[0] - slot->prevPos[0];
                                float vy = ent->origin[1] - slot->prevPos[1];
                                float vz = ent->origin[2] - slot->prevPos[2];
                                float moveDist = std::sqrt(vx * vx + vy * vy + vz * vz);
                                float speed = static_cast<float>(moveDist / dtPos);
                                const auto& hudRef = GetHudState();
                                float toMeX = hudRef.viewOrg[0] - ent->origin[0];
                                float toMeY = hudRef.viewOrg[1] - ent->origin[1];
                                float toMeZ = hudRef.viewOrg[2] - ent->origin[2];
                                float toMeLen = std::sqrt(toMeX * toMeX + toMeY * toMeY + toMeZ * toMeZ);
                                if (speed < 55.0f) {
                                    // Resting/slow timed spore or stuck explosive nearby -> still warn
                                    slot->approaching = true;
                                } else if (moveDist > 0.5f && toMeLen > 1.0f) {
                                    float closingCos = (vx * toMeX + vy * toMeY + vz * toMeZ) / (moveDist * toMeLen);
                                    slot->approaching = (closingCos >= 0.30f);
                                }
                                slot->hasMotion = true;
                                for (int k = 0; k < 3; ++k) {
                                    slot->prevPos[k] = ent->origin[k];
                                }
                                slot->prevPosAt = now;
                            }
                        }
                        if (isSatchel) {
                            slot->expireAt = now + 2.0; // Planted satchels stay live until detonated/removed
                        }
                    }
                }
            }
        }
    }

    // 2c. Pure-client Division 2 3D Loot Pillar tracking (Weapons / Medkits / Armor / Ammo)
    if (IsLootBeamsEnabled() && !ent->player && ent->index > 32) {
        LootKind lKind = LootKind::Weapon;
        if (ClassifyLootPickup(ent, modelName, lKind)) {
            if (lKind != LootKind::Ammo || IsLootAmmoEnabled()) {
                TrackedLootItem* slot = nullptr;
                for (auto& item : lootItems_) {
                    if (!item.isPreview && item.entIndex == ent->index) {
                        slot = &item;
                        break;
                    }
                }
                if (!slot) {
                    if (lootItems_.size() >= 64) {
                        // Evict oldest non-preview entry
                        for (auto it = lootItems_.begin(); it != lootItems_.end(); ++it) {
                            if (!it->isPreview) {
                                lootItems_.erase(it);
                                break;
                            }
                        }
                    }
                    TrackedLootItem item{};
                    item.entIndex = ent->index;
                    item.kind = lKind;
                    item.displayName = CleanLootDisplayName(modelName, lKind);
                    item.weaponSpriteName = GuessWeaponSpriteName(modelName, lKind);
                    item.modelPath = modelName ? modelName : "";
                    item.worldPos[0] = ent->origin[0];
                    item.worldPos[1] = ent->origin[1];
                    item.worldPos[2] = ent->origin[2];
                    item.floorZ = TraceGroundFloorZ(item.worldPos, 48.0f);
                    item.hasFloorZ = true;
                    item.lastSeenAt = now;
                    lootItems_.push_back(item);
                } else {
                    const float dx = ent->origin[0] - slot->worldPos[0];
                    const float dy = ent->origin[1] - slot->worldPos[1];
                    const float dz = ent->origin[2] - slot->worldPos[2];
                    const bool moved = (dx * dx + dy * dy + dz * dz) > 9.0f;
                    slot->kind = lKind;
                    if (slot->displayName.empty() || (modelName && slot->modelPath != modelName)) {
                        slot->displayName = CleanLootDisplayName(modelName, lKind);
                        slot->weaponSpriteName = GuessWeaponSpriteName(modelName, lKind);
                        slot->modelPath = modelName ? modelName : "";
                    }
                    slot->worldPos[0] = ent->origin[0];
                    slot->worldPos[1] = ent->origin[1];
                    slot->worldPos[2] = ent->origin[2];
                    if (!slot->hasFloorZ || moved) {
                        slot->floorZ = TraceGroundFloorZ(slot->worldPos, 48.0f);
                        slot->hasFloorZ = true;
                    }
                    slot->lastSeenAt = now;
                }
            }
        }
    }

    // 3. Pure client-side local hostile monster tracking for Minimap + 0ms Native Kill Hitmarker + Target Kill Refresh
    if ((IsMinimapEnabled() || IsHitmarkerEnabled() || IsWorldMobHpEnabled() ||
         GetTargetInfoMode() == 1) &&
        !ent->player && ent->index > 32) {
        bool isBoss = false;
        if (ClassifyLocalHostileEntity(ent, modelName, isBoss)) {
            LocalHostileEnt* slot = nullptr;
            for (auto& h : localHostiles_) {
                if (h.entIndex == ent->index) {
                    slot = &h;
                    break;
                }
            }
            if (!slot) {
                if (localHostiles_.size() >= 96) {
                    localHostiles_.erase(localHostiles_.begin());
                }
                localHostiles_.push_back(LocalHostileEnt{});
                slot = &localHostiles_.back();
                slot->entIndex = ent->index;
                slot->lastModelPtr = ent->model;
                slot->cleanName = CleanMonsterModelName(modelName);
            } else if (slot->lastModelPtr != ent->model || slot->cleanName.empty()) {
                slot->lastModelPtr = ent->model;
                slot->cleanName = CleanMonsterModelName(modelName);
            }
            slot->worldPos[0] = ent->origin[0];
            slot->worldPos[1] = ent->origin[1];
            slot->worldPos[2] = ent->origin[2];
            float zTop = (ent->curstate.maxs[2] > 10.0f) ? (ent->curstate.maxs[2] + 12.0f) : 64.0f;
            slot->headOffsetZ = std::clamp(zTop, 32.0f, 160.0f);
            slot->isBoss = isBoss;
            slot->lastSeenAt = now;
        } else if (IsWorldMobHpEnabled() && ClassifyLocalAllyNpcEntity(ent, modelName)) {
            LocalHostileEnt* slot = nullptr;
            for (auto& a : localAllies_) {
                if (a.entIndex == ent->index) {
                    slot = &a;
                    break;
                }
            }
            if (!slot) {
                if (localAllies_.size() >= 64) {
                    localAllies_.erase(localAllies_.begin());
                }
                localAllies_.push_back(LocalHostileEnt{});
                slot = &localAllies_.back();
                slot->entIndex = ent->index;
                slot->lastModelPtr = ent->model;
                slot->cleanName = CleanMonsterModelName(modelName);
            } else if (slot->lastModelPtr != ent->model || slot->cleanName.empty()) {
                slot->lastModelPtr = ent->model;
                slot->cleanName = CleanMonsterModelName(modelName);
            }
            slot->worldPos[0] = ent->origin[0];
            slot->worldPos[1] = ent->origin[1];
            slot->worldPos[2] = ent->origin[2];
            float zTop = (ent->curstate.maxs[2] > 10.0f) ? (ent->curstate.maxs[2] + 12.0f) : 64.0f;
            slot->headOffsetZ = std::clamp(zTop, 32.0f, 160.0f);
            slot->isBoss = false;
            slot->lastSeenAt = now;
        } else if (ent->curstate.solid == kSolidNot || IsEntityPlayingDeathSequence(ent)) {
            // Monster entered death animation (frame 1, 0ms!) or turned SOLID_NOT:
            // prune from local radar immediately, snap crosshair Target Info to 0 HP, & fire 0ms Kill Hitmarker!
            for (auto it = localHostiles_.begin(); it != localHostiles_.end(); ++it) {
                if (it->entIndex == ent->index) {
                    auto& hud = GetHudState();
                    float d[3] = {
                        it->worldPos[0] - hud.viewOrg[0],
                        it->worldPos[1] - hud.viewOrg[1],
                        (it->worldPos[2] + it->headOffsetZ * 0.45f) - hud.viewOrg[2]
                    };
                    float along = d[0] * hud.viewForward[0] + d[1] * hud.viewForward[1] + d[2] * hud.viewForward[2];
                    if (along > 12.0f && along < 2400.0f) {
                        float px = d[0] - hud.viewForward[0] * along;
                        float py = d[1] - hud.viewForward[1] * along;
                        float pz = d[2] - hud.viewForward[2] * along;
                        float perp = std::sqrt(px * px + py * py + pz * pz);
                        float maxPerp = (std::min)(76.0f, 26.0f + along * 0.060f);
                        if (perp <= maxPerp) {
                            // Instantly clear lingering vanilla ch4 residual HP on Target Info card!
                            SystemUiRouter::Instance().NotifyTargetKilled(it->cleanName, now);
                            if (IsHitmarkerEnabled() && !ServerBridge::Instance().IsConnected() &&
                                ((now - hud.lastFireTime) <= 0.55 || hud.fireKick > 0.03f)) {
                                hud.TriggerHitmarker(true, true, false);
                            }
                        }
                    }
                    localHostiles_.erase(it);
                    break;
                }
            }
        }
    }

    return true;
}

void WorldTracker::OnServerMobHp(int entIndex, const float pos[3], int hp, int maxHp, int flags,
                                 const std::string& name, double now) {
    if (entIndex <= 0) return;
    // hp <= 0 removes the bar immediately
    if (hp <= 0) {
        mobBars_.erase(
            std::remove_if(mobBars_.begin(), mobBars_.end(),
                           [&](const WorldMobBar& b) { return b.isProto && b.entIndex == entIndex; }),
            mobBars_.end());
        return;
    }

    float ratio = std::clamp(static_cast<float>(hp) / static_cast<float>((std::max)(1, maxHp)), 0.0f, 1.0f);
    const bool isAlly = (flags & 1) != 0;
    const bool isBoss = (flags & 2) != 0;
    const bool isMachine = (flags & 4) != 0;

    WorldMobBar* target = nullptr;
    for (auto& b : mobBars_) {
        if (b.isProto && b.entIndex == entIndex) {
            target = &b;
            break;
        }
    }
    if (!target) {
        if (mobBars_.size() >= 32) {
            // Evict oldest proto bar if full
            auto oldest = mobBars_.begin();
            for (auto it = mobBars_.begin(); it != mobBars_.end(); ++it) {
                if (it->lastSeenAt < oldest->lastSeenAt) oldest = it;
            }
            mobBars_.erase(oldest);
        }
        mobBars_.push_back(WorldMobBar{});
        target = &mobBars_.back();
        target->entIndex = entIndex;
        target->isProto = true;
        target->displayRatio = ratio;
        target->trailRatio = ratio;
    }

    target->worldPos[0] = pos[0];
    target->worldPos[1] = pos[1];
    target->worldPos[2] = pos[2];
    target->targetRatio = ratio;
    if (ratio > target->trailRatio) target->trailRatio = ratio;
    target->spriteScale = isBoss ? 0.34f : 0.24f;
    target->isAlly = isAlly;
    target->isBoss = isBoss;
    target->isMachine = isMachine;
    if (isAlly) { target->r = 56; target->g = 216; target->b = 255; }
    else if (isBoss) { target->r = 255; target->g = 140; target->b = 24; }
    else { target->r = 255; target->g = 62; target->b = 68; }
    if (!name.empty()) {
        target->displayName = name;
        target->crosshairName = name;
    }
    target->lastSeenAt = now;
    target->protoExpireAt = now + 2.4;
}

void WorldTracker::Update(double now, float dt) {
    dt = std::clamp(dt, 0.001f, 0.1f);
    lastUpdateDt_ = dt;
    const auto& hud = GetHudState();

    // 1. Smooth monster health bar fills & prune expired bars (0.26s for sprite bars, protoExpireAt for MOBHP bridge bars)
    for (auto it = mobBars_.begin(); it != mobBars_.end();) {
        const bool expired = it->isProto ? (now > it->protoExpireAt) : ((now - it->lastSeenAt) > 0.26);
        if (expired) {
            it = mobBars_.erase(it);
            continue;
        }
        if (it->isProto && g_engfuncs.GetEntityByIndex && g_engfuncs.GetLocalPlayer) {
            cl_entity_t* local = g_engfuncs.GetLocalPlayer();
            cl_entity_t* ent = g_engfuncs.GetEntityByIndex(it->entIndex);
            if (local && ent && ent->curstate.messagenum == local->curstate.messagenum &&
                ent->curstate.solid != 0) {
                it->worldPos[0] = ent->origin[0];
                it->worldPos[1] = ent->origin[1];
                float topZ = (ent->curstate.maxs[2] > 8.0f) ? (ent->origin[2] + ent->curstate.maxs[2] + 16.0f)
                                                            : (ent->origin[2] + 66.0f);
                it->worldPos[2] = topZ;
            }
        }
        float diff = it->targetRatio - it->displayRatio;
        if (std::fabs(diff) < 0.004f) it->displayRatio = it->targetRatio;
        else it->displayRatio += diff * std::clamp(dt * 14.0f, 0.0f, 1.0f);

        if (it->trailRatio > it->displayRatio) {
            it->trailRatio = (std::max)(it->displayRatio, it->trailRatio - 0.55f * dt);
        } else {
            it->trailRatio = it->displayRatio;
        }
        ++it;
    }

    // 2. Advance & prune 3D floating damage numbers (4 custom motion styles!)
    for (auto it = dmgPops_.begin(); it != dmgPops_.end();) {
        float age = static_cast<float>(now - it->startTime);
        if (age < 0.0f || age >= it->duration) {
            it = dmgPops_.erase(it);
            continue;
        }
        it->worldPos[0] += hud.viewRight[0] * it->velRight * dt;
        it->worldPos[1] += hud.viewRight[1] * it->velRight * dt;
        it->worldPos[2] += it->velUp * dt;
        if (it->motionStyle == 1) {
            // Vertical Smooth Float
            it->velUp *= std::pow(0.65f, dt);
        } else if (it->motionStyle == 2) {
            // Gravity Fountain Bounce (strong downward gravity arc)
            it->velUp -= 225.0f * dt;
            it->velRight *= std::pow(0.70f, dt);
        } else if (it->motionStyle == 3) {
            // Burst Pop & Hold (rapid brake into steady hover)
            float brake = std::pow(0.025f, dt);
            it->velRight *= brake;
            it->velUp *= brake;
        } else {
            // Default Style 0: Division 2 Side Arc
            it->velUp = (std::max)(10.0f, it->velUp - 75.0f * dt);
            it->velRight *= std::pow(0.25f, dt);
        }
        ++it;
    }

    // 3. Expire stale live teammate poses & local hostile monster radar entries (and smooth native HP bars)
    for (int i = 1; i <= 32; ++i) {
        if (livePoses_[i].valid && (now - livePoses_[i].lastSeenAt > 0.35)) {
            livePoses_[i].valid = false;
        }
    }
    for (auto it = localHostiles_.begin(); it != localHostiles_.end();) {
        if (now - it->lastSeenAt > 0.25) {
            it = localHostiles_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = localAllies_.begin(); it != localAllies_.end();) {
        if (now - it->lastSeenAt > 0.25) {
            it = localAllies_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = grenades_.begin(); it != grenades_.end();) {
        const bool expired = it->isPreview
                                 ? (now > it->expireAt)
                                 : ((now - it->lastSeenAt) > 0.24 || (it->armed && now > it->expireAt));
        if (expired) {
            it = grenades_.erase(it);
        } else {
            ++it;
        }
    }

    // 3b. Prune expired 3D Loot Pillar entries
    for (auto it = lootItems_.begin(); it != lootItems_.end();) {
        const bool expired = it->isPreview ? (now > it->expireAt) : ((now - it->lastSeenAt) > 0.28);
        if (expired || (!it->isPreview && it->kind == LootKind::Ammo && !IsLootAmmoEnabled())) {
            it = lootItems_.erase(it);
        } else {
            ++it;
        }
    }

    // 3c. Update 3D Downed Teammate Ground Rings + Medkit Revive Progress (3.0s Sven Co-op cast)
    downedRings_.clear();
    if (IsReviveRingEnabled()) {
        cl_entity_t* localEnt = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
        const int localIdx = localEnt ? localEnt->index : 0;
        const bool localScoreValid = (localIdx >= 1 && localIdx <= 32 && scoreSlots_[localIdx].valid);
        const int localTeam = localScoreValid ? scoreSlots_[localIdx].team : 0;
        const bool pvpProtoFresh = serverPvpActive_ && (now - lastPvpSyncAt_ <= 2.5);
        const bool pvpJustEnded = (!serverPvpActive_ && (now - serverPvpOffAt_ <= 4.0));

        const bool localHasMedkit =
            hud.hasActiveWeapon && !hud.spectator && hud.health > 0 &&
            (ContainsIgnoreCaseAscii(hud.rawWeaponSpriteName, "medkit") ||
             ContainsIgnoreCaseAscii(hud.weaponName, "medkit"));
        const bool localMedkitHasCharge =
            (hud.ammoType < 0) || (hud.reserveAmmo >= 45) || (hud.clip >= 45);

        auto isTeammateHoldingMedkit = [&](int idx) -> bool {
            if (!studioApi_ || !studioApi_->GetModelByIndex) return false;
            const int widx = livePoses_[idx].weaponModelIndex;
            if (widx <= 0) return false;
            const model_t* m = studioApi_->GetModelByIndex(widx);
            if (!m || !m->name[0]) return false;
            return ContainsIgnoreCaseAscii(m->name, "medkit");
        };

        for (int i = 1; i <= 32; ++i) {
            if (i == localIdx) continue;
            auto& ring = downedSlots_[i];
            const auto& sc = scoreSlots_[i];
            const auto& pose = livePoses_[i];

            bool isSpec = false;
            if (g_engfuncs.pfnGetPlayerInfo) {
                hud_player_info_t info{};
                g_engfuncs.pfnGetPlayerInfo(i, &info);
                isSpec = (info.spectator != 0);
            }
            bool isRogue = false;
            if (pvpProtoFresh) {
                isRogue = pvpHostiles_[i].isHostile;
            } else if (!pvpJustEnded && sc.valid) {
                const bool teamMismatch = localScoreValid && (sc.team != localTeam) && (sc.team != 0 || localTeam != 0);
                const bool hiddenByPvp = sc.hpHidden && sc.apHidden && sc.showExtras;
                isRogue = teamMismatch || hiddenByPvp;
            }

            const bool isDownedCorpse =
                sc.valid && sc.health <= 0 && !isSpec && !isRogue &&
                pose.valid && pose.hasCorpseModel;

            if (isDownedCorpse) {
                if (!ring.active || ring.reviveBurst) {
                    ring = DownedAgentRing{};
                    ring.playerIndex = i;
                    ring.active = true;
                    ring.downSince = now;
                }
                const float dx = pose.origin[0] - ring.worldPos[0];
                const float dy = pose.origin[1] - ring.worldPos[1];
                const float dz = pose.origin[2] - ring.worldPos[2];
                const bool moved = (dx * dx + dy * dy + dz * dz) > 16.0f;
                ring.worldPos[0] = pose.origin[0];
                ring.worldPos[1] = pose.origin[1];
                ring.worldPos[2] = pose.origin[2];
                if (!ring.hasFloorZ || moved) {
                    ring.floorZ = TraceGroundFloorZ(ring.worldPos, 72.0f);
                    ring.hasFloorZ = true;
                }
                ring.lastSeenAt = now;

                // Check if local player is actively holding RMB medkit aimed at this downed corpse
                bool revivingNow = false;
                if (localHasMedkit && hud.attack2Held && (localMedkitHasCharge || ring.reviveProgress > 0.05f)) {
                    float toCorpse[3] = {
                        ring.worldPos[0] - hud.viewOrg[0],
                        ring.worldPos[1] - hud.viewOrg[1],
                        (ring.floorZ + 10.0f) - hud.viewOrg[2]
                    };
                    float dist = std::sqrt(toCorpse[0] * toCorpse[0] + toCorpse[1] * toCorpse[1] + toCorpse[2] * toCorpse[2]);
                    if (dist <= 118.0f && dist > 1.0f) {
                        float aimDot = (toCorpse[0] * hud.viewForward[0] +
                                        toCorpse[1] * hud.viewForward[1] +
                                        toCorpse[2] * hud.viewForward[2]) / dist;
                        if (aimDot >= 0.68f) {
                            revivingNow = true;
                        }
                    }
                }

                // Check if another living teammate is holding medkit right beside this downed corpse
                bool allyReviving = false;
                if (!revivingNow) {
                    for (int j = 1; j <= 32; ++j) {
                        if (j == i || j == localIdx) continue;
                        if (!scoreSlots_[j].valid || scoreSlots_[j].health <= 0 || !livePoses_[j].valid) continue;
                        float adx = livePoses_[j].origin[0] - ring.worldPos[0];
                        float ady = livePoses_[j].origin[1] - ring.worldPos[1];
                        float adz = livePoses_[j].origin[2] - ring.worldPos[2];
                        if ((adx * adx + ady * ady) <= (94.0f * 94.0f) && std::fabs(adz) <= 58.0f &&
                            isTeammateHoldingMedkit(j)) {
                            allyReviving = true;
                            break;
                        }
                    }
                }

                ring.beingRevived = (revivingNow || allyReviving);
                if (revivingNow) {
                    ring.reviveProgress = std::clamp(ring.reviveProgress + dt / 3.0f, 0.0f, 1.0f);
                } else if (allyReviving) {
                    ring.reviveProgress = std::clamp(ring.reviveProgress + dt / 3.0f, 0.0f, 0.94f);
                } else if (ring.reviveProgress > 0.0f) {
                    ring.reviveProgress = (std::max)(0.0f, ring.reviveProgress - dt * 1.45f);
                }
                downedRings_.push_back(ring);
            } else if (ring.active) {
                // Transition from downed -> revived alive teammate triggers 0.65s emerald completion burst!
                if (!ring.reviveBurst && sc.valid && sc.health > 0 && (now - ring.lastSeenAt) <= 1.2) {
                    ring.reviveBurst = true;
                    ring.reviveBurstAt = now;
                    ring.reviveProgress = 1.0f;
                    ring.beingRevived = false;
                }
                if (ring.reviveBurst && (now - ring.reviveBurstAt) < 0.68) {
                    downedRings_.push_back(ring);
                } else {
                    ring = DownedAgentRing{};
                }
            }
        }

        // Advance live preview downed ring (0 -> 100% green fill over 3.2s + emerald completion burst!)
        if (previewDownedRing_.active) {
            const double age = now - previewDownedRing_.downSince;
            if (now > previewDownedRing_.expireAt) {
                previewDownedRing_.active = false;
            } else {
                const float cycle = static_cast<float>(std::fmod(age, 4.2));
                if (cycle < 3.0f) {
                    previewDownedRing_.reviveBurst = false;
                    previewDownedRing_.beingRevived = true;
                    previewDownedRing_.reviveProgress = std::clamp(cycle / 3.0f, 0.0f, 1.0f);
                } else if (cycle < 3.68f) {
                    if (!previewDownedRing_.reviveBurst) {
                        previewDownedRing_.reviveBurst = true;
                        previewDownedRing_.reviveBurstAt = now - static_cast<double>(cycle - 3.0f);
                    }
                    previewDownedRing_.reviveProgress = 1.0f;
                    previewDownedRing_.beingRevived = false;
                } else {
                    previewDownedRing_.reviveBurst = false;
                    previewDownedRing_.beingRevived = false;
                    previewDownedRing_.reviveProgress = 0.0f;
                }
                downedRings_.push_back(previewDownedRing_);
            }
        }
    }

    // 4. Pure-client 0ms func_breakable shatter detection (for Target Info card instant zeroing on ANY server!)
    if (trackedBreakableEnt_ > 0) {
        const auto& ti = SystemUiRouter::Instance().GetTargetInfo();
        if (!ti.active || ti.kind != TargetKind::Breakable || ti.killed || ti.isInvincible ||
            (now - trackedBreakableSeenAt_) > 2.6) {
            trackedBreakableEnt_ = 0;
        } else if (g_engfuncs.GetEntityByIndex && g_engfuncs.GetLocalPlayer) {
            cl_entity_t* local = g_engfuncs.GetLocalPlayer();
            cl_entity_t* ent = g_engfuncs.GetEntityByIndex(trackedBreakableEnt_);
            const int localMsg = local ? local->curstate.messagenum : 0;
            const bool droppedFromPvs = (localMsg > 0 && ent && ent->curstate.messagenum != localMsg &&
                                         (now - ti.lastUpdatedAt) <= 1.25);
            const bool turnedNonSolid = (!ent || ent->curstate.solid == kSolidNot ||
                                         (ent->curstate.effects & 0x80) != 0); // EF_NODRAW
            if (turnedNonSolid || droppedFromPvs) {
                SystemUiRouter::Instance().NotifyTargetKilled("", now);
                trackedBreakableEnt_ = 0;
            }
        }
    }
}

void WorldTracker::ProjectForRender(int viewportWidth, int viewportHeight) {
    const auto& hud = GetHudState();
    const double now = hud.elapsedTime;
    const float dpi = std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.72f, 2.0f);
    const float mobHeightLiftPx = GetWorldMobHeightPx() * dpi;
    const float tm3dHeightLiftPx = GetTm3dHeightPx() * dpi;

    // 1. Project all active 3D monster bars (Open Bridge MOBHP| + legacy HurtPopNumber sprite)
    //    Uses R_RenderView's live interpolated cl_entity_t->origin for native 100+ FPS smooth tracking!
    cl_entity_t* localEntForMob = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    const int localMsgForMob = localEntForMob ? localEntForMob->curstate.messagenum : -1;

    renderMobBars_.clear();
    for (auto& b : mobBars_) {
        // Deduplicate: skip legacy healthbarfix.spr bars when Open Bridge MobHp is active or an authoritative MOBHP| bar covers this monster!
        if (!b.isProto) {
            if (ServerBridge::Instance().IsConnected() && ServerBridge::Instance().HasCap(BridgeCap_MobHp)) {
                b.visible = false;
                continue;
            }
            bool coveredByProto = false;
            for (const auto& pb : mobBars_) {
                if (!pb.isProto) continue;
                float dx = pb.worldPos[0] - b.worldPos[0];
                float dy = pb.worldPos[1] - b.worldPos[1];
                float dz = pb.worldPos[2] - b.worldPos[2];
                if ((dx * dx + dy * dy) <= (72.0f * 72.0f) && std::fabs(dz) <= 260.0f) {
                    coveredByProto = true;
                    break;
                }
            }
            if (coveredByProto) {
                b.visible = false;
                continue;
            }
        }

        float renderPos[3] = {b.worldPos[0], b.worldPos[1], b.worldPos[2]};
        float losTarget[3] = {b.worldPos[0], b.worldPos[1], b.worldPos[2] - 24.0f};

        if (b.isProto) {
            // Authoritative Open Bridge MOBHP|: lock directly to monster entity's live interpolated frame position!
            if (g_engfuncs.GetEntityByIndex && b.entIndex > 0) {
                cl_entity_t* mobEnt = g_engfuncs.GetEntityByIndex(b.entIndex);
                if (mobEnt && localMsgForMob > 0 && mobEnt->curstate.messagenum == localMsgForMob) {
                    if (mobEnt->curstate.solid == kSolidNot || IsEntityPlayingDeathSequence(mobEnt)) {
                        b.visible = false;
                        continue;
                    }
                    float topZ = (mobEnt->curstate.maxs[2] > 10.0f) ? (mobEnt->curstate.maxs[2] + 16.0f) : 68.0f;
                    renderPos[0] = mobEnt->origin[0];
                    renderPos[1] = mobEnt->origin[1];
                    renderPos[2] = mobEnt->origin[2] + topZ;
                    b.worldPos[0] = renderPos[0];
                    b.worldPos[1] = renderPos[1];
                    b.worldPos[2] = renderPos[2];
                    losTarget[0] = mobEnt->origin[0];
                    losTarget[1] = mobEnt->origin[1];
                    losTarget[2] = mobEnt->origin[2] + topZ * 0.55f;
                } else {
                    // Entity not currently in client PVS -> never wallhack!
                    b.visible = false;
                    continue;
                }
            }
        } else {
            // Legacy healthbarfix.spr: match 3D monster/ally entity for name, LOS torso, AND 144Hz smooth origin lock!
            bool matchedBoss = (b.spriteScale >= 0.32f);
            std::string matchedName;

            auto findBestMatch3D = [&](const std::vector<LocalHostileEnt>& pool) -> const LocalHostileEnt* {
                const LocalHostileEnt* best = nullptr;
                float bestScore3D = 1e9f;
                for (const auto& h : pool) {
                    float dx = h.worldPos[0] - b.worldPos[0];
                    float dy = h.worldPos[1] - b.worldPos[1];
                    float horizSq = dx * dx + dy * dy;
                    float maxHoriz = h.isBoss ? 68.0f : 44.0f;
                    if (horizSq > maxHoriz * maxHoriz) continue;

                    // Health bar sprite always floats directly above its monster's origin (reject other floors/ledges!)
                    float dzAboveOrigin = b.worldPos[2] - h.worldPos[2];
                    if (dzAboveOrigin < 4.0f || dzAboveOrigin > (h.headOffsetZ + 64.0f)) continue;

                    float expectedZ = h.worldPos[2] + h.headOffsetZ;
                    float dzErr = b.worldPos[2] - expectedZ;
                    float score3D = horizSq + dzErr * dzErr * 1.4f;
                    if (score3D < bestScore3D) {
                        bestScore3D = score3D;
                        best = &h;
                    }
                }
                return best;
            };

            const LocalHostileEnt* bestH = b.isAlly ? findBestMatch3D(localAllies_) : findBestMatch3D(localHostiles_);
            if (!bestH && b.isAlly) {
                bestH = findBestMatch3D(localHostiles_);
            }
            if (bestH) {
                matchedName = bestH->cleanName;
                if (!b.isAlly && bestH->isBoss) matchedBoss = true;
                // Lock renderPos to the live interpolated monster entity so even 6.67Hz sprites glide at 144Hz!
                if (g_engfuncs.GetEntityByIndex && bestH->entIndex > 0) {
                    cl_entity_t* mobEnt = g_engfuncs.GetEntityByIndex(bestH->entIndex);
                    if (mobEnt && localMsgForMob > 0 && mobEnt->curstate.messagenum == localMsgForMob) {
                        float topZ = (mobEnt->curstate.maxs[2] > 10.0f) ? (mobEnt->curstate.maxs[2] + 16.0f) : (bestH->headOffsetZ + 6.0f);
                        renderPos[0] = mobEnt->origin[0];
                        renderPos[1] = mobEnt->origin[1];
                        renderPos[2] = mobEnt->origin[2] + topZ;
                        losTarget[0] = mobEnt->origin[0];
                        losTarget[1] = mobEnt->origin[1];
                        losTarget[2] = mobEnt->origin[2] + topZ * 0.55f;
                    } else {
                        losTarget[0] = bestH->worldPos[0];
                        losTarget[1] = bestH->worldPos[1];
                        losTarget[2] = bestH->worldPos[2] + bestH->headOffsetZ * 0.55f;
                    }
                }
            }

            b.isBoss = matchedBoss;
            b.displayName = !b.crosshairName.empty() ? b.crosshairName : matchedName;
        }

        float sx = 0.0f, sy = 0.0f, dist = 0.0f;
        if (ProjectWorldToScreen(renderPos, viewportWidth, viewportHeight, sx, sy, dist) &&
            dist <= 1850.0f && HasWorldLineOfSight(hud.viewOrg, losTarget)) {
            b.visible = true;
            b.screenX = sx;
            b.screenY = sy - mobHeightLiftPx;
            b.distUnits = dist;
            float sizeMul = b.isBoss ? 1.36f : std::clamp(b.spriteScale / 0.22f, 0.96f, 1.28f);
            // Keep bar width nearly constant across distance so far bars never look half-empty under fixed-size names
            float distScale = std::clamp(760.0f / (std::max)(dist, 240.0f), 0.90f, 1.08f);
            b.barWidthPx = std::clamp(82.0f * sizeMul * distScale, 74.0f, 130.0f);
            // Solid 1.0 opacity across combat range; only brief soft edge fade at far cutoff (1750..1850u)
            b.alpha = (dist > 1750.0f) ? std::clamp((1850.0f - dist) / 100.0f, 0.0f, 1.0f) : 1.0f;
            renderMobBars_.push_back(b);
        } else {
            b.visible = false;
        }
    }

    // 1b. Project active 3D & off-screen Grenade Hazard Warnings (144Hz interpolated entity origin!)
    renderGrenades_.clear();
    if (IsGrenadeWarnEnabled() && !grenades_.empty()) {
        const float maxDistMeters = GetGrenadeWarnRangeMeters();
        const float maxDistUnits = maxDistMeters * kUnitsPerMeter;
        const float cxScreen = static_cast<float>(viewportWidth) * 0.5f;
        const float cyScreen = static_cast<float>(viewportHeight) * 0.5f;
        const float ringRadius = (std::min)(static_cast<float>(viewportWidth), static_cast<float>(viewportHeight)) * 0.20f;
        const float margin = 46.0f * dpi;

        for (auto& g : grenades_) {
            if (!g.armed) continue;
            if (g.isDirectProj && (!g.hasMotion || !g.approaching)) continue;
            if (!g.isPreview && g_engfuncs.GetEntityByIndex && g.entIndex > 0) {
                cl_entity_t* gEnt = g_engfuncs.GetEntityByIndex(g.entIndex);
                if (!gEnt || localMsgForMob <= 0 || gEnt->curstate.messagenum != localMsgForMob ||
                    (gEnt->curstate.effects & 0x80) != 0) {
                    continue;
                }
                g.worldPos[0] = gEnt->origin[0];
                g.worldPos[1] = gEnt->origin[1];
                g.worldPos[2] = gEnt->origin[2] + 10.0f;
            }

            float delta[3] = {
                g.worldPos[0] - hud.viewOrg[0],
                g.worldPos[1] - hud.viewOrg[1],
                g.worldPos[2] - hud.viewOrg[2]
            };
            float distU = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
            if (distU > maxDistUnits || distU < 4.0f) {
                continue;
            }
            float distM = distU / kUnitsPerMeter;

            float sx = 0.0f, sy = 0.0f, pDist = 0.0f;
            bool inView = ProjectWorldToScreen(g.worldPos, viewportWidth, viewportHeight, sx, sy, pDist) &&
                          sx >= margin && sx <= (static_cast<float>(viewportWidth) - margin) &&
                          sy >= margin && sy <= (static_cast<float>(viewportHeight) - margin);

            TrackedGrenade out = g;
            out.visible = true;
            out.distMeters = distM;
            out.danger = std::clamp(1.0f - (distM / (std::max)(4.0f, maxDistMeters * 0.85f)), 0.0f, 1.0f);

            if (inView) {
                out.offScreen = false;
                out.screenX = sx;
                out.screenY = sy;
            } else {
                out.offScreen = true;
                float camX = Dot3(delta, hud.viewRight);
                float camY = Dot3(delta, hud.viewUp);
                if (std::fabs(camX) < 0.001f && std::fabs(camY) < 0.001f) {
                    camY = -1.0f; // Directly behind -> point downward
                }
                float angle = std::atan2(-camY, camX); // +X right, +Y down
                out.dirAngleRad = angle;
                out.screenX = cxScreen + std::cos(angle) * ringRadius;
                out.screenY = cyScreen + std::sin(angle) * ringRadius;
            }
            renderGrenades_.push_back(out);
        }
    }

    // 2. Collect & project Squad Roster (2D bottom-right + 3D overhead teammates + Minimap radar blips)
    squad2D_.clear();
    squad3D_.clear();
    radarBlips_.clear();
    totalTeammates_ = 0;

    if (!hud.inGame || (!IsSquad2dEnabled() && !IsSquad3dEnabled() && !IsPvpRogueEnabled() && !IsMinimapEnabled())) {
        return;
    }

    if (!g_engfuncs.pfnGetPlayerInfo || !g_engfuncs.GetEntityByIndex || !g_engfuncs.GetLocalPlayer) {
        return;
    }

    cl_entity_t* localEnt = g_engfuncs.GetLocalPlayer();
    const int localIdx = localEnt ? localEnt->index : 0;
    const int localMsgNum = localEnt ? localEnt->curstate.messagenum : -1;
    const bool localScoreValid = (localIdx >= 1 && localIdx <= 32 && scoreSlots_[localIdx].valid);
    const int localTeam = localScoreValid ? scoreSlots_[localIdx].team : 0;

    std::vector<SquadMember> allTeammates;
    std::vector<SquadMember> allRogues;
    allTeammates.reserve(16);

    for (int i = 1; i <= 32; ++i) {
        hud_player_info_t info{};
        g_engfuncs.pfnGetPlayerInfo(i, &info);
        if (!info.name || !info.name[0] || info.thisplayer || info.spectator) {
            continue;
        }

        auto& sc = scoreSlots_[i];
        // If player slot was recycled by a different player, drop stale cached vitals/level
        if (!sc.lastName.empty() && sc.lastName != info.name) {
            sc = RawScoreSlot{};
            livePoses_[i] = LivePlayerPose{};
            pvpHostiles_[i] = PvpHostileSlot{};
            squadLevels_[i] = 0;
        }
        sc.lastName = info.name;

        const bool hasFreshLivePose = livePoses_[i].valid && (now - livePoses_[i].lastSeenAt <= 0.35);
        // Require either a valid ScoreInfo received on THIS map or an active live entity pose.
        // Prevents stale cl.players[] entries from kicked bots or previous maps from lingering!
        if (!sc.valid && !hasFreshLivePose) {
            continue;
        }

        // Detect PvP / hostile Rogue Agent:
        //   Authoritative Nullplay server PVP| sync takes priority (0ms instant toggle + live enemy HP/AP).
        //   Fallback on non-Nullplay servers uses ScoreInfo team/classify & hidden flags.
        bool isRogue = false;
        bool hasRogueVitals = false;
        const bool pvpProtoFresh = serverPvpActive_ && (now - lastPvpSyncAt_ <= 2.5);
        const bool pvpJustEnded = (!serverPvpActive_ && (now - serverPvpOffAt_ <= 4.0));
        if (pvpProtoFresh) {
            if (pvpHostiles_[i].isHostile) {
                isRogue = true;
                hasRogueVitals = true;
            }
        } else if (!pvpJustEnded && sc.valid) {
            // Exact Sven Co-op SendScoreInfoToOtherPlayer semantics (svencoop_sdk/dlls/player.cpp:1815):
            //   - InitScoreInfo placeholder sends hp=-128, ap=-128, showExtras=0, team=CLASS_PLAYER(2)
            //   - Real PvP hostile player sends hp=-128, ap=-128, showExtras=1 (or mismatched team/classify!)
            const bool teamMismatch = localScoreValid && (sc.team != localTeam) && (sc.team != 0 || localTeam != 0);
            const bool hiddenByPvp = sc.hpHidden && sc.apHidden && sc.showExtras;
            if (teamMismatch || hiddenByPvp) {
                isRogue = true;
            }
        }

        SquadMember m{};
        m.playerIndex = i;
        m.valid = true;
        m.isRogue = isRogue;
        m.hasRogueVitals = hasRogueVitals;
        m.name = info.name;
        m.level = squadLevels_[i];
        if (isRogue && hasRogueVitals) {
            m.health = pvpHostiles_[i].health;
            m.maxHealth = (std::max)(100, m.health);
            m.armor = pvpHostiles_[i].armor;
            m.maxArmor = (std::max)(100, m.armor);
            m.team = sc.team;
            m.lastScoreAt = now;
        } else if (sc.valid && !isRogue) {
            m.health = (sc.health >= 0) ? sc.health : 100;
            m.maxHealth = sc.maxHealth;
            m.armor = sc.armor;
            m.maxArmor = sc.maxArmor;
            m.team = sc.team;
            m.lastScoreAt = sc.updatedAt;
        } else if (isRogue) {
            m.health = 100;
            m.maxHealth = 100;
            m.armor = 0;
            m.maxArmor = 100;
            m.team = sc.team;
            m.lastScoreAt = sc.updatedAt;
        } else {
            m.health = 100;
            m.maxHealth = 100;
            m.armor = 0;
            m.maxArmor = 100;
        }

        // Prefer render-frame interpolated pose captured in HUD_AddEntity; fall back to GetEntityByIndex
        float baseOrg[3] = {0.0f, 0.0f, 0.0f};
        float headZ = 50.0f;
        bool hasPose = false;
        if (livePoses_[i].valid && (now - livePoses_[i].lastSeenAt <= 0.35)) {
            baseOrg[0] = livePoses_[i].origin[0];
            baseOrg[1] = livePoses_[i].origin[1];
            baseOrg[2] = livePoses_[i].origin[2];
            headZ = livePoses_[i].headZ;
            hasPose = true;
        } else {
            cl_entity_t* ent = g_engfuncs.GetEntityByIndex(i);
            if (ent && ent->model && ent->curstate.messagenum == localMsgNum && localMsgNum > 0) {
                baseOrg[0] = ent->origin[0];
                baseOrg[1] = ent->origin[1];
                baseOrg[2] = ent->origin[2];
                headZ = (ent->curstate.usehull == 1) ? 34.0f : 50.0f;
                hasPose = true;
            }
        }

        if (hasPose) {
            m.worldPos[0] = baseOrg[0];
            m.worldPos[1] = baseOrg[1];
            m.worldPos[2] = baseOrg[2] + headZ;
            m.hasWorldPos = true;

            RadarPlayerBlip blip{};
            blip.playerIndex = i;
            blip.worldPos[0] = baseOrg[0];
            blip.worldPos[1] = baseOrg[1];
            blip.worldPos[2] = baseOrg[2];
            blip.isRogue = isRogue;
            blip.isAlive = (m.health > 0);
            radarBlips_.push_back(blip);

            float dx = baseOrg[0] - hud.viewOrg[0];
            float dy = baseOrg[1] - hud.viewOrg[1];
            float dz = baseOrg[2] - hud.viewOrg[2];
            float distU = std::sqrt(dx * dx + dy * dy + dz * dz);
            m.distMeters = distU / kUnitsPerMeter;

            const float rangeMeters = GetTm3dRangeMeters();
            const bool unlimitedRange = (rangeMeters >= 199.0f);
            const int wallMode = GetTm3dWallMode(); // 0=visible only, 1=behind-wall compact pill, 2=full behind-wall
            const bool showBars = IsTm3dBarsEnabled();

            const bool wantRogue3d = isRogue && IsPvpRogueEnabled() && (!hasRogueVitals || m.health > 0);
            const bool wantAlly3d = (!isRogue) && IsSquad3dEnabled() && m.health > 0;
            const bool inRange = isRogue
                                     ? (distU <= (unlimitedRange ? 2400.0f : (std::min)(2400.0f, rangeMeters * kUnitsPerMeter)))
                                     : (unlimitedRange ? (distU <= 8200.0f) : (m.distMeters <= rangeMeters));

            if ((wantRogue3d || wantAlly3d) && distU >= 22.0f && inRange) {
                float sx = 0.0f, sy = 0.0f, pDist = 0.0f;
                float torsoTarget[3] = {baseOrg[0], baseOrg[1], baseOrg[2] + 18.0f};
                if (ProjectWorldToScreen(m.worldPos, viewportWidth, viewportHeight, sx, sy, pDist)) {
                    const bool hasLos = HasWorldLineOfSight(hud.viewOrg, torsoTarget);
                    if (isRogue) {
                        // PvP fairness: NEVER show Rogue Agents through solid walls
                        if (hasLos) {
                            m.onScreen = true;
                            m.behindWall = false;
                            m.showBar = true;
                            m.compactPill = false;
                            m.screenX = sx;
                            m.screenY = sy - tm3dHeightLiftPx;
                            m.screenScale = std::clamp(480.0f / (std::max)(pDist, 160.0f), 0.72f, 1.12f);
                        }
                    } else if (hasLos) {
                        m.onScreen = true;
                        m.behindWall = false;
                        m.showBar = showBars;
                        m.compactPill = !showBars;
                        m.screenX = sx;
                        m.screenY = sy - tm3dHeightLiftPx;
                        m.screenScale = std::clamp(480.0f / (std::max)(pDist, 160.0f), 0.72f, 1.12f);
                    } else if (wallMode > 0) {
                        m.onScreen = true;
                        m.behindWall = true;
                        m.showBar = (wallMode == 2) && showBars;
                        m.compactPill = !m.showBar;
                        m.screenX = sx;
                        m.screenY = sy - tm3dHeightLiftPx;
                        m.screenScale = std::clamp(480.0f / (std::max)(pDist, 240.0f), 0.70f, 1.05f);
                    }
                }
            }
        } else {
            m.distMeters = 999.0f;
        }

        if (isRogue) {
            allRogues.push_back(std::move(m));
        } else {
            allTeammates.push_back(std::move(m));
        }
    }

    totalTeammates_ = static_cast<int>(allTeammates.size());

    // Bug #5: Sort 2D Squad Roster stably by playerIndex so teammate rows never jump around as players move!
    std::sort(allTeammates.begin(), allTeammates.end(), [](const SquadMember& a, const SquadMember& b) {
        return a.playerIndex < b.playerIndex;
    });

    if (IsSquad2dEnabled()) {
        const size_t max2d = (std::min)(allTeammates.size(), static_cast<size_t>(GetSquadMaxCount()));
        squad2D_.assign(allTeammates.begin(), allTeammates.begin() + static_cast<ptrdiff_t>(max2d));
    }

    // Populate 3D world overhead markers: prioritize visible Rogue Agents, then visible teammates, then closest behind-wall
    const size_t max3d = static_cast<size_t>(GetTm3dMaxCount());
    if (IsPvpRogueEnabled()) {
        std::sort(allRogues.begin(), allRogues.end(), [](const SquadMember& a, const SquadMember& b) {
            return a.distMeters < b.distMeters;
        });
        for (const auto& r : allRogues) {
            if (r.onScreen && squad3D_.size() < max3d) {
                squad3D_.push_back(r);
            }
        }
    }
    if (IsSquad3dEnabled()) {
        std::sort(allTeammates.begin(), allTeammates.end(), [](const SquadMember& a, const SquadMember& b) {
            if (a.behindWall != b.behindWall) return !a.behindWall;
            return a.distMeters < b.distMeters;
        });
        for (const auto& m : allTeammates) {
            if (m.onScreen && squad3D_.size() < max3d) {
                squad3D_.push_back(m);
            }
        }
    }

    // 3. Anti-Overlap Vertical Stacking for 3D Teammate & PvP Nameplates
    //    When teammates bunch up in 3D view, cleanly fan overlapping tags into a vertical stack with smooth easing!
    bool shownThisFrame[33] = {};
    for (const auto& m : squad3D_) {
        if (m.playerIndex >= 1 && m.playerIndex <= 32) {
            shownThisFrame[m.playerIndex] = true;
        }
    }

    if (IsTm3dStackEnabled() && squad3D_.size() > 1) {
        const float dpi = std::clamp(static_cast<float>(viewportHeight) / 1080.0f, 0.72f, 2.0f);
        const float userScale = GetTm3dScale();
        const int distMode = GetTm3dDistMode();
        const bool showDm = IsTm3dDiamondEnabled();

        auto estimateNameDp = [](const std::string& name) -> float {
            float dp = 0.0f;
            size_t limit = (std::min)(name.size(), static_cast<size_t>(16));
            for (size_t i = 0; i < limit;) {
                unsigned char c = static_cast<unsigned char>(name[i]);
                if (c < 0x80) {
                    dp += 7.8f;
                    ++i;
                } else if ((c & 0xE0) == 0xC0) {
                    dp += 9.5f;
                    i += 2;
                } else if ((c & 0xF0) == 0xE0) {
                    dp += 13.8f;
                    i += 3;
                } else {
                    dp += 14.0f;
                    i += 4;
                }
            }
            return (std::max)(dp, 18.0f);
        };

        struct ScreenBox {
            size_t idx = 0;
            float x0 = 0.0f;
            float x1 = 0.0f;
            float y0 = 0.0f;
            float y1 = 0.0f;
            int bucketY = 0;
            int playerIndex = 0;
            float shiftY = 0.0f;
        };

        std::vector<ScreenBox> boxes;
        boxes.reserve(squad3D_.size());
        const float bucketSize = (std::max)(8.0f, 10.0f * dpi);

        for (size_t i = 0; i < squad3D_.size(); ++i) {
            const auto& m = squad3D_[i];
            const bool showDist = (!m.isRogue) &&
                                  ((distMode == 1) || (distMode == 0 && m.behindWall)) &&
                                  m.distMeters < 500.0f;
            const float nameDp = estimateNameDp(m.name);
            const float extraDp = (m.isRogue ? 46.0f : (showDm ? 15.0f : 0.0f)) + (showDist ? 36.0f : 0.0f);

            ScreenBox b{};
            b.idx = i;
            b.playerIndex = m.playerIndex;
            b.bucketY = static_cast<int>(std::floor(m.screenY / bucketSize));

            if (m.compactPill) {
                float w = std::clamp(nameDp + extraDp + 18.0f, 64.0f, 250.0f) * userScale * dpi;
                float h = 23.0f * userScale * dpi;
                b.x0 = m.screenX - w * 0.5f;
                b.x1 = m.screenX + w * 0.5f;
                b.y0 = m.screenY - h * 0.5f;
                b.y1 = m.screenY + h * 0.5f;
            } else {
                float barW = (m.isRogue ? 82.0f : 78.0f) * m.screenScale * userScale * dpi;
                float nameW = (nameDp + extraDp + 6.0f) * userScale * dpi;
                float leftX = m.screenX - barW * 0.5f;
                float rightX = leftX + (std::max)(barW, nameW);
                float topH = (m.isRogue ? (22.0f + 11.5f * m.screenScale) : 22.0f) * userScale * dpi;
                float botH = 11.5f * userScale * dpi;
                b.x0 = leftX - 5.0f * dpi;
                b.x1 = rightX + 4.0f * dpi;
                b.y0 = m.screenY - topH;
                b.y1 = m.screenY + botH;
            }
            boxes.push_back(b);
        }

        // Strict weak ordering: bottom-most stays anchored near its head; ties broken stably by playerIndex
        std::sort(boxes.begin(), boxes.end(), [](const ScreenBox& a, const ScreenBox& b) {
            if (a.bucketY != b.bucketY) return a.bucketY > b.bucketY;
            return a.playerIndex < b.playerIndex;
        });

        const float padX = 6.0f * dpi;
        const float padY = 4.5f * dpi;
        const float minTopY = 10.0f * dpi;
        std::vector<ScreenBox> placed;
        placed.reserve(boxes.size());

        for (auto& b : boxes) {
            for (int iter = 0; iter < 24; ++iter) {
                bool collided = false;
                for (const auto& p : placed) {
                    const bool overlapX = (b.x0 - padX < p.x1) && (b.x1 + padX > p.x0);
                    const bool overlapY = (b.y0 < p.y1 + padY) && (b.y1 > p.y0 - padY);
                    if (overlapX && overlapY) {
                        float delta = (p.y0 - padY) - b.y1;
                        if (delta < 0.0f) {
                            b.shiftY += delta;
                            b.y0 += delta;
                            b.y1 += delta;
                            collided = true;
                        }
                    }
                }
                if (!collided) break;
            }
            if (b.y0 < minTopY) {
                float clampDelta = minTopY - b.y0;
                b.shiftY += clampDelta;
                b.y0 += clampDelta;
                b.y1 += clampDelta;
            }
            placed.push_back(b);

            auto& m = squad3D_[b.idx];
            if (m.playerIndex >= 1 && m.playerIndex <= 32) {
                if (!tm3dWasShown_[m.playerIndex]) {
                    tm3dStackOffY_[m.playerIndex] = b.shiftY;
                } else {
                    float smooth = 1.0f - std::exp(-18.0f * lastUpdateDt_);
                    tm3dStackOffY_[m.playerIndex] += (b.shiftY - tm3dStackOffY_[m.playerIndex]) * smooth;
                    if (std::fabs(tm3dStackOffY_[m.playerIndex] - b.shiftY) < 0.35f) {
                        tm3dStackOffY_[m.playerIndex] = b.shiftY;
                    }
                }
                m.stackOffsetY = tm3dStackOffY_[m.playerIndex];
                m.screenY += m.stackOffsetY;
            }
        }
    } else {
        float decay = 1.0f - std::exp(-18.0f * lastUpdateDt_);
        for (auto& m : squad3D_) {
            if (m.playerIndex >= 1 && m.playerIndex <= 32) {
                tm3dStackOffY_[m.playerIndex] *= (1.0f - decay);
                if (std::fabs(tm3dStackOffY_[m.playerIndex]) < 0.35f) {
                    tm3dStackOffY_[m.playerIndex] = 0.0f;
                }
                m.stackOffsetY = tm3dStackOffY_[m.playerIndex];
                m.screenY += m.stackOffsetY;
            }
        }
    }

    for (int i = 1; i <= 32; ++i) {
        if (!shownThisFrame[i]) {
            tm3dWasShown_[i] = false;
            tm3dStackOffY_[i] = 0.0f;
        } else {
            tm3dWasShown_[i] = true;
        }
    }
}

std::vector<NearbyAllyInfo> WorldTracker::FindNearestAliveTeammates(int maxCount) const {
    std::vector<NearbyAllyInfo> out;
    if (maxCount <= 0) return out;

    const auto& hud = GetHudState();
    const cl_entity_t* localEnt = g_engfuncs.GetLocalPlayer ? g_engfuncs.GetLocalPlayer() : nullptr;
    const int localIdx = localEnt ? localEnt->index : 0;

    out.reserve(8);
    for (int i = 1; i <= 32; ++i) {
        if (i == localIdx) continue;
        const auto& sc = scoreSlots_[i];
        if (!sc.valid || sc.health <= 0 || sc.hpHidden) continue;
        if (pvpHostiles_[i].isHostile) continue;
        if (!livePoses_[i].valid) continue;

        hud_player_info_t hpi{};
        if (g_engfuncs.pfnGetPlayerInfo) g_engfuncs.pfnGetPlayerInfo(i, &hpi);
        if (!hpi.name || !hpi.name[0] || hpi.spectator) continue;

        const float dx = livePoses_[i].origin[0] - hud.viewOrg[0];
        const float dy = livePoses_[i].origin[1] - hud.viewOrg[1];
        const float dz = livePoses_[i].origin[2] - hud.viewOrg[2];
        const float dU = std::sqrt(dx * dx + dy * dy + dz * dz);

        NearbyAllyInfo info{};
        info.playerIndex = i;
        info.name = hpi.name;
        info.distMeters = dU / kUnitsPerMeter;
        out.push_back(std::move(info));
    }

    std::sort(out.begin(), out.end(), [](const NearbyAllyInfo& a, const NearbyAllyInfo& b) {
        return a.distMeters < b.distMeters;
    });
    if (static_cast<int>(out.size()) > maxCount) {
        out.resize(static_cast<size_t>(maxCount));
    }
    return out;
}

bool WorldTracker::FindNearestAliveTeammate(std::string& outName, float& outDistMeters) const {
    auto list = FindNearestAliveTeammates(1);
    if (list.empty()) return false;
    outName = list[0].name;
    outDistMeters = list[0].distMeters;
    return true;
}

bool WorldTracker::GetPlayerVitalsByIndex(int clientIndex, std::string& outName, int& outHp, int& outAp, bool& outDead) const {
    if (clientIndex < 1 || clientIndex > 32) return false;
    hud_player_info_t hpi{};
    if (g_engfuncs.pfnGetPlayerInfo) g_engfuncs.pfnGetPlayerInfo(clientIndex, &hpi);
    if (!hpi.name || !hpi.name[0]) return false;
    outName = hpi.name;
    const auto& sc = scoreSlots_[clientIndex];
    if (sc.valid) {
        outHp = (std::max)(0, sc.health);
        outAp = (std::max)(0, sc.armor);
        outDead = (sc.health <= 0);
    } else {
        outHp = 100;
        outAp = 0;
        outDead = false;
    }
    return true;
}

} // namespace sdiv
