#pragma once

#include "AwlUI/GroupedList.h"
#include "UI/LandingPage/RecentFights.h"
#include <string>
#include <vector>

struct IndexedSource;

// One log's or report's pulls as the home page lists them, for picking one:
// a row per boss or dungeon with every pull a bar, grouped by day, a cursor
// the arrows move and Enter takes. A row takes its best pull, a bar that one.
class PullList {
public:
    void build(const std::vector<IndexedSource>& sources, const RecentFights::EventsCached& eventsCached);

    bool empty() const { return rows_.empty(); }

    // Draws the column labels and the rows in [left, right] from `top` down
    // to `bottom`. Returns true the frame a pull is picked, with its row and
    // which of its pulls.
    bool draw(float left, float top, float right, float bottom, float windowWidth, const char* actionLabel,
              const RecentRow** row, int* pull);

private:
    RecentFights rows_;
    awlui::GroupedList list_;
    std::vector<std::string> groupKeys_;
    std::vector<int> groupRows_;
    int cursor_ = 0;
};
