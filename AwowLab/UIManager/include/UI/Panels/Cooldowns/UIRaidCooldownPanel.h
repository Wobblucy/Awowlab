#pragma once
#include <cstdint>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <unordered_map>

class SpellCastDatabase;
class AuraDatabase;
class SpellIconLoader;
class ActorColorGenerator;
class DeathDatabase;

// Raid cooldowns: one line per player, grouped tanks, healers and damage,
// with the cooldowns their roles put under Major, Minor or Utility and each
// one's state now. One panel with a tab per group; Free can open the three
// groups side by side as panels of their own.
class UIRaidCooldownPanel {
public:
    // 0: the one panel with tabs; 1..3: Major, Minor or Utility alone
    explicit UIRaidCooldownPanel(int fixedGroup = 0);

    struct Inputs {
        const SpellCastDatabase* casts = nullptr;
        const AuraDatabase* auras = nullptr;
        const DeathDatabase* deaths = nullptr;
        SpellIconLoader* icons = nullptr;
        const ActorColorGenerator* colours = nullptr;
        const std::unordered_map<std::string_view, std::string_view>* names = nullptr;
        int32_t nowMs = 0;
        int32_t pullStartMs = 0;
        bool free = false;   // the Free layout: offer the three side by side
    };
    void render(const Inputs& in);

    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    bool* getVisiblePtr() { return &visible_; }
    int fixedGroup() const { return fixedGroup_; }
    // Which tab is open: 0 Major, 1 Minor, 2 Utility (kept per panel)
    void setTab(int tab) { tab_ = tab; }

    // What the panel asked for this frame, once each
    std::optional<int32_t> takeSeek() { return std::exchange(seek_, std::nullopt); }
    std::optional<std::string> takeSelect() { return std::exchange(select_, std::nullopt); }
    // Spells… for this player (empty: the selected one)
    std::optional<std::string> takePickSpells() { return std::exchange(pickSpells_, std::nullopt); }
    bool takeSplit() { return std::exchange(split_, false); }
    bool takeJoin() { return std::exchange(join_, false); }

private:
    int fixedGroup_ = 0;
    int tab_ = 0;   // 0 Major, 1 Minor, 2 Utility
    bool visible_ = false;
    std::optional<int32_t> seek_;
    std::optional<std::string> select_;
    std::optional<std::string> pickSpells_;
    bool split_ = false;
    bool join_ = false;
};
