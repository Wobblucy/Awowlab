#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace PlayAlong {

// Simplified player info for selection
struct PlayerInfo {
    std::string guid;
    std::string name;
    uint16_t specId = 0;
    // Class as the report states it ("DemonHunter"). Reports give a class for
    // every player but a spec only for some, so filter on this.
    std::string className;
};

// Result of player selection
struct PlayerSelection {
    bool selected = false;
    std::string playerGuid;
    std::string playerName;
    uint16_t specId = 0;
};

// What the player is being picked for, which sets the question, the
// button's word and the trail in the bar
enum class PickFor { PlayAlong, Reference, Compare, Package, Self };

struct PickContext {
    PickFor purpose = PickFor::PlayAlong;
    std::string where;   // the pull, such as "Vashnik the Malignant · Pull 4"
    std::string self;    // the user's own character, put under the cursor
};

// Picks a player from a pull: tanks over healers on the left, melee over
// ranged on the right, each in their class colour. The likely answer starts
// under the cursor; arrows move it and Enter takes it.
class UIPlayerSelector {
public:
    UIPlayerSelector() = default;

    void setPlayers(const std::vector<PlayerInfo>& players);
    void setContext(const PickContext& context);

    // Returns true once a player was picked or the selector was cancelled
    bool render();

    // The two columns of players and the arrow keys, under another screen's
    // frame, from `top` across `width`. Returns the index of the player
    // taken (clicked, or Enter on the cursor), or -1.
    int renderBody(float left, float top, float width);
    const PlayerInfo& player(int index) const { return players_[index]; }
    bool empty() const { return players_.empty(); }

    const PlayerSelection& getSelection() const { return selection_; }

    void reset();

    void open() { isOpen_ = true; }

    bool wasCancelled() const { return cancelled_; }

private:
    void choose(int index);

    std::vector<PlayerInfo> players_;
    PickContext context_;
    PlayerSelection selection_;
    bool isOpen_ = false;
    bool cancelled_ = false;

    // The players in the order the columns show them, and their column
    std::vector<int> order_;
    std::vector<int> column_;   // 0 tanks, 1 healers, 2 melee, 3 ranged, 4 role not known
    int cursor_ = 0;            // into order_
};

} // namespace PlayAlong
