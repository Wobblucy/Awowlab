#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "AwlUI/Timeline.h"

// The last step of saving a reference, Check: the reference as the
// comparison will see it. Its row of figures, the pull as lanes on a time
// axis (phases, cooldown windows, damage, time not casting), then what was
// checked, every cooldown window and gap, and every spell cast. Shown after
// building so a bad reference (no cooldowns, a rule that never fired) is
// noticed before it is used.

namespace benchmark { struct MentorProfile; }
class SpellIconLoader;

namespace benchmark_ui {

struct MentorPreviewContext {
    const benchmark::MentorProfile* profile = nullptr;

    // Display names, resolved by the caller so this panel needs no database.
    std::unordered_map<uint32_t, std::string> spellNames;

    std::string encounterName;
    SpellIconLoader* iconLoader = nullptr;
};

// What the user asked for after looking at the reference.
enum class PreviewAction : uint8_t {
    None = 0,
    ReopenPrepare,   // Back to an earlier step (reopenStep()), then re-cut
    Accept,          // Keep it and close
};

class UIMentorPreview {
public:
    UIMentorPreview() = default;

    PreviewAction render(const MentorPreviewContext& context);

    bool isVisible() const { return visible_; }
    void setVisible(bool visible);
    // The step to go back to with ReopenPrepare: 0 Spells, 1 Phases, 2 Mob weights
    int reopenStep() const { return reopenStep_; }

private:
    // Everything the step shows, worked out once per reference
    struct Check {
        bool fine = true;
        std::string title;
        std::string detail;
        std::string figure;
        int fixStep = -1;
    };
    struct Window {
        std::vector<uint32_t> spellIds;
        std::string number, opened, length, damage, dps, globals;
        std::string tip;
        int32_t startMs = 0;
        int32_t endMs = 0;
    };
    struct Gap {
        uint32_t before = 0;
        uint32_t after = 0;
        std::string at, why, length;
        int32_t startMs = 0;
    };
    struct Cast {
        uint32_t spellId = 0;
        std::string name, role, casts, perMinute, damage;
        bool major = false;
    };
    struct Model {
        const benchmark::MentorProfile* profile = nullptr;
        size_t namesSeen = 0;
        std::string figures[6];
        std::string detail;          // spec, pull, source, after the name
        std::vector<int32_t> phaseStarts;   // second and later phases
        std::vector<awlui::TrackSpan> phaseSpans;
        std::vector<std::string> phaseLabels;
        std::vector<awlui::TrackSpan> windowSpans;
        std::vector<float> damage;
        float damagePeak = 0.0f;
        std::vector<awlui::TrackSpan> gapSpans;
        std::string phasesSummary, windowsSummary, damageSummary, gapsSummary;
        std::vector<Check> checks;
        int flagged = 0;
        std::vector<Window> windows;
        std::vector<Gap> gaps;
        std::vector<Cast> casts;
        std::string castsSummary;
        bool castsHaveDamage = false;
    };

    void build(const MentorPreviewContext& context);
    std::string spellName(const MentorPreviewContext& context, uint32_t spellId) const;

    void renderReference(const MentorPreviewContext& context, float left, float right);
    // The pull's lanes on the time axis, with the hover line through them
    void renderLanes(float left, float right, float top);
    int renderChecks(float left, float width, float top, float bottom, bool compact);
    void renderWindows(const MentorPreviewContext& context, float left, float width, float top, float bottom,
                       bool withGaps);
    void renderCasts(const MentorPreviewContext& context, float left, float width, float top, float bottom);

    Model model_;
    awlui::PullAxis axis_;
    bool haveAxis_ = false;
    int hoveredWindow_ = -1;
    bool visible_ = false;
    bool justOpened_ = false;
    int reopenStep_ = 0;
};

} // namespace benchmark_ui
