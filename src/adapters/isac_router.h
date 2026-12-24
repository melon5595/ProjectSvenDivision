#pragma once

#include "data/textmsg_hook.h"

#include <array>
#include <string>
#include <vector>

namespace sdiv {

struct IsacBannerItem {
    bool active = false;
    int channel = 5;
    std::string title;
    std::string subtitle;
    double startTime = 0.0;
    float duration = 5.0f;
    float alpha = 1.0f;
    std::string visibleTitle;
    std::string visibleSubtitle;
};

struct IsacObjectiveItem {
    bool active = false;
    int channel = 5;
    std::string text;
    double expireTime = 0.0;
};

class IsacRouter {
public:
    static IsacRouter& Instance();

    void Reset();
    bool HandleMessage(const RawHudTextMessage& msg);
    void Update(double now);

    const IsacBannerItem& GetPrimaryBanner() const { return primaryBanner_; }
    const std::vector<IsacBannerItem>& GetFeedQueue() const { return feedQueue_; }
    const std::vector<IsacObjectiveItem>& GetObjectives() const { return objectives_; }

private:
    IsacRouter() = default;

    struct ChannelTracker {
        double lastTime = -100.0;
        int rapidUpdates = 0;
        bool isObjectiveChannel = false;
        std::string lastTextA;
        std::string lastTextB;
        int altLoopHits = 0;
        int sameLoopHits = 0;
    };

    static std::string TrimCopy(const std::string& s);
    static std::string SliceUtf8Chars(const std::string& utf8, size_t maxChars);
    static size_t CountUtf8Chars(const std::string& utf8);
    static void SplitTitleSubtitle(const std::string& raw, std::string& outTitle, std::string& outSub);

    std::array<ChannelTracker, 8> trackers_{}; // channels 1..8 -> index 0..7
    IsacBannerItem primaryBanner_{};
    std::vector<IsacBannerItem> feedQueue_;
    std::vector<IsacObjectiveItem> objectives_;
};

} // namespace sdiv
