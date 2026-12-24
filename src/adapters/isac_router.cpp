#include "adapters/isac_router.h"
#include "core/plugin.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace sdiv {

IsacRouter& IsacRouter::Instance() {
    static IsacRouter instance;
    return instance;
}

void IsacRouter::Reset() {
    for (auto& t : trackers_) {
        t = ChannelTracker{};
    }
    primaryBanner_ = IsacBannerItem{};
    feedQueue_.clear();
    objectives_.clear();
}

std::string IsacRouter::TrimCopy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

size_t IsacRouter::CountUtf8Chars(const std::string& utf8) {
    size_t count = 0;
    for (unsigned char c : utf8) {
        if ((c & 0xC0) != 0x80) ++count;
    }
    return count;
}

std::string IsacRouter::SliceUtf8Chars(const std::string& utf8, size_t maxChars) {
    if (maxChars == 0) return {};
    size_t chars = 0;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        size_t step = 1;
        if ((c & 0x80) == 0x00) step = 1;
        else if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (i + step > utf8.size()) break;
        i += step;
        ++chars;
        if (chars >= maxChars) break;
    }
    return utf8.substr(0, i);
}

void IsacRouter::SplitTitleSubtitle(const std::string& raw, std::string& outTitle, std::string& outSub) {
    std::istringstream iss(raw);
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(iss, line)) {
        std::string trimmed = TrimCopy(line);
        if (!trimmed.empty()) {
            lines.push_back(trimmed);
        }
    }
    if (lines.empty()) {
        outTitle.clear();
        outSub.clear();
        return;
    }
    outTitle = lines[0];
    outSub.clear();
    for (size_t i = 1; i < lines.size(); ++i) {
        if (!outSub.empty()) outSub += "  |  ";
        outSub += lines[i];
    }
}

bool IsacRouter::HandleMessage(const RawHudTextMessage& msg) {
    const std::string cleaned = TrimCopy(msg.text);
    const int idx = std::clamp(msg.channel - 1, 0, 7);
    ChannelTracker& tr = trackers_[static_cast<size_t>(idx)];

    // Empty message clears any active objective on that channel
    if (cleaned.empty()) {
        objectives_.erase(
            std::remove_if(objectives_.begin(), objectives_.end(),
                           [&](const IsacObjectiveItem& o) { return o.channel == msg.channel; }),
            objectives_.end());
        return true;
    }

    const bool isSingleLine = (cleaned.find('\n') == std::string::npos);

    // Position-independent map-name watermark filter: if a single-line game_text is literally
    // just the current map filename (e.g. "desastre_cap2" / "desastre_cap5"), consume silently
    // anywhere on screen because our top-left radar rail already displays the current map name.
    if (isSingleLine && !tr.isObjectiveChannel && g_engfuncs.pfnGetLevelName) {
        const char* rawLevel = g_engfuncs.pfnGetLevelName();
        if (rawLevel && rawLevel[0]) {
            std::string mapStem(rawLevel);
            size_t slash = mapStem.find_last_of("/\\");
            if (slash != std::string::npos && slash + 1 < mapStem.size()) {
                mapStem = mapStem.substr(slash + 1);
            }
            size_t dot = mapStem.rfind('.');
            if (dot != std::string::npos) {
                mapStem.resize(dot);
            }
            if (!mapStem.empty() && mapStem.size() == cleaned.size()) {
                bool sameMap = true;
                for (size_t i = 0; i < mapStem.size(); ++i) {
                    if (std::tolower(static_cast<unsigned char>(mapStem[i])) !=
                        std::tolower(static_cast<unsigned char>(cleaned[i]))) {
                        sameMap = false;
                        break;
                    }
                }
                if (sameMap) {
                    return true;
                }
            }
        }
    }

    // Bug #2 general filter: do NOT hijack transient weapon/plugin keybind micro-hints
    // (e.g. "E + R", "E/R", "[R]", "AUTO", or ultra-short holdTime micro-tips) into the top ISAC story banner.
    // Let vanilla render them natively in place while keeping real map game_text dialogue/objectives intact!
    if (!tr.isObjectiveChannel && isSingleLine) {
        bool hasNonAscii = false;
        bool hasKeyHintPunct = false;
        int alphaNumCount = 0;
        for (unsigned char c : cleaned) {
            if (c >= 0x80) {
                hasNonAscii = true;
            } else if (std::isalnum(c)) {
                ++alphaNumCount;
            } else if (c == '+' || c == '/' || c == '[' || c == ']') {
                hasKeyHintPunct = true;
            }
        }
        const size_t charCount = CountUtf8Chars(cleaned);
        const bool isKeybindHint = !hasNonAscii && charCount <= 10 &&
                                   (hasKeyHintPunct || alphaNumCount <= 4);
        const bool isUltraShortMicroTip = (msg.holdTime > 0.0f && msg.holdTime <= 0.85f) &&
                                          charCount <= 12 && !hasNonAscii;
        if (isKeybindHint || isUltraShortMicroTip) {
            return false;
        }
    }

    const double now = msg.receivedAt;
    const double dt = now - tr.lastTime;
    tr.lastTime = now;

    // Position-independent anti-loop guard:
    // 1) A <-> B alternating map slogan/credit multi_managers -> show each once, then suppress.
    // 2) A -> A -> A periodic repeating single-line watermark (dt 2..30s) -> suppress after 2 repeats.
    if (isSingleLine && !tr.isObjectiveChannel) {
        if (dt >= 0.0 && dt <= 30.0 &&
            (cleaned == tr.lastTextA || cleaned == tr.lastTextB)) {
            if (cleaned != tr.lastTextA) {
                // Alternated back to the previous slogan text (A -> B -> A)
                tr.lastTextB = tr.lastTextA;
                tr.lastTextA = cleaned;
                ++tr.altLoopHits;
                tr.sameLoopHits = 0;
            } else if (!tr.lastTextB.empty() && tr.altLoopHits > 0) {
                // Repeated refresh inside an already-detected A <-> B loop
                ++tr.altLoopHits;
            } else if (dt >= 2.0) {
                // Periodic identical repeat (e.g. 6s repeating author watermark)
                ++tr.sameLoopHits;
            }
            if (tr.altLoopHits >= 1 || tr.sameLoopHits >= 2) {
                return true;
            }
        } else {
            tr.lastTextB = tr.lastTextA;
            tr.lastTextA = cleaned;
            tr.altLoopHits = 0;
            tr.sameLoopHits = 0;
        }
    }

    if (dt >= 0.0 && dt <= 1.65) {
        ++tr.rapidUpdates;
        if (tr.rapidUpdates >= 3) {
            tr.isObjectiveChannel = true;
        }
    } else if (dt > 4.0) {
        tr.rapidUpdates = 0;
        tr.isObjectiveChannel = false;
    }

    const float hold = std::clamp(msg.holdTime + msg.fadeIn + msg.fadeOut, 1.8f, 12.0f);

    if (tr.isObjectiveChannel) {
        // High-frequency map status / timer / wave counter -> pin cleanly in top-left ISAC Objective tracker
        bool updated = false;
        for (auto& obj : objectives_) {
            if (obj.channel == msg.channel) {
                obj.text = cleaned;
                obj.expireTime = now + static_cast<double>(hold);
                updated = true;
                break;
            }
        }
        if (!updated) {
            if (objectives_.size() >= 3) {
                objectives_.erase(objectives_.begin());
            }
            IsacObjectiveItem item{};
            item.active = true;
            item.channel = msg.channel;
            item.text = cleaned;
            item.expireTime = now + static_cast<double>(hold);
            objectives_.push_back(std::move(item));
        }
        return true;
    }

    // One-shot / narrative map game_text -> Division 2 top-center ISAC transmission banner
    std::string title, sub;
    SplitTitleSubtitle(cleaned, title, sub);

    // Avoid restarting typewriter if the server merely refreshed an identical active banner
    if (primaryBanner_.active && primaryBanner_.title == title && primaryBanner_.subtitle == sub) {
        primaryBanner_.duration = static_cast<float>(now - primaryBanner_.startTime) + hold;
        return true;
    }

    // Demote current active banner into secondary feed history if still fresh
    if (primaryBanner_.active && (now - primaryBanner_.startTime) < static_cast<double>(primaryBanner_.duration - 0.3f)) {
        IsacBannerItem old = primaryBanner_;
        old.duration = static_cast<float>((now - old.startTime) + 4.0);
        feedQueue_.insert(feedQueue_.begin(), std::move(old));
        if (feedQueue_.size() > 2) {
            feedQueue_.resize(2);
        }
    }

    primaryBanner_ = IsacBannerItem{};
    primaryBanner_.active = true;
    primaryBanner_.channel = msg.channel;
    primaryBanner_.title = std::move(title);
    primaryBanner_.subtitle = std::move(sub);
    primaryBanner_.startTime = now;
    primaryBanner_.duration = std::clamp(hold, 3.2f, 9.0f);
    primaryBanner_.alpha = 1.0f;
    return true;
}

void IsacRouter::Update(double now) {
    // Update top-center banner typewriter & smooth fade-out
    if (primaryBanner_.active) {
        float age = static_cast<float>(now - primaryBanner_.startTime);
        if (age < 0.0f || age >= primaryBanner_.duration) {
            primaryBanner_.active = false;
            primaryBanner_.visibleTitle.clear();
            primaryBanner_.visibleSubtitle.clear();
        } else {
            // Fast crisp typewriter (approx 48 chars/sec, capped so long lines still read quickly)
            size_t totalTitle = CountUtf8Chars(primaryBanner_.title);
            size_t showTitle = (std::min)(totalTitle, static_cast<size_t>(age * 52.0f) + 1);
            primaryBanner_.visibleTitle = SliceUtf8Chars(primaryBanner_.title, showTitle);

            float subAge = age - 0.14f;
            if (subAge > 0.0f && !primaryBanner_.subtitle.empty()) {
                size_t totalSub = CountUtf8Chars(primaryBanner_.subtitle);
                size_t showSub = (std::min)(totalSub, static_cast<size_t>(subAge * 68.0f) + 1);
                primaryBanner_.visibleSubtitle = SliceUtf8Chars(primaryBanner_.subtitle, showSub);
            } else {
                primaryBanner_.visibleSubtitle.clear();
            }

            float fadeOutRemain = primaryBanner_.duration - age;
            primaryBanner_.alpha = (fadeOutRemain < 0.55f) ? std::clamp(fadeOutRemain / 0.55f, 0.0f, 1.0f) : 1.0f;
        }
    }

    // Expire secondary history banners
    for (auto it = feedQueue_.begin(); it != feedQueue_.end();) {
        float age = static_cast<float>(now - it->startTime);
        if (age < 0.0f || age >= it->duration) {
            it = feedQueue_.erase(it);
        } else {
            float rem = it->duration - age;
            it->alpha = (rem < 0.5f) ? std::clamp(rem / 0.5f, 0.0f, 1.0f) : 0.72f;
            ++it;
        }
    }

    // Expire pinned objectives
    objectives_.erase(
        std::remove_if(objectives_.begin(), objectives_.end(),
                       [&](const IsacObjectiveItem& o) { return now >= o.expireTime; }),
        objectives_.end());
}

} // namespace sdiv
