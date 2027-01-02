#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Core/Benchmark/SpellClassification.h"

// Where the user rules on what each of their spells and buffs does.
//
// The comparison waits until every spell is confirmed. Suggestions are
// pre-filled from cast cadence, but nothing counts until the user confirms
// it, because a wrong role changes every window built on it.

class SpellIconLoader;
namespace PlayAlong { class PlayAlongKeybindSettings; }

namespace benchmark_ui {

struct ClassificationReviewContext {
    uint16_t specId = 0;
    std::string specName;

    // Display names, resolved by the caller so this panel needs no database.
    // A pointer rather than a copy because the context is rebuilt every
    // frame; the session that owns the map outlives the panel.
    const std::unordered_map<uint32_t, std::string>* spellNames = nullptr;

    SpellIconLoader* iconLoader = nullptr;

    // Play Along: its keys, as a column after the confirm, saved as they are
    // set, and the spells cast in the pull being practised, which are the
    // ones that need a key. Null outside Play Along.
    PlayAlong::PlayAlongKeybindSettings* keys = nullptr;
    const std::unordered_set<uint32_t>* castInPull = nullptr;
};

class UIClassificationReview {
public:
    UIClassificationReview() = default;

    // Draws the review as a screen of its own. Returns true on the frame the
    // user finished confirming everything, so the caller can retry the
    // comparison. Esc or the trail closes it.
    bool render(const ClassificationReviewContext& context);

    // The table and its toolbar in [left, right] from `top` to `bottom`, for
    // a screen that holds it (the reference wizard's first step). Returns
    // true on the frame the last spell was ruled.
    bool renderBody(const ClassificationReviewContext& context, float left, float top, float right, float bottom);

    bool isVisible() const { return visible_; }
    void setVisible(bool visible);
    void toggleVisible() { setVisible(!visible_); }

    // True while anything is still awaiting a ruling for the given spec.
    static bool hasPendingWork(uint16_t specId);

private:
    // The rows the table shows, as (is a buff, id). Taken again only when the
    // filter changes, so a row ruled under "Waiting" stays put until then.
    void takeRows(const ClassificationReviewContext& context, const benchmark::SpecClassification& spec);
    bool matchesFilter(const std::string& name, uint32_t id) const;

    bool visible_ = false;
    bool justOpened_ = false;
    bool hadPendingOnOpen_ = true;
    int show_ = -1;            // 0 waiting, 1 ruled, 2 all; -1 until the first frame picks
    int shownFor_ = -2;        // the show_ the rows were taken for
    std::string filterFor_;    // and the filter
    char filter_[64] = {};
    std::vector<std::pair<bool, uint32_t>> rows_;
    std::unordered_set<std::string> sharedNames_;  // names more than one spell has; those rows show the id
    int casts_ = 0;            // of rows_, how many are casts (they come first)
    int cursor_ = 0;
    int menuRow_ = -1;         // the row whose role menu is open
    // Play Along's keys: the spell whose key is being taken (0 for none), the
    // frame it started (that frame's click isn't a key), and a refused key
    // named in the cell for a moment
    uint32_t capturing_ = 0;
    int captureFrame_ = 0;
    std::string refusedText_;
    double refusedUntil_ = 0.0;
};

} // namespace benchmark_ui
