#pragma once

namespace sdiv {

void ResetWeaponTracker();
void NotifyClipChanged(int weaponId, int oldClip, int newClip);
void NotifyPredictionReload(bool inReload);
void NotifyServerWeaponMeta(int maxClip, float reloadDurationSec);
void NotifyServerReload(float durationSec, int maxClip, bool isShell);
void UpdateWeaponTracker();

} // namespace sdiv
