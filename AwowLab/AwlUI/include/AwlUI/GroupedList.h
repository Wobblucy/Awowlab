#pragma once

#include <set>
#include <string>
#include <vector>

// A long list of rows under headings (days, bosses), laid out once and
// drawn only where it shows. It keeps where every heading and row starts,
// which headings are open when they can be collapsed, and which items are in
// view; the caller draws each item it hands back.
namespace awlui {

class GroupedList {
public:
    struct Heights {
        float heading = 30.0f;
        float collapsedHeading = 36.0f;
        float row = 40.0f;
        float gap = 0.0f;   // before an open heading, and after one
    };

    // A heading, or a row as its index within its group
    struct Item {
        int group = 0;
        int row = -1;     // -1 for the heading itself
        bool heading() const { return row < 0; }
    };

    // The groups by key, each with how many rows it has. `collapsible`
    // groups start collapsed until opened; the open ones are remembered by
    // key across calls. Lays the list out again when the heights or
    // collapsing changed, or after invalidate().
    void setGroups(const std::vector<std::string>& keys, const std::vector<int>& rowCounts, const Heights& heights,
                   bool collapsible);

    // Makes the next setGroups lay the list out again, after the rows changed
    void invalidate() { laidOut_ = false; }

    bool open(int group) const;
    void toggle(int group);

    // The items between `scrollY` and `scrollY + viewHeight`, as indices
    // for item() and top()
    void visible(float scrollY, float viewHeight, int* first, int* last) const;

    const Item& item(int index) const { return items_[index]; }
    float top(int index) const { return tops_[index]; }
    float height() const { return tops_.empty() ? 0.0f : tops_.back(); }
    int count() const { return static_cast<int>(items_.size()); }

private:
    void layout();

    std::vector<std::string> keys_;
    std::vector<int> rowCounts_;
    Heights heights_;
    bool collapsible_ = false;
    bool laidOut_ = false;
    std::set<std::string> openKeys_;
    std::vector<Item> items_;
    std::vector<float> tops_;   // one more than items_, the last the total height
};

}  // namespace awlui
