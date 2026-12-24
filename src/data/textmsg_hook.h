#pragma once

#include <string>

namespace sdiv {

struct RawHudTextMessage {
    int channel = 0;         // 1..4 server plugin/engine, 5..8 map game_text (SC 5.26+)
    bool isNetMessage = false;
    std::string rawKey;      // "__NETMESSAGE__5" or titles.txt key
    std::string text;        // UTF-8 message body
    float x = -1.0f;
    float y = -1.0f;
    int effect = 0;
    int r = 255, g = 255, b = 255;
    float fadeIn = 0.2f;
    float fadeOut = 0.5f;
    float holdTime = 4.0f;
    double receivedAt = 0.0;
};

void InstallTextMsgHooks();
void PromoteTextMsgHooksIfNeeded();
void ResetTextMsgState();
void ResetTextMsgStateForInitHud();

// Entry point for both live intercepted HudText and debug test commands
bool DispatchHudTextMessage(const RawHudTextMessage& msg);

} // namespace sdiv
