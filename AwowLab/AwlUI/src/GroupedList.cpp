#include "AwlUI/GroupedList.h"

#include <algorithm>

namespace awlui {

void GroupedList::setGroups(const std::vector<std::string>& keys, const std::vector<int>& rowCounts,
                            const Heights& heights, bool collapsible) {
    const bool sameHeights = heights.heading == heights_.heading &&
                             heights.collapsedHeading == heights_.collapsedHeading && heights.row == heights_.row &&
                             heights.gap == heights_.gap;
    if (laidOut_ && sameHeights && collapsible == collapsible_) return;
    keys_ = keys;
    rowCounts_ = rowCounts;
    heights_ = heights;
    collapsible_ = collapsible;
    layout();
}

bool GroupedList::open(int group) const {
    return !collapsible_ || openKeys_.count(keys_[group]) > 0;
}

void GroupedList::toggle(int group) {
    if (!collapsible_) return;
    const std::string& key = keys_[group];
    if (!openKeys_.erase(key)) openKeys_.insert(key);
    layout();
}

void GroupedList::layout() {
    items_.clear();
    tops_.clear();
    float y = 0.0f;
    bool lastOpen = false;
    for (int g = 0; g < static_cast<int>(keys_.size()); ++g) {
        const bool isOpen = open(g);
        if (g > 0 && (isOpen || lastOpen)) y += heights_.gap;
        lastOpen = isOpen;
        items_.push_back({g, -1});
        tops_.push_back(y);
        y += collapsible_ && !isOpen ? heights_.collapsedHeading : heights_.heading;
        if (!isOpen) continue;
        for (int r = 0; r < rowCounts_[g]; ++r) {
            items_.push_back({g, r});
            tops_.push_back(y);
            y += heights_.row;
        }
    }
    tops_.push_back(y);
    laidOut_ = true;
}

void GroupedList::visible(float scrollY, float viewHeight, int* first, int* last) const {
    *first = 0;
    *last = -1;
    const int n = count();
    if (n == 0) return;
    // The last item starting at or above the top, and the last starting
    // before the bottom
    const auto begin = tops_.begin();
    const auto end = begin + n;
    *first = std::max(0, static_cast<int>(std::upper_bound(begin, end, scrollY) - begin) - 1);
    *last = std::clamp(static_cast<int>(std::lower_bound(begin, end, scrollY + viewHeight) - begin) - 1, *first, n - 1);
}

}  // namespace awlui
