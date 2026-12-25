#include "adapters/system_ui_router.h"
#include "core/cvars.h"
#include "core/i18n.h"
#include "core/plugin.h"
#include "data/scoreboard_tracker.h"
#include "data/world_tracker.h"
#include "render/config_menu.h"

#include <cl_entity.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sdiv {

namespace {

std::string TrimCopy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

void PushSpan(std::vector<TextMenuSpan>& dst, char color, const std::string& txt) {
    if (txt.empty()) return;
    if (!dst.empty() && dst.back().color == color) {
        dst.back().text += txt;
    } else {
        dst.push_back(TextMenuSpan{color, txt});
    }
}

void ParseColoredSpans(const std::string& line, char& activeColor,
                       std::vector<TextMenuSpan>& leftOut,
                       std::vector<TextMenuSpan>& rightOut) {
    bool onRight = false;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            char code = line[i + 1];
            if (code == 'r' || code == 'y' || code == 'w' || code == 'd') {
                PushSpan(onRight ? rightOut : leftOut, activeColor, cur);
                cur.clear();
                activeColor = code;
                ++i;
                continue;
            }
            if (code == 'R') {
                PushSpan(onRight ? rightOut : leftOut, activeColor, cur);
                cur.clear();
                onRight = true;
                ++i;
                continue;
            }
        }
        cur.push_back(line[i]);
    }
    PushSpan(onRight ? rightOut : leftOut, activeColor, cur);
}

// Strip leading menu color tags (\r \y \w \d) to detect leading digit hotkey ("1. Foo" / "0. Exit")
int DetectMenuSlotPrefix(const std::string& rawLine, size_t& outBodyOffset) {
    size_t i = 0;
    while (i < rawLine.size()) {
        if (rawLine[i] == ' ' || rawLine[i] == '\t') {
            ++i;
            continue;
        }
        if (rawLine[i] == '\\' && i + 1 < rawLine.size()) {
            char c = rawLine[i + 1];
            if (c == 'r' || c == 'y' || c == 'w' || c == 'd') {
                i += 2;
                continue;
            }
        }
        break;
    }

    if (i + 1 < rawLine.size() && std::isdigit(static_cast<unsigned char>(rawLine[i]))) {
        char d = rawLine[i];
        char sep = rawLine[i + 1];
        if (sep == '.' || sep == ')' || sep == ':') {
            size_t body = i + 2;
            while (body < rawLine.size() && (rawLine[body] == ' ' || rawLine[body] == '\t')) {
                ++body;
            }
            outBodyOffset = body;
            return (d == '0') ? 10 : (d - '0');
        }
    }
    return 0;
}

} // namespace

SystemUiRouter& SystemUiRouter::Instance() {
    static SystemUiRouter instance;
    return instance;
}

void SystemUiRouter::Reset() {
    notifies_.clear();
    center_ = CenterPrintState{};
    targetInfo_ = TargetInfoState{};
    lastTargetPeakKey_.clear();
    lastTargetPeakHp_ = 0;
    lastTargetPeakAp_ = 0;
    menu_ = TextMenuState{};
    vote_ = VoteState{};
    lastLocalDeath_ = LocalDeathInfo{};
    waitingForMore_ = false;
    pendingMenuRaw_.clear();
}

void SystemUiRouter::AddNotify(const std::string& text, double now) {
    std::istringstream iss(text);
    std::string rawLine;
    while (std::getline(iss, rawLine)) {
        std::string clean = TrimCopy(rawLine);
        if (clean.empty()) continue;

        // Deduplicate rapid identical spam by bumping counter
        if (!notifies_.empty() && notifies_.back().text == clean &&
            (now - notifies_.back().bornAt) < 2.0) {
            notifies_.back().repeatCount++;
            notifies_.back().expireAt = now + 5.8;
            continue;
        }

        NotifyEntry e{};
        e.text = std::move(clean);
        e.repeatCount = 1;
        e.bornAt = now;
        e.expireAt = now + 5.8;
        e.alpha = 0.01f;
        e.slideX = -22.0f;
        notifies_.push_back(std::move(e));
        while (notifies_.size() > 6) {
            notifies_.erase(notifies_.begin());
        }
    }

    // 4. VoteMenu / EndVote smooth slide-in / confirm-hold / slide-out
    if (vote_.visible) {
        if (vote_.closeAt < -2.5) {
            vote_.castAt = now;
            vote_.closeAt = now + 0.40; // 0.22s confirm flash + 0.18s slide-out
        } else if (vote_.closeAt < -1.5) {
            vote_.closeAt = now + 0.18;
        }
        if (vote_.displayed && vote_.expireAt >= 0.0 && now >= vote_.expireAt) {
            StartVoteClose(now);
        }
        if (vote_.displayed) {
            float age = static_cast<float>(now - vote_.bornAt);
            float inE = EaseOutCubic(age / 0.18f);
            vote_.alpha = inE;
            vote_.slideX = -(1.0f - inE) * 26.0f;
        } else {
            if (vote_.closeAt >= 0.0 && now >= vote_.closeAt) {
                vote_.visible = false;
                vote_.alpha = 0.0f;
                vote_.castChoice = 0;
                vote_.prompt.clear();
            } else {
                float rem = static_cast<float>(vote_.closeAt - now);
                if (vote_.castChoice != 0 && rem > 0.18f) {
                    // Hold steady during 0.22s voted button confirmation flash
                    vote_.alpha = 1.0f;
                    vote_.slideX = 0.0f;
                } else {
                    float outE = std::clamp(rem / 0.18f, 0.0f, 1.0f);
                    vote_.alpha = outE;
                    vote_.slideX = -(1.0f - outE) * 22.0f;
                }
            }
        }
    }
}

void SystemUiRouter::SetCenterPrint(const std::string& text, double now, float duration) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string rawLine;
    while (std::getline(iss, rawLine)) {
        std::string clean = TrimCopy(rawLine);
        if (!clean.empty()) {
            lines.push_back(std::move(clean));
            if (lines.size() >= 8) break;
        }
    }
    if (lines.empty()) {
        return;
    }

    if (!center_.active) {
        center_.bornAt = now;
    }
    center_.active = true;
    center_.lines = std::move(lines);
    center_.expireAt = now + static_cast<double>(std::clamp(duration, 1.5f, 10.0f));
}

void SystemUiRouter::SetTargetInfo(const std::string& text, int r, int g, int b, float holdTime, double now) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string rawLine;
    while (std::getline(iss, rawLine)) {
        std::string clean = TrimCopy(rawLine);
        if (!clean.empty()) {
            lines.push_back(std::move(clean));
            if (lines.size() >= 8) break;
        }
    }
    if (lines.empty()) {
        return;
    }

    auto extractNumberAfter = [](const std::string& line, const char* key, int& outVal, int& outMax, bool& outInv) -> bool {
        size_t pos = line.find(key);
        if (pos == std::string::npos) return false;
        size_t p = pos + std::strlen(key);
        while (p < line.size() && (line[p] == ':' || line[p] == ' ' || line[p] == '\t' ||
                                   static_cast<unsigned char>(line[p]) == 0xEF)) {
            if (static_cast<unsigned char>(line[p]) == 0xEF && p + 2 < line.size() &&
                static_cast<unsigned char>(line[p + 1]) == 0xBC &&
                static_cast<unsigned char>(line[p + 2]) == 0x9A) {
                p += 3; // UTF-8 fullwidth colon '：'
            } else if (line[p] == ':' || line[p] == ' ' || line[p] == '\t') {
                ++p;
            } else {
                break;
            }
        }
        if (p >= line.size()) return false;
        if (line.compare(p, 10, "Invincible") == 0 || line.compare(p, 6, "\xE6\x97\xA0\xE6\x95\x8C") == 0) {
            outInv = true;
            outVal = 100;
            return true;
        }
        if (!std::isdigit(static_cast<unsigned char>(line[p])) && line[p] != '-') {
            return false;
        }
        char* endPtr = nullptr;
        long v = std::strtol(line.c_str() + p, &endPtr, 10);
        outVal = (std::max)(0, static_cast<int>(v));
        outMax = 0;
        if (endPtr && *endPtr == '/') {
            long mv = std::strtol(endPtr + 1, nullptr, 10);
            if (mv > 0) outMax = static_cast<int>(mv);
        }
        return true;
    };

    TargetKind kind = TargetKind::Unknown;
    std::string displayName = lines[0];
    std::string roleTag;

    auto stripPrefix = [&](const char* prefix, TargetKind k, const char* tag) -> bool {
        size_t plen = std::strlen(prefix);
        if (displayName.size() >= plen && displayName.compare(0, plen, prefix) == 0) {
            kind = k;
            roleTag = tag;
            displayName = TrimCopy(displayName.substr(plen));
            return true;
        }
        return false;
    };

    if (!stripPrefix("Enemy:", TargetKind::Enemy, "ENEMY") &&
        !stripPrefix("\xE6\x95\x8C\xE4\xBA\xBA:", TargetKind::Enemy, "ENEMY") &&
        !stripPrefix("Player:", TargetKind::Player, "AGENT") &&
        !stripPrefix("IMPOSTER:", TargetKind::Player, "AGENT") &&
        !stripPrefix("\xE7\x8E\xA9\xE5\xAE\xB6:", TargetKind::Player, "AGENT") &&
        !stripPrefix("Friend:", TargetKind::Ally, "ALLY") &&
        !stripPrefix("Ally:", TargetKind::Ally, "ALLY") &&
        !stripPrefix("\xE5\x8F\x8B\xE5\x86\x9B:", TargetKind::Ally, "ALLY") &&
        !stripPrefix("\xE9\x98\x9F\xE5\x8F\x8B:", TargetKind::Ally, "AGENT") &&
        !stripPrefix("Neutral:", TargetKind::Neutral, "NEUTRAL")) {
        // Check Breakable / Pushable / Structural target (both native engine & Nullplay BreakablesHudInfo)
        bool looksBreakable = (displayName.find("Breakable") != std::string::npos) ||
                              (displayName.find("Pushable") != std::string::npos) ||
                              (displayName.find("\xE5\x8F\xAF\xE7\xA0\xB4\xE5\x9D\x8F") != std::string::npos) ||
                              (displayName.find("\xE5\x8F\xAF\xE6\x8E\xA8\xE7\x89\xA9") != std::string::npos);
        for (size_t i = 1; i < lines.size() && !looksBreakable; ++i) {
            if (lines[i].find("Strength:") != std::string::npos ||
                lines[i].find("\xE8\x80\x90\xE4\xB9\x85") != std::string::npos) {
                looksBreakable = true;
            }
        }
        if (looksBreakable) {
            kind = TargetKind::Breakable;
            roleTag = "STRUCT";
            if (displayName == "Breakable") {
                displayName = TrStr("tgt.role.breakable", "\xE5\x8F\xAF\xE7\xA0\xB4\xE5\x9D\x8F\xE7\x89\xA9"); // "可破坏物"
            }
        } else if (r > 150 && g < 90 && b < 90) {
            kind = TargetKind::Enemy;
            roleTag = "ENEMY";
        } else if (g > 140 && r < 110) {
            kind = TargetKind::Ally;
            roleTag = "ALLY";
        } else {
            kind = TargetKind::Neutral;
            roleTag = "TARGET";
        }
    }

    if (displayName.empty()) {
        displayName = lines[0];
    }

    bool hasHp = false;
    bool isInv = false;
    int hp = 0;
    int parsedMaxHp = 0;
    bool hasAp = false;
    int ap = 0;
    int parsedMaxAp = 0;
    std::string extraMeta;
    std::vector<std::string> parsedTags;

    for (const auto& ln : lines) {
        int val = 0, mx = 0;
        bool inv = false;
        if (!hasHp && (extractNumberAfter(ln, "Health", val, mx, inv) ||
                       extractNumberAfter(ln, "Strength", val, mx, inv) ||
                       extractNumberAfter(ln, "\xE8\x80\x90\xE4\xB9\x85", val, mx, inv) ||
                       extractNumberAfter(ln, "\xE8\xA1\x80\xE9\x87\x8F", val, mx, inv) ||
                       extractNumberAfter(ln, "\xE7\x94\x9F\xE5\x91\xBD", val, mx, inv))) {
            hasHp = true;
            isInv = inv;
            hp = val;
            if (mx > 0) parsedMaxHp = mx;
        }
        if (!hasAp && (extractNumberAfter(ln, "Armor", val, mx, inv) ||
                       extractNumberAfter(ln, "\xE6\x8A\xA4\xE7\x94\xB2", val, mx, inv))) {
            hasAp = true;
            ap = val;
            if (mx > 0) parsedMaxAp = mx;
        }
        // Extract ALL bracketed trait tags like [撬钳即碎], [免疫], [伤害免疫], [显示HUD], [仅爆炸], [不可破坏], etc.
        // Bug #7: Filter out third-party ASCII HP/progress bars like [___________] or [|||||>_____]
        auto isValidTraitTag = [](const std::string& s) -> bool {
            if (s.empty() || s.size() > 36) return false;
            int meaningfulChars = 0;
            int barSymbolChars = 0;
            size_t i = 0;
            while (i < s.size()) {
                unsigned char c = static_cast<unsigned char>(s[i]);
                if (c < 0x80) {
                    if (std::isalnum(c)) {
                        ++meaningfulChars;
                    } else if (c == '_' || c == '-' || c == '=' || c == '|' || c == '>' || c == '<' ||
                               c == '#' || c == '*' || c == '.' || c == ':' || c == '/' || c == '~') {
                        ++barSymbolChars;
                    }
                    ++i;
                } else {
                    // Decode UTF-8 codepoint to reject Unicode box/block drawing bars (U+2500..U+259F)
                    uint32_t cp = 0;
                    size_t step = 1;
                    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
                        cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
                        step = 2;
                    } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
                        cp = ((c & 0x0Fu) << 12) |
                             ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                             (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
                        step = 3;
                    } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
                        cp = ((c & 0x07u) << 18) |
                             ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                             ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                             (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
                        step = 4;
                    }
                    if (cp >= 0x2500u && cp <= 0x259Fu) {
                        ++barSymbolChars;
                    } else if (cp >= 0x80u) {
                        ++meaningfulChars;
                    }
                    i += step;
                }
            }
            if (meaningfulChars <= 0) return false;
            if (barSymbolChars >= 4 && barSymbolChars > meaningfulChars * 2) return false;
            return true;
        };
        size_t pos = 0;
        while ((pos = ln.find('[', pos)) != std::string::npos) {
            size_t end = ln.find(']', pos + 1);
            if (end == std::string::npos) break;
            std::string inner = TrimCopy(ln.substr(pos + 1, end - pos - 1));
            if (isValidTraitTag(inner) && parsedTags.size() < 8) {
                if (inner == "\xE4\xB8\x8D\xE5\x8F\xAF\xE7\xA0\xB4\xE5\x9D\x8F" ||
                    inner == "Unbreakable") {
                    isInv = true;
                    if (!hasHp) {
                        hasHp = true;
                        hp = 100;
                    }
                }
                if (std::find(parsedTags.begin(), parsedTags.end(), inner) == parsedTags.end()) {
                    parsedTags.push_back(std::move(inner));
                }
            }
            pos = end + 1;
        }
        if (!hasHp && (ln.rfind("Score:", 0) == 0)) {
            extraMeta = ln;
        }
    }

    // Track observed peak HP/AP per target so bar drains smoothly as you shoot Zombies / Breakables!
    std::string peakKey = roleTag + ":" + displayName;
    if (peakKey != lastTargetPeakKey_) {
        lastTargetPeakKey_ = peakKey;
        lastTargetPeakHp_ = (kind == TargetKind::Breakable) ? (std::max)(1, hp) : (std::max)(100, hp);
        lastTargetPeakAp_ = (std::max)(100, ap);
    } else {
        if (hp > lastTargetPeakHp_) lastTargetPeakHp_ = hp;
        if (ap > lastTargetPeakAp_) lastTargetPeakAp_ = ap;
    }

    int maxHp = (parsedMaxHp > 0) ? parsedMaxHp : (std::max)(1, lastTargetPeakHp_);
    int maxAp = (parsedMaxAp > 0) ? parsedMaxAp : (std::max)(100, lastTargetPeakAp_);
    int playerLevel = 0;
    float distMeters = -1.0f;
    if (kind == TargetKind::Player) {
        int wtMaxHp = 100, wtMaxAp = 100;
        if (WorldTracker::Instance().LookupPlayerTargetMeta(displayName, wtMaxHp, wtMaxAp, playerLevel, distMeters)) {
            maxHp = (std::max)(wtMaxHp, hp);
            maxAp = (std::max)(wtMaxAp, ap);
        } else {
            maxHp = (std::max)(GetBaseMaxHealth(), hp);
            maxAp = (std::max)(GetBaseMaxArmor(), ap);
        }
    }

    const bool sameTarget = targetInfo_.active && (targetInfo_.kind == kind) && (targetInfo_.displayName == displayName);
    float nextTrailHp = static_cast<float>(hp);
    if (sameTarget && targetInfo_.hasHealth && hp < targetInfo_.health) {
        nextTrailHp = (std::max)(targetInfo_.trailHealth, static_cast<float>(targetInfo_.health));
    } else if (sameTarget && targetInfo_.hasHealth) {
        nextTrailHp = (std::max)(targetInfo_.trailHealth, static_cast<float>(hp));
    }

    const bool hostile = (kind == TargetKind::Enemy);
    const bool ally = (kind == TargetKind::Player || kind == TargetKind::Ally);
    const bool preserveBreakableTags =
        parsedTags.empty() &&
        kind == TargetKind::Breakable &&
        targetInfo_.active &&
        targetInfo_.kind == TargetKind::Breakable &&
        (now - targetInfo_.tagsUpdatedAt <= 0.85);

    if (!targetInfo_.active) {
        targetInfo_.bornAt = now;
    }
    targetInfo_.active = true;
    targetInfo_.isHostile = hostile;
    targetInfo_.isAlly = ally;
    targetInfo_.kind = kind;
    targetInfo_.displayName = std::move(displayName);
    targetInfo_.roleTag = std::move(roleTag);
    targetInfo_.hasHealth = hasHp;
    targetInfo_.isInvincible = isInv;
    targetInfo_.killed = (hasHp && !isInv && hp <= 0);
    targetInfo_.health = hp;
    targetInfo_.maxHealth = maxHp;
    targetInfo_.trailHealth = nextTrailHp;
    targetInfo_.hasArmor = hasAp;
    targetInfo_.armor = ap;
    targetInfo_.maxArmor = maxAp;
    targetInfo_.distMeters = distMeters;
    targetInfo_.playerLevel = playerLevel;
    targetInfo_.extraMeta = std::move(extraMeta);
    if (!parsedTags.empty()) {
        targetInfo_.tags = std::move(parsedTags);
        targetInfo_.tagsUpdatedAt = now;
    } else if (!preserveBreakableTags) {
        targetInfo_.tags.clear();
    }
    targetInfo_.lines = std::move(lines);
    targetInfo_.lastUpdatedAt = now;
    float dur = std::clamp(holdTime, 0.8f, 3.5f);
    targetInfo_.expireAt = now + static_cast<double>(dur) + 0.25;

    // Feed native 3D Monster HP Bars + Names + Breakable 0ms Shatter Detection
    if (hasHp && !isInv && (kind == TargetKind::Enemy || kind == TargetKind::Ally || kind == TargetKind::Neutral)) {
        WorldTracker::Instance().OnNativeCrosshairTarget(
            targetInfo_.displayName, hostile, ally, hp, maxHp, now);
    } else if (kind == TargetKind::Breakable && hasHp && !isInv && hp > 0) {
        WorldTracker::Instance().OnTargetInfoBreakable(now);
    }
}

void SystemUiRouter::NotifyTargetKilled(const std::string& nameHint, double now) {
    if (!targetInfo_.active || !targetInfo_.hasHealth || targetInfo_.isInvincible) {
        return;
    }
    if (targetInfo_.killed || targetInfo_.health <= 0) {
        return;
    }
    // Never falsely zero a friendly Player card when a nearby monster dies
    if (targetInfo_.kind == TargetKind::Player) {
        return;
    }
    if ((now - targetInfo_.lastUpdatedAt) > 2.0) {
        return;
    }
    if (!nameHint.empty()) {
        auto toLower = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        std::string a = toLower(targetInfo_.displayName);
        std::string b = toLower(nameHint);
        bool nameMatch = (a.find(b) != std::string::npos) || (b.find(a) != std::string::npos);
        // Allow matching by active Enemy/Breakable crosshair target within a short 1.0s window even if model name differs
        bool recentHostile = (targetInfo_.kind == TargetKind::Enemy || targetInfo_.kind == TargetKind::Breakable) &&
                             (now - targetInfo_.lastUpdatedAt <= 1.0);
        if (!nameMatch && !recentHostile) {
            return;
        }
    }

    targetInfo_.trailHealth = (std::max)(targetInfo_.trailHealth, static_cast<float>(targetInfo_.health));
    targetInfo_.health = 0;
    targetInfo_.armor = 0;
    targetInfo_.killed = true;
    targetInfo_.expireAt = (std::min)(targetInfo_.expireAt, now + 0.72);
    if (targetInfo_.expireAt < now + 0.55) {
        targetInfo_.expireAt = now + 0.55;
    }
}

void SystemUiRouter::HandleShowMenu(int validSlots, int displaySec, int bitsRaw,
                                    const std::string& chunk, double now) {
    const int needMore = bitsRaw & 0x7F;
    const bool isASMenu = (bitsRaw & 0x80) != 0;

    if (!waitingForMore_) {
        pendingMenuRaw_.clear();
    }

    if (validSlots == 0) {
        waitingForMore_ = false;
        pendingMenuRaw_.clear();
        StartMenuClose(now);
        return;
    }

    if (pendingMenuRaw_.size() + chunk.size() <= 16384) {
        pendingMenuRaw_ += chunk;
    }

    waitingForMore_ = (needMore != 0);
    if (!waitingForMore_) {
        menu_.isASMenu = isASMenu;
        menu_.validSlots = validSlots;
        menu_.shutoffAt = (displaySec > 0) ? (now + static_cast<double>(displaySec)) : -1.0;
        menu_.closeAt = -1.0;
        if (!menu_.visible) {
            menu_.bornAt = now;
        }
        menu_.displayed = true;
        menu_.visible = true;
        ParseMenuBody(pendingMenuRaw_, validSlots, now);
        pendingMenuRaw_.clear();
    }
}

void SystemUiRouter::ParseMenuBody(const std::string& raw, int validSlots, double /*now*/) {
    menu_.title.clear();
    menu_.subtitle.clear();
    menu_.pageTag.clear();
    menu_.lines.clear();

    auto isPageIndicator = [](const std::string& s, std::string& outClean) -> bool {
        std::string t = TrimCopy(s);
        if (t.size() >= 3 && ((t.front() == '(' && t.back() == ')') || (t.front() == '[' && t.back() == ']'))) {
            t = TrimCopy(t.substr(1, t.size() - 2));
        }
        size_t sl = t.find('/');
        if (sl == std::string::npos || sl == 0 || sl + 1 >= t.size()) return false;
        for (size_t i = 0; i < t.size(); ++i) {
            if (i == sl) continue;
            if (!std::isdigit(static_cast<unsigned char>(t[i]))) return false;
        }
        outClean = t;
        return true;
    };

    std::istringstream iss(raw);
    std::string line;
    char activeColor = 'w';
    bool seenFirstSlot = false;

    while (std::getline(iss, line)) {
        // Strip trailing \r
        if (!line.empty() && line.back() == '\r') line.pop_back();

        std::string trimmed = TrimCopy(line);
        if (trimmed.empty()) {
            if (seenFirstSlot && !menu_.lines.empty() && !menu_.lines.back().isBlank) {
                TextMenuLine blank{};
                blank.isBlank = true;
                menu_.lines.push_back(blank);
            }
            continue;
        }

        size_t bodyOffset = 0;
        int slotNum = DetectMenuSlotPrefix(line, bodyOffset);

        // Capture ALL leading non-slot lines before option 1..9 into Title + Subtitle + PageTag!
        if (!seenFirstSlot && slotNum == 0) {
            std::vector<TextMenuSpan> ls, rs;
            char hdrColor = activeColor;
            ParseColoredSpans(trimmed, hdrColor, ls, rs);
            activeColor = 'w';
            std::string plain;
            for (const auto& sp : ls) plain += sp.text;
            for (const auto& sp : rs) {
                if (!plain.empty()) plain += "  ";
                plain += sp.text;
            }
            plain = TrimCopy(plain);
            if (plain.empty()) continue;

            std::string pageClean;
            if (isPageIndicator(plain, pageClean)) {
                menu_.pageTag = pageClean;
            } else if (menu_.title.empty()) {
                // Also extract trailing "(1/2)" or "1/2" if appended directly on the title line
                size_t lp = plain.rfind('(');
                size_t rp = plain.rfind(')');
                if (lp != std::string::npos && rp != std::string::npos && rp == plain.size() - 1 && rp > lp + 2) {
                    std::string inside = plain.substr(lp + 1, rp - lp - 1);
                    if (isPageIndicator(inside, pageClean)) {
                        menu_.pageTag = pageClean;
                        plain = TrimCopy(plain.substr(0, lp));
                    }
                }
                menu_.title = plain;
            } else {
                if (!menu_.subtitle.empty()) menu_.subtitle += "  ·  ";
                menu_.subtitle += plain;
            }
            continue;
        }

        if (slotNum >= 1 && slotNum <= 10) {
            seenFirstSlot = true;
        }

        TextMenuLine ml{};
        ml.slotNum = slotNum;
        if (slotNum >= 1 && slotNum <= 10) {
            ml.selectable = (validSlots & (1 << (slotNum - 1))) != 0;
            ml.isExitOrNav = (slotNum == 10 || slotNum == 8 || slotNum == 9);
            // Parse leading color before slot prefix so item keeps intended color
            for (size_t i = 0; i + 1 < bodyOffset; ++i) {
                if (line[i] == '\\') {
                    char c = line[i + 1];
                    if (c == 'r' || c == 'y' || c == 'w' || c == 'd') {
                        activeColor = c;
                        ++i;
                    }
                }
            }
            std::string body = (bodyOffset < line.size()) ? line.substr(bodyOffset) : "";
            ParseColoredSpans(body, activeColor, ml.spans, ml.rightSpans);
        } else {
            ParseColoredSpans(trimmed, activeColor, ml.spans, ml.rightSpans);
        }

        // Reset default color per line (matches GoldSrc/AMX standard menu readability)
        activeColor = 'w';
        menu_.lines.push_back(std::move(ml));
        if (menu_.lines.size() >= 18) break;
    }

    // Trim trailing blank separator lines
    while (!menu_.lines.empty() && menu_.lines.back().isBlank) {
        menu_.lines.pop_back();
    }
}

void SystemUiRouter::StartMenuClose(double now) {
    if (!menu_.visible) return;
    menu_.displayed = false;
    if (menu_.closeAt < 0.0) {
        menu_.closeAt = now + 0.18;
    }
}

void SystemUiRouter::HandleVoteMenu(int voteType, const std::string& prompt,
                                    const std::string& yesLabel, const std::string& noLabel, double now) {
    vote_.voteType = voteType;
    vote_.prompt = TrimCopy(prompt);
    vote_.yesLabel = TrimCopy(yesLabel);
    if (vote_.yesLabel.empty()) vote_.yesLabel = "Yes";
    vote_.noLabel = TrimCopy(noLabel);
    if (vote_.noLabel.empty()) vote_.noLabel = "No";
    if (!vote_.visible) {
        vote_.bornAt = now;
    }
    vote_.displayed = true;
    vote_.visible = true;
    vote_.castChoice = 0;
    vote_.castAt = -1.0;
    vote_.expireAt = now + 35.0; // Safety auto-timeout if EndVote is missed
    vote_.closeAt = -1.0;
}

void SystemUiRouter::HandleEndVote(double now) {
    StartVoteClose(now);
}

void SystemUiRouter::StartVoteClose(double now) {
    if (!vote_.visible) return;
    vote_.displayed = false;
    if (vote_.closeAt < 0.0) {
        vote_.closeAt = now + 0.18;
    }
}

bool SystemUiRouter::CastVote(bool yes) {
    if (!vote_.displayed) return false;
    if (g_engfuncs.pfnClientCmd) {
        g_engfuncs.pfnClientCmd(yes ? "voteyes\n" : "voteno\n");
    }
    vote_.displayed = false;
    vote_.castChoice = yes ? 1 : 2;
    vote_.closeAt = -3.0; // 0.22s confirm highlight hold + 0.18s smooth slide-out
    return true;
}

bool SystemUiRouter::HandleVoteKeyEvent(int down, int keynum, const char* binding) {
    if (!vote_.displayed) return false;
    int slot = 0;
    if (binding && std::strncmp(binding, "slot", 4) == 0 && std::isdigit(static_cast<unsigned char>(binding[4]))) {
        slot = std::atoi(binding + 4);
    } else if (keynum == '1') {
        slot = 1;
    } else if (keynum == '2') {
        slot = 2;
    }
    if (slot != 1 && slot != 2) return false;
    if (down) {
        CastVote(slot == 1);
    }
    return true;
}

bool SystemUiRouter::ShouldPassKeyToVanillaMenu(int down, int keynum, const char* binding) {
    if (!menu_.displayed) return false;
    int slot = 0;
    if (binding && std::strncmp(binding, "slot", 4) == 0 && std::isdigit(static_cast<unsigned char>(binding[4]))) {
        slot = std::atoi(binding + 4);
    } else if (keynum >= '1' && keynum <= '9') {
        slot = keynum - '0';
    } else if (keynum == '0') {
        slot = 10;
    }
    if (slot < 1 || slot > 10) return false;
    if (down && (menu_.validSlots & (1 << (slot - 1))) != 0) {
        menu_.displayed = false;
        menu_.closeAt = -2.0;
    }
    // Always pass slot1..10 through while a vanilla/CaptionMod menu is open so WeaponSelector never pops up
    return true;
}

bool SystemUiRouter::ShouldPassKeyToVanillaVote(int down, int keynum, const char* binding) {
    if (!vote_.displayed) return false;
    int slot = 0;
    if (binding && std::strncmp(binding, "slot", 4) == 0 && std::isdigit(static_cast<unsigned char>(binding[4]))) {
        slot = std::atoi(binding + 4);
    } else if (keynum == '1') {
        slot = 1;
    } else if (keynum == '2') {
        slot = 2;
    }
    if (slot != 1 && slot != 2) return false;
    if (down) {
        vote_.displayed = false;
        vote_.closeAt = -2.0;
    }
    return true;
}

bool SystemUiRouter::SelectMenuSlot(int slot) {
    if (!menu_.displayed || slot < 1 || slot > 10) {
        return false;
    }
    if ((menu_.validSlots & (1 << (slot - 1))) == 0) {
        return false;
    }

    char cmdBuf[48];
    std::snprintf(cmdBuf, sizeof(cmdBuf), "%s %d\n",
                  menu_.isASMenu ? "as_menuselect" : "menuselect", slot);
    if (g_engfuncs.pfnClientCmd) {
        g_engfuncs.pfnClientCmd(cmdBuf);
    }

    menu_.displayed = false;
    menu_.closeAt = -2.0; // Trigger close fade on next Update()
    return true;
}

bool SystemUiRouter::HandleMenuKeyEvent(int down, int keynum, const char* binding) {
    if (!menu_.displayed) {
        return false;
    }

    int slot = 0;
    if (binding && std::strncmp(binding, "slot", 4) == 0 && std::isdigit(static_cast<unsigned char>(binding[4]))) {
        slot = std::atoi(binding + 4);
    } else if (keynum >= '1' && keynum <= '9') {
        slot = keynum - '0';
    } else if (keynum == '0') {
        slot = 10;
    }

    if (slot < 1 || slot > 10) {
        return false;
    }
    if ((menu_.validSlots & (1 << (slot - 1))) == 0) {
        // Swallow invalid slot digits while CTextMenu is displayed so WeaponSelector never steals focus
        return true;
    }

    if (down) {
        SelectMenuSlot(slot);
    }
    return true;
}

void SystemUiRouter::Update(double now, float dt) {
    const bool freezePreview = ConfigMenu::Instance().IsDragMode();
    if (freezePreview) {
        for (auto& n : notifies_) n.expireAt = (std::max)(n.expireAt, now + 2.5);
        if (center_.active) center_.expireAt = (std::max)(center_.expireAt, now + 2.5);
        if (targetInfo_.active) targetInfo_.expireAt = (std::max)(targetInfo_.expireAt, now + 2.5);
        if (menu_.displayed && menu_.shutoffAt >= 0.0) menu_.shutoffAt = (std::max)(menu_.shutoffAt, now + 4.0);
        if (vote_.displayed && vote_.expireAt >= 0.0) vote_.expireAt = (std::max)(vote_.expireAt, now + 4.0);
    }
    // 1. Notify stream step-in / step-out
    for (auto it = notifies_.begin(); it != notifies_.end();) {
        if (now >= it->expireAt) {
            it = notifies_.erase(it);
        } else {
            float age = static_cast<float>(now - it->bornAt);
            float rem = static_cast<float>(it->expireAt - now);
            float inE = EaseOutCubic(age / 0.18f);
            float outE = std::clamp(rem / 0.45f, 0.0f, 1.0f);
            it->alpha = inE * outE;
            it->slideX = -(1.0f - inE) * 24.0f - (1.0f - outE) * 16.0f;
            ++it;
        }
    }

    // 2. CenterPrint step-in / step-out
    if (center_.active) {
        if (now >= center_.expireAt) {
            center_.active = false;
            center_.alpha = 0.0f;
            center_.lines.clear();
        } else {
            float age = static_cast<float>(now - center_.bornAt);
            float rem = static_cast<float>(center_.expireAt - now);
            float inE = EaseOutCubic(age / 0.18f);
            float outE = std::clamp(rem / 0.45f, 0.0f, 1.0f);
            center_.alpha = inE * outE;
            center_.slideY = -(1.0f - inE) * 12.0f - (1.0f - outE) * 8.0f;
        }
    }

    // 2b. Crosshair Target Scanner Card (ch4 takeover) step-in / step-out
    if (targetInfo_.active) {
        if (now >= targetInfo_.expireAt) {
            if (targetInfo_.killed) {
                lastTargetPeakKey_.clear();
            }
            targetInfo_.active = false;
            targetInfo_.killed = false;
            targetInfo_.alpha = 0.0f;
            targetInfo_.lines.clear();
        } else {
            float age = static_cast<float>(now - targetInfo_.bornAt);
            float rem = static_cast<float>(targetInfo_.expireAt - now);
            float inE = EaseOutCubic(age / 0.12f);
            float outE = std::clamp(rem / 0.30f, 0.0f, 1.0f);
            targetInfo_.alpha = inE * outE;
            targetInfo_.slideY = (1.0f - inE) * 8.0f + (1.0f - outE) * 6.0f;
            if (targetInfo_.hasHealth) {
                float curHp = static_cast<float>(targetInfo_.health);
                if (targetInfo_.trailHealth > curHp) {
                    float decay = (std::max)(18.0f, static_cast<float>(targetInfo_.maxHealth) * 0.55f) * dt;
                    targetInfo_.trailHealth = (std::max)(curHp, targetInfo_.trailHealth - decay);
                } else {
                    targetInfo_.trailHealth = curHp;
                }
            }
        }
    }

    // 3. CTextMenu / ShowMenu timeout & smooth slide-in / slide-out
    if (menu_.visible) {
        if (menu_.closeAt < -1.5) {
            menu_.closeAt = now + 0.18;
        }
        if (menu_.displayed && menu_.shutoffAt >= 0.0 && now >= menu_.shutoffAt) {
            StartMenuClose(now);
        }
        if (menu_.displayed) {
            float age = static_cast<float>(now - menu_.bornAt);
            float inE = EaseOutCubic(age / 0.18f);
            menu_.alpha = inE;
            menu_.slideX = -(1.0f - inE) * 28.0f;
        } else {
            if (menu_.closeAt >= 0.0 && now >= menu_.closeAt) {
                menu_.visible = false;
                menu_.alpha = 0.0f;
                menu_.lines.clear();
            } else {
                float rem = static_cast<float>(menu_.closeAt - now);
                float outE = std::clamp(rem / 0.18f, 0.0f, 1.0f);
                menu_.alpha = outE;
                menu_.slideX = -(1.0f - outE) * 22.0f;
            }
        }
    }

    // 4. VoteMenu / EndVote smooth slide-in / confirm-hold / slide-out
    if (vote_.visible) {
        if (vote_.closeAt < -2.5) {
            vote_.castAt = now;
            vote_.closeAt = now + 0.40; // 0.22s confirm flash + 0.18s slide-out
        } else if (vote_.closeAt < -1.5) {
            vote_.closeAt = now + 0.18;
        }
        if (vote_.displayed && vote_.expireAt >= 0.0 && now >= vote_.expireAt) {
            StartVoteClose(now);
        }
        if (vote_.displayed) {
            float age = static_cast<float>(now - vote_.bornAt);
            float inE = EaseOutCubic(age / 0.18f);
            vote_.alpha = inE;
            vote_.slideX = -(1.0f - inE) * 26.0f;
        } else {
            if (vote_.closeAt >= 0.0 && now >= vote_.closeAt) {
                vote_.visible = false;
                vote_.alpha = 0.0f;
                vote_.castChoice = 0;
                vote_.prompt.clear();
            } else {
                float rem = static_cast<float>(vote_.closeAt - now);
                if (vote_.castChoice != 0 && rem > 0.18f) {
                    // Hold steady during 0.22s voted button confirmation flash
                    vote_.alpha = 1.0f;
                    vote_.slideX = 0.0f;
                } else {
                    float outE = std::clamp(rem / 0.18f, 0.0f, 1.0f);
                    vote_.alpha = outE;
                    vote_.slideX = -(1.0f - outE) * 22.0f;
                }
            }
        }
    }
}

namespace {

std::string CurrentLocalHHMM() {
    std::time_t t = std::time(nullptr);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min);
    return buf;
}

bool ContainsCaseInsensitive(const std::string& haystack, const char* needle) {
    if (!needle || !*needle) return false;
    std::string loH;
    loH.reserve(haystack.size());
    for (char c : haystack) loH.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    std::string loN;
    for (const char* p = needle; *p; ++p) loN.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    return loH.find(loN) != std::string::npos;
}

std::string StripControlChars(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c >= 0x20 || c == '\n' || c == '\t') {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

} // namespace

void SystemUiRouter::AddChatPlayer(int senderIndex, const std::string& senderName, const std::string& body,
                                   bool isTeam, bool isDead, bool isSelf, double now) {
    std::string cleanBody = TrimCopy(StripControlChars(body));
    if (cleanBody.empty()) return;

    ChatEntry e{};
    e.id = nextChatId_++;
    e.category = ChatCategory::Player;
    e.subKind = isTeam ? ChatSubKind::Team : ChatSubKind::Player;
    e.senderIndex = senderIndex;
    e.senderTeam = WorldTracker::Instance().GetPlayerTeam(senderIndex);
    e.senderSteamId64 = ScoreboardTracker::Instance().GetPlayerSteamId64(senderIndex);
    e.isSelf = isSelf;
    e.isDead = isDead;
    e.timeStr = CurrentLocalHHMM();
    e.chanLabel = isTeam ? TrStr("chat.chan.team", "\xE5\xB0\x8F\xE9\x98\x9F")
                         : TrStr("chat.chan.global", "\xE5\x85\xA8\xE5\xB1\x80"); // "小队" / "全局"
    e.senderName = senderName;
    e.body = std::move(cleanBody);
    e.bornAt = now;

    if (chatLog_.size() >= 60) {
        chatLog_.erase(chatLog_.begin());
    }
    chatLog_.push_back(std::move(e));
    if (chatScroll_ > 0) {
        chatScroll_ = (std::min)(chatScroll_ + 1, 50);
    }
    lastChatAt_ = now;
}

void SystemUiRouter::AddChatSystem(const std::string& text, double now) {
    std::string cleaned = StripControlChars(text);
    std::istringstream iss(cleaned);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = TrimCopy(line);
        if (t.empty()) continue;

        ChatEntry e{};
        e.id = nextChatId_++;
        e.category = ChatCategory::System;
        e.subKind = ChatSubKind::System;
        e.timeStr = CurrentLocalHHMM();
        e.chanLabel = TrStr("chat.chan.sys", "\xE7\xB3\xBB\xE7\xBB\x9F"); // 统一纯系统分类，不硬编码接管 Ecco/管理等插件前缀
        e.body = std::move(t);
        e.bornAt = now;

        if (chatLog_.size() >= 60) {
            chatLog_.erase(chatLog_.begin());
        }
        chatLog_.push_back(std::move(e));
        if (chatScroll_ > 0) {
            chatScroll_ = (std::min)(chatScroll_ + 1, 50);
        }
        lastChatAt_ = now;
    }
}

void SystemUiRouter::AddChatRawSayText(int senderIndex, const std::string& rawText, double now) {
    std::string clean = TrimCopy(StripControlChars(rawText));
    if (clean.empty()) return;

    // 1. Check join / disconnect system broadcasts sent over SayText
    if (ContainsCaseInsensitive(clean, "has left the game") ||
        ContainsCaseInsensitive(clean, "has joined the game") ||
        ContainsCaseInsensitive(clean, "entered the game") ||
        ContainsCaseInsensitive(clean, "disconnected")) {
        AddChatSystem(clean, now);
        return;
    }

    // 2. Server console broadcast (senderIndex == 0, format "<hostname> message")
    if (senderIndex <= 0 || senderIndex > 32) {
        if (clean.size() > 3 && clean[0] == '<') {
            size_t gt = clean.find("> ");
            if (gt != std::string::npos) {
                std::string srvMsg = TrStr("chat.server_tag", "[\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8]") + " " + clean.substr(gt + 2);
                AddChatSystem(srvMsg, now);
                return;
            }
        }
        AddChatSystem(clean, now);
        return;
    }

    // 3. Player SayText ("(TEAM) Name: msg", "*DEAD* Name: msg", "Name: msg")
    std::string playerName;
    bool isSelf = false;
    if (g_engfuncs.pfnGetPlayerInfo) {
        hud_player_info_t info{};
        g_engfuncs.pfnGetPlayerInfo(senderIndex, &info);
        if (info.name && info.name[0]) {
            playerName = info.name;
            isSelf = (info.thisplayer != 0);
        }
    }
    if (!isSelf && g_engfuncs.GetLocalPlayer) {
        if (cl_entity_t* local = g_engfuncs.GetLocalPlayer()) {
            if (local->index == senderIndex) isSelf = true;
        }
    }

    bool isTeam = false;
    bool isDead = false;
    std::string work = clean;

    auto stripTag = [&](const char* tok, bool& flag) {
        size_t pos = work.find(tok);
        if (pos != std::string::npos && pos < 16) {
            flag = true;
            work.erase(pos, std::strlen(tok));
            work = TrimCopy(work);
        }
    };
    stripTag("(TEAM)", isTeam);
    stripTag("*TEAM*", isTeam);
    stripTag("*DEAD*", isDead);
    stripTag("(DEAD)", isDead);
    stripTag("*SPEC*", isDead);
    stripTag("(SPECTATOR)", isDead);

    if (!playerName.empty()) {
        size_t namePos = work.find(playerName);
        if (namePos != std::string::npos && namePos <= 6) {
            size_t after = namePos + playerName.size();
            if (after < work.size() && work[after] == ':') {
                std::string msgBody = TrimCopy(work.substr(after + 1));
                if (!msgBody.empty()) {
                    AddChatPlayer(senderIndex, playerName, msgBody, isTeam, isDead, isSelf, now);
                    return;
                }
            }
        }
    }

    // Generic fallback: split on first ": " if sender name wasn't matched verbatim
    size_t colon = work.find(": ");
    if (colon != std::string::npos && colon > 0 && colon <= 40) {
        std::string parsedName = TrimCopy(work.substr(0, colon));
        std::string parsedBody = TrimCopy(work.substr(colon + 2));
        if (!parsedName.empty() && !parsedBody.empty()) {
            AddChatPlayer(senderIndex, parsedName, parsedBody, isTeam, isDead, isSelf, now);
            return;
        }
    }

    AddChatSystem(clean, now);
}

void SystemUiRouter::SetChatTab(int tab) {
    chatTab_ = std::clamp(tab, 0, 2);
    chatScroll_ = 0;
}

void SystemUiRouter::ScrollChat(int deltaLines) {
    chatScroll_ = std::clamp(chatScroll_ + deltaLines, 0, 52);
}

namespace {

std::string PrettifyDeathCause(const std::string& raw) {
    std::string s = TrimCopy(raw);
    if (s.empty() || s == "world" || s == "worldspawn") {
        return TrStr("death.cause.world", "\xE7\x8E\xAF\xE5\xA2\x83\xE4\xBC\xA4\xE5\xAE\xB3");
    }
    std::string low = s;
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (low == "trigger_hurt" || low == "func_hurt") {
        return TrStr("death.cause.hazard", "\xE8\x87\xB4\xE5\x91\xBD\xE9\x99\xB7\xE9\x98\xB1");
    }
    if (low == "drowning" || low == "water") {
        return TrStr("death.cause.drown", "\xE6\xBA\xBA\xE6\xB0\xB4");
    }
    if (low == "fall" || low == "falling") {
        return TrStr("death.cause.fall", "\xE5\x9D\xA0\xE8\x90\xBD");
    }
    if (low == "suicide" || low == "kill") {
        return TrStr("death.cause.suicide", "\xE8\x87\xAA\xE6\x9D\x80");
    }
    if (low == "tracktrain" || low == "func_train" || low == "func_tracktrain" || low == "func_door") {
        return TrStr("death.cause.crush", "\xE6\x9C\xBA\xE6\xA2\xB0\xE7\xA2\xBE\xE5\x8E\x8B");
    }
    if (low.rfind("monster_", 0) == 0) s = s.substr(8);
    else if (low.rfind("weapon_", 0) == 0) s = s.substr(7);
    else if (low.rfind("func_", 0) == 0) s = s.substr(5);
    else if (low.rfind("env_", 0) == 0) s = s.substr(4);
    else if (low.rfind("proj_", 0) == 0) s = s.substr(5);

    std::string out;
    out.reserve(s.size());
    bool capNext = true;
    for (char c : s) {
        if (c == '_' || c == '-') {
            out.push_back(' ');
            capNext = true;
        } else {
            if (capNext && c >= 'a' && c <= 'z') {
                out.push_back(static_cast<char>(c - 'a' + 'A'));
            } else {
                out.push_back(c);
            }
            capNext = false;
        }
    }
    if (out.size() > 24) out.resize(24);
    return out.empty() ? raw : out;
}

} // namespace

void SystemUiRouter::RecordLocalDeathMsg(int killerIdx, int victimIdx, const std::string& weaponRaw, double now) {
    if (victimIdx < 1 || victimIdx > 32 || !g_engfuncs.pfnGetPlayerInfo) return;
    hud_player_info_t vInfo{};
    g_engfuncs.pfnGetPlayerInfo(victimIdx, &vInfo);
    if (!vInfo.thisplayer) return;

    std::string killerName;
    bool isPvp = false;
    if (killerIdx >= 1 && killerIdx <= 32 && killerIdx != victimIdx) {
        hud_player_info_t kInfo{};
        g_engfuncs.pfnGetPlayerInfo(killerIdx, &kInfo);
        if (kInfo.name && kInfo.name[0]) {
            killerName = kInfo.name;
            isPvp = true;
        }
    }
    lastLocalDeath_.valid = true;
    lastLocalDeath_.killerName = isPvp ? killerName : std::string();
    lastLocalDeath_.causeLabel = PrettifyDeathCause(weaponRaw);
    lastLocalDeath_.isSuicide = (killerIdx == victimIdx);
    lastLocalDeath_.diedAt = now;
}

void SystemUiRouter::TryRecordLocalDeathText(const std::string& rawText, double now) {
    std::string line = TrimCopy(rawText);
    while (!line.empty() && (line.back() == '.' || line.back() == '!' || line.back() == '\n' || line.back() == '\r')) {
        line.pop_back();
    }
    if (line.size() < 6 || !g_engfuncs.pfnGetPlayerInfo) return;

    auto findPlayerByName = [](const std::string& candidate, int& outIdx, bool& outSelf) -> bool {
        if (candidate.empty()) return false;
        for (int i = 1; i <= 32; ++i) {
            hud_player_info_t info{};
            g_engfuncs.pfnGetPlayerInfo(i, &info);
            if (info.name && info.name[0] && candidate == info.name) {
                outIdx = i;
                outSelf = (info.thisplayer != 0);
                return true;
            }
        }
        return false;
    };

    std::string victimStr;
    std::string killerStr;
    std::string causeStr;
    bool isSuicide = false;

    size_t pos = line.find(" was killed by ");
    if (pos != std::string::npos) {
        victimStr = TrimCopy(line.substr(0, pos));
        std::string rest = TrimCopy(line.substr(pos + 15));
        if (rest.rfind("a ", 0) == 0) rest = rest.substr(2);
        else if (rest.rfind("an ", 0) == 0) rest = rest.substr(3);
        size_t wpos = rest.find(" with ");
        if (wpos != std::string::npos) {
            killerStr = TrimCopy(rest.substr(0, wpos));
            causeStr = TrimCopy(rest.substr(wpos + 6));
        } else {
            causeStr = rest;
        }
    } else if ((pos = line.find(" killed ")) != std::string::npos) {
        std::string lhs = TrimCopy(line.substr(0, pos));
        std::string rhs = TrimCopy(line.substr(pos + 8));
        size_t wpos = rhs.find(" with ");
        if (wpos != std::string::npos) {
            victimStr = TrimCopy(rhs.substr(0, wpos));
            causeStr = TrimCopy(rhs.substr(wpos + 6));
        } else {
            victimStr = rhs;
        }
        killerStr = lhs;
    } else if ((pos = line.find(" committed suicide")) != std::string::npos) {
        victimStr = TrimCopy(line.substr(0, pos));
        causeStr = "suicide";
        isSuicide = true;
    } else if ((pos = line.find(" fell to their death")) != std::string::npos ||
               (pos = line.find(" fell to a clumsy death")) != std::string::npos) {
        victimStr = TrimCopy(line.substr(0, pos));
        causeStr = "fall";
        isSuicide = true;
    } else if ((pos = line.find(" drowned")) != std::string::npos) {
        victimStr = TrimCopy(line.substr(0, pos));
        causeStr = "drowning";
        isSuicide = true;
    } else if ((pos = line.find(" blew up")) != std::string::npos ||
               (pos = line.find(" died")) != std::string::npos) {
        victimStr = TrimCopy(line.substr(0, pos));
        causeStr = "world";
        isSuicide = true;
    } else {
        return;
    }

    int victimIdx = 0;
    bool victimSelf = false;
    if (!findPlayerByName(victimStr, victimIdx, victimSelf) || !victimSelf) {
        return;
    }

    int killerIdx = 0;
    bool killerSelf = false;
    bool isPvp = false;
    if (!killerStr.empty() && findPlayerByName(killerStr, killerIdx, killerSelf)) {
        if (killerIdx == victimIdx) isSuicide = true;
        else isPvp = true;
    } else if (!killerStr.empty() && causeStr.empty()) {
        causeStr = killerStr;
        killerStr.clear();
    } else if (!causeStr.empty() && findPlayerByName(causeStr, killerIdx, killerSelf)) {
        if (killerIdx != victimIdx) {
            isPvp = true;
            killerStr = causeStr;
            causeStr = "PvP";
        }
    }

    lastLocalDeath_.valid = true;
    lastLocalDeath_.killerName = isPvp ? killerStr : std::string();
    lastLocalDeath_.causeLabel = PrettifyDeathCause(causeStr.empty() ? "world" : causeStr);
    lastLocalDeath_.isSuicide = isSuicide;
    lastLocalDeath_.diedAt = now;
}

} // namespace sdiv
