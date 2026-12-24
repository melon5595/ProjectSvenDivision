#pragma once

#include "data/hud_state.h"

namespace sdiv {

HudState& GetHudState();

void InstallUserMsgHooks();
void PromoteUserMsgHooksIfNeeded();
void ResetUserMsgState();
void SyncEccoCreditsVisibility();

} // namespace sdiv
