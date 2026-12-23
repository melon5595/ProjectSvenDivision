#pragma once

#include <string>

namespace sdiv {

// Lightweight external-file + fallback bilingual i18n engine (zh_CN / en_US).
// Loads UTF-8 key=value language packs from svencoop/svendivision/lang/{zh_CN,en_US}.ini.
// Hot-switches in 0ms whenever sdiv_lang (0=Auto, 1=zh_CN, 2=en_US) changes!
void InitI18n();
void ReloadI18n();

// True when active UI language is Simplified Chinese, false when English.
bool IsChineseLang();

// Lookup localized UTF-8 string by key; falls back to fallbackZh if key or lang file is absent.
const char* Tr(const char* key, const char* fallbackZh);
std::string TrStr(const char* key, const char* fallbackZh);

// Inline convenience helper when external key is not needed (rare dynamic cases).
inline const char* Bi(const char* zh, const char* en) {
    return IsChineseLang() ? zh : en;
}

} // namespace sdiv
