#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

class SpellCastDatabase;
class AuraDatabase;
class DeathDatabase;
class SpellIconLoader;
class ActorColorGenerator;

// Selected player: the selected player's cooldowns as icons in their state,
// and their recent casts on a lane moving with the playhead. With nobody
// selected it lists the pull's players to pick from.
class UIPlayerPanel {
public:
    struct Inputs {
        std::optional<std::string> guid;   // the selected unit
        const SpellCastDatabase* casts = nullptr;
        const AuraDatabase* auras = nullptr;
        const DeathDatabase* deaths = nullptr;
        SpellIconLoader* icons = nullptr;
        const ActorColorGenerator* colours = nullptr;
        const std::unordered_map<std::string_view, std::string_view>* names = nullptr;
        int32_t nowMs = 0;
        int32_t pullStartMs = 0;
    };
    void render(const Inputs& in);

    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    bool* getVisiblePtr() { return &visible_; }

    std::optional<int32_t> takeSeek() { return std::exchange(seek_, std::nullopt); }
    std::optional<std::string> takeSelect() { return std::exchange(select_, std::nullopt); }
    // Spells…, for this player
    std::optional<std::string> takePickSpells() { return std::exchange(pickSpells_, std::nullopt); }
    bool takeFollow() { return std::exchange(follow_, false); }

    // How far back the recent casts reach, in seconds (5, 8 or 15)
    int windowSeconds() const { return windowSeconds_; }
    void setWindowSeconds(int seconds) { windowSeconds_ = seconds; }

private:
    float renderNobody(const Inputs& in, float width);

    bool visible_ = false;
    int windowSeconds_ = 8;
    // What the content took last frame, so the panel's place can fit it
    float lastHeight_ = 0.0f;
    std::optional<int32_t> seek_;
    std::optional<std::string> select_;
    std::optional<std::string> pickSpells_;
    bool follow_ = false;
};
