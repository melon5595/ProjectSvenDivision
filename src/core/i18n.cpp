#include "core/i18n.h"
#include "core/cvars.h"
#include "core/plugin.h"

#include <Windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>

namespace sdiv {

namespace {

std::unordered_map<std::string, std::string> g_zhMap;
std::unordered_map<std::string, std::string> g_enMap;
bool g_systemIsChinese = true;
bool g_i18nLoaded = false;

std::string TrimStr(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

std::string UnescapeVal(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            char nxt = raw[i + 1];
            if (nxt == 'n') { out.push_back('\n'); ++i; continue; }
            if (nxt == 't') { out.push_back('\t'); ++i; continue; }
            if (nxt == '\\') { out.push_back('\\'); ++i; continue; }
        }
        out.push_back(raw[i]);
    }
    return out;
}

bool LoadLangFile(const std::filesystem::path& path, std::unordered_map<std::string, std::string>& dst) {
    dst.clear();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || !std::filesystem::is_regular_file(path, ec)) {
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;

    std::string line;
    bool firstLine = true;
    while (std::getline(ifs, line)) {
        if (firstLine) {
            firstLine = false;
            // Strip UTF-8 BOM if present
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        std::string trimmed = TrimStr(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';' || trimmed[0] == '[') {
            continue;
        }
        size_t eq = trimmed.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = TrimStr(trimmed.substr(0, eq));
        // Preserve leading/trailing spaces inside value only when intentionally quoted, otherwise trim edges
        std::string val = trimmed.substr(eq + 1);
        while (!val.empty() && (val.back() == '\r' || val.back() == '\n')) val.pop_back();
        if (!val.empty() && val.front() == ' ') {
            // Trim single space around '=' like "key = value"
            size_t p = 0;
            while (p < val.size() && (val[p] == ' ' || val[p] == '\t')) ++p;
            val.erase(0, p);
        }
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
            val = val.substr(1, val.size() - 2);
        }
        if (!key.empty()) {
            dst[key] = UnescapeVal(val);
        }
    }
    return true;
}

} // namespace

void InitI18n() {
    LANGID langId = GetUserDefaultUILanguage();
    g_systemIsChinese = (PRIMARYLANGID(langId) == LANG_CHINESE);
    ReloadI18n();
}

void ReloadI18n() {
    namespace fs = std::filesystem;
    fs::path langDir = fs::path(GetAssetRootDir()) / "lang";
    bool zhOk = LoadLangFile(langDir / "zh_CN.ini", g_zhMap);
    bool enOk = LoadLangFile(langDir / "en_US.ini", g_enMap);
    g_i18nLoaded = true;
    Log("i18n loaded (sysZh=%d): zh_CN=%zu entries (%s), en_US=%zu entries (%s)\n",
        g_systemIsChinese ? 1 : 0,
        g_zhMap.size(), zhOk ? "ok" : "missing",
        g_enMap.size(), enOk ? "ok" : "missing");
}

bool IsChineseLang() {
    if (!g_i18nLoaded) {
        InitI18n();
    }
    const int mode = GetLangMode();
    if (mode == 1) return true;
    if (mode == 2) return false;
    return g_systemIsChinese;
}

const char* Tr(const char* key, const char* fallbackZh) {
    if (!g_i18nLoaded) {
        InitI18n();
    }
    if (key && key[0]) {
        const auto& activeMap = IsChineseLang() ? g_zhMap : g_enMap;
        auto it = activeMap.find(key);
        if (it != activeMap.end()) {
            return it->second.c_str();
        }
        // Fallback to zh_CN map if active is en_US and key missing, or vice-versa
        const auto& otherMap = IsChineseLang() ? g_enMap : g_zhMap;
        auto it2 = otherMap.find(key);
        if (it2 != otherMap.end()) {
            return it2->second.c_str();
        }
    }
    return fallbackZh ? fallbackZh : (key ? key : "");
}

std::string TrStr(const char* key, const char* fallbackZh) {
    return std::string(Tr(key, fallbackZh));
}

} // namespace sdiv
