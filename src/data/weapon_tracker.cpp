#include "data/weapon_tracker.h"
#include "core/cvars.h"
#include "core/plugin.h"
#include "data/usermsg_hook.h"

#include <com_model.h>
#include <studio.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>

namespace sdiv {

namespace {

constexpr int32_t kStudioMagic = 0x54534449; // "IDST"

int g_lastWeaponId = -1;
int g_lastSequence = -1;
double g_reloadStartTime = 0.0;
float g_reloadDuration = 1.6f;
bool g_reloadFromSeq = false;
bool g_reloadFromServer = false;
bool g_reloadIsShell = false;
bool g_predInReload = false;

// Cached per-weapon server metadata from NullplayWeapon (SDIV|WPN / SDIV|RLD)
float g_serverWeaponReloadSec = 0.0f;
int g_serverWeaponMaxClip = 0;

bool ContainsCaseInsensitive(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) return false;
    std::string h(haystack);
    std::string n(needle);
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

bool IsReloadSequenceName(const char* label) {
    if (!label || !*label) return false;
    if (ContainsCaseInsensitive(label, "idle") ||
        ContainsCaseInsensitive(label, "holster") ||
        ContainsCaseInsensitive(label, "draw") ||
        ContainsCaseInsensitive(label, "deploy")) {
        return false;
    }
    return ContainsCaseInsensitive(label, "reload") ||
           ContainsCaseInsensitive(label, "insert") ||
           ContainsCaseInsensitive(label, "refill") ||
           ContainsCaseInsensitive(label, "chamber");
}

bool QueryViewmodelSequenceInfo(int& outSeq, float& outDuration, bool& outIsReload) {
    outSeq = -1;
    outDuration = 0.0f;
    outIsReload = false;

    if (!g_engfuncs.GetViewModel) return false;
    cl_entity_t* vm = g_engfuncs.GetViewModel();
    if (!vm || !vm->model || vm->model->type != mod_studio) return false;

    auto* hdr = static_cast<const studiohdr_t*>(vm->model->cache.data);
    if (!hdr || hdr->id != kStudioMagic || hdr->numseq <= 0 || hdr->seqindex <= 0) {
        return false;
    }

    int seq = vm->curstate.sequence;
    if (seq < 0 || seq >= hdr->numseq) {
        return false;
    }

    const auto* base = reinterpret_cast<const uint8_t*>(hdr);
    const auto* seqs = reinterpret_cast<const mstudioseqdesc_t*>(base + hdr->seqindex);
    const mstudioseqdesc_t& desc = seqs[seq];

    outSeq = seq;
    outIsReload = IsReloadSequenceName(desc.label);
    if (desc.fps > 1.0f && desc.numframes > 1) {
        outDuration = std::clamp(static_cast<float>(desc.numframes) / desc.fps, 0.35f, 8.0f);
    } else {
        outDuration = 1.6f;
    }
    return true;
}

} // namespace

void ResetWeaponTracker() {
    g_lastWeaponId = -1;
    g_lastSequence = -1;
    g_reloadStartTime = 0.0;
    g_reloadDuration = 1.6f;
    g_reloadFromSeq = false;
    g_reloadFromServer = false;
    g_reloadIsShell = false;
    g_predInReload = false;
    g_serverWeaponReloadSec = 0.0f;
    g_serverWeaponMaxClip = 0;
}

void NotifyServerWeaponMeta(int maxClip, float reloadDurationSec) {
    auto& state = GetHudState();
    if (maxClip > 0) {
        g_serverWeaponMaxClip = maxClip;
        state.maxClip = maxClip;
    }
    if (reloadDurationSec > 0.05f && reloadDurationSec < 15.0f) {
        g_serverWeaponReloadSec = reloadDurationSec;
    }
    DebugLog("Server weapon meta: maxClip=%d reload=%.3fs\n", maxClip, reloadDurationSec);
}

void NotifyServerReload(float durationSec, int maxClip, bool isShell) {
    auto& state = GetHudState();
    if (maxClip > 0) {
        g_serverWeaponMaxClip = maxClip;
        state.maxClip = maxClip;
    }

    if (durationSec <= 0.0f) {
        g_reloadFromServer = false;
        g_reloadFromSeq = false;
        g_reloadIsShell = false;
        state.isReloading = false;
        state.reloadProgress = 0.0f;
        return;
    }

    g_reloadFromServer = true;
    g_reloadFromSeq = false;
    g_reloadIsShell = isShell;
    g_reloadStartTime = state.elapsedTime;
    g_reloadDuration = std::clamp(durationSec, 0.12f, 12.0f);
    state.isReloading = true;
    state.reloadProgress = 0.0f;
    DebugLog("Server reload sync: dur=%.3fs maxClip=%d shell=%d\n",
             g_reloadDuration, maxClip, isShell ? 1 : 0);
}

void NotifyClipChanged(int weaponId, int oldClip, int newClip) {
    auto& state = GetHudState();
    if (weaponId != g_lastWeaponId) {
        g_lastWeaponId = weaponId;
        g_lastSequence = -1;
        g_reloadFromSeq = false;
        g_reloadFromServer = false;
        g_reloadIsShell = false;
        g_predInReload = false;
        g_serverWeaponReloadSec = 0.0f;
        g_serverWeaponMaxClip = 0;
        state.isReloading = false;
        state.reloadProgress = 0.0f;
        return;
    }

    if (g_serverWeaponMaxClip > 0 && state.maxClip < g_serverWeaponMaxClip) {
        state.maxClip = g_serverWeaponMaxClip;
    }

    if (oldClip >= 0 && newClip >= 0) {
        if (newClip < oldClip) {
            state.fireKick = (std::min)(1.0f, state.fireKick + 0.65f);
            if (state.isReloading) {
                state.isReloading = false;
                state.reloadProgress = 0.0f;
                g_reloadFromSeq = false;
                g_reloadFromServer = false;
                g_reloadIsShell = false;
            }
        } else if (newClip > oldClip) {
            state.reloadFinishFlash = 1.0f;
            if (state.maxClip <= 0 || newClip >= state.maxClip) {
                state.isReloading = false;
                state.reloadProgress = 0.0f;
                g_reloadFromSeq = false;
                g_reloadFromServer = false;
                g_reloadIsShell = false;
            } else if (state.isReloading && !g_reloadFromServer) {
                g_reloadStartTime = state.elapsedTime;
            }
        }
    }
}

void NotifyPredictionReload(bool inReload) {
    auto& state = GetHudState();
    if (g_reloadFromServer) {
        g_predInReload = inReload;
        return;
    }
    if (inReload && !g_predInReload && !state.isReloading) {
        state.isReloading = true;
        g_reloadStartTime = state.elapsedTime;
        g_reloadDuration = (g_serverWeaponReloadSec > 0.1f) ? g_serverWeaponReloadSec : 1.6f;
        g_reloadFromSeq = false;
    } else if (!inReload && g_predInReload && !g_reloadFromSeq && state.isReloading) {
        state.isReloading = false;
        state.reloadProgress = 0.0f;
    }
    g_predInReload = inReload;
}

void UpdateWeaponTracker() {
    auto& state = GetHudState();
    const float dt = std::clamp(state.deltaTime, 0.001f, 0.1f);

    if (state.fireKick > 0.0f) {
        state.fireKick = (std::max)(0.0f, state.fireKick - dt * 5.5f);
    }
    if (state.reloadFinishFlash > 0.0f) {
        state.reloadFinishFlash = (std::max)(0.0f, state.reloadFinishFlash - dt * 3.0f);
    }

    for (auto& hit : state.damageHits) {
        if (hit.active) {
            float age = static_cast<float>(state.elapsedTime) - hit.startTime;
            if (age < 0.0f || age >= hit.duration) {
                hit.active = false;
            }
        }
    }

    // Viewmodel sequence fallback (skipped while authoritative server reload timer is driving the arc)
    int seq = -1;
    float seqDuration = 0.0f;
    bool seqIsReload = false;
    if (QueryViewmodelSequenceInfo(seq, seqDuration, seqIsReload)) {
        if (seq != g_lastSequence) {
            g_lastSequence = seq;
            if (!g_reloadFromServer) {
                if (seqIsReload) {
                    state.isReloading = true;
                    g_reloadFromSeq = true;
                    g_reloadStartTime = state.elapsedTime;
                    g_reloadDuration = (g_serverWeaponReloadSec > 0.1f) ? g_serverWeaponReloadSec : seqDuration;
                    DebugLog("Detected viewmodel reload seq=%d duration=%.2fs\n", seq, g_reloadDuration);
                } else if (g_reloadFromSeq) {
                    g_reloadFromSeq = false;
                    if (!g_predInReload) {
                        state.isReloading = false;
                        state.reloadProgress = 0.0f;
                    }
                }
            }
        }
    }

    if (state.isReloading) {
        float elapsed = static_cast<float>(state.elapsedTime - g_reloadStartTime);
        if (elapsed < 0.0f) elapsed = 0.0f;
        float progress = (g_reloadDuration > 0.05f) ? (elapsed / g_reloadDuration) : 1.0f;
        state.reloadProgress = std::clamp(progress, 0.0f, 1.0f);

        if (g_reloadFromServer && elapsed >= g_reloadDuration) {
            // Authoritative server reload finished cleanly
            state.reloadFinishFlash = 1.0f;
            state.isReloading = false;
            state.reloadProgress = 0.0f;
            g_reloadFromServer = false;
            g_reloadIsShell = false;
        } else if (elapsed > g_reloadDuration + 0.6f) {
            state.isReloading = false;
            state.reloadProgress = 0.0f;
            g_reloadFromSeq = false;
            g_reloadFromServer = false;
            g_reloadIsShell = false;
        }
    }
}

} // namespace sdiv
