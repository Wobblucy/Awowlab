#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <unordered_set>
#include <vector>

#include "Database/SpellCastEvent.h"

// The dead player's own defensives at the moment they died, for the death
// recap: each one used in the last seconds, ready and not pressed, or still
// on cooldown from an earlier press.
namespace death_defensives {

struct Line {
    enum class State { Used, Ready, OnCooldown, NotUsed };
    uint32_t spellId = 0;
    State state = State::Ready;
    int32_t usedAtMs = 0;   // Used: when, on the pull's clock
};

// What the list is built from.
//   casts       the player's casts this pull, in time order
//   isDefensive whether a spell the player cast is one of their defensives
//   alsoHas     defensives the player has without casting one (baseline
//               spells and talents they took), listed even when never pressed
//   onCooldown  whether a spell is on cooldown at a time; without one, the
//               last cast's own ready time decides
struct Inputs {
    const std::vector<SpellCastEvent>* casts = nullptr;
    std::function<bool(uint32_t)> isDefensive;
    std::vector<uint32_t> alsoHas;
    std::function<bool(uint32_t, int32_t)> onCooldown;
    int32_t deathMs = 0;
    int32_t windowMs = 10000;
};

// Used ones first (latest first), then ready, then on cooldown
inline std::vector<Line> linesAt(const Inputs& in) {
    std::vector<uint32_t> spells;
    std::unordered_set<uint32_t> seen;
    const auto add = [&](uint32_t spellId) {
        if (spellId > 1 && seen.insert(spellId).second) spells.push_back(spellId);
    };
    if (in.casts && in.isDefensive) {
        for (const SpellCastEvent& cast : *in.casts) {
            if (!cast.cancelled && in.isDefensive(cast.spell_id)) add(cast.spell_id);
        }
    }
    for (uint32_t spellId : in.alsoHas) add(spellId);

    std::vector<Line> lines;
    lines.reserve(spells.size());
    for (uint32_t spellId : spells) {
        const SpellCastEvent* last = nullptr;
        if (in.casts) {
            for (const SpellCastEvent& cast : *in.casts) {
                if (cast.cancelled || cast.spell_id != spellId) continue;
                if (cast.end_timestamp_ms > in.deathMs) break;
                last = &cast;
            }
        }
        Line line;
        line.spellId = spellId;
        if (last && last->end_timestamp_ms >= in.deathMs - in.windowMs) {
            line.state = Line::State::Used;
            line.usedAtMs = last->end_timestamp_ms;
        } else {
            const bool down = in.onCooldown ? in.onCooldown(spellId, in.deathMs)
                                            : (last && last->isOnCooldown(in.deathMs));
            line.state = down ? Line::State::OnCooldown : Line::State::Ready;
        }
        lines.push_back(line);
    }
    const auto rank = [](const Line& line) {
        switch (line.state) {
            case Line::State::Used: return 0;
            case Line::State::Ready: return 1;
            case Line::State::OnCooldown: return 2;
            default: return 3;
        }
    };
    std::stable_sort(lines.begin(), lines.end(), [&](const Line& a, const Line& b) {
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        if (a.state == Line::State::Used) return a.usedAtMs > b.usedAtMs;
        return false;
    });
    return lines;
}

}  // namespace death_defensives
