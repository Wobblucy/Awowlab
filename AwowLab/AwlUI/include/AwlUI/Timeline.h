#pragma once

#include <cstdint>
#include <vector>

#include "imgui.h"
#include "AwlUI/Theme.h"

// A pull's time drawn across the page: the axis, and rows of ticks, spans
// and areas on it. Every time-based row on a screen uses the same axis, so
// a moment sits at the same x in each of them.
namespace awlui {

// Where a pull's time runs: x0..x1 for startMs..startMs + lengthMs. A whole
// pull starts at 0; a window moving with the playhead (the last 10 s of
// casts, the 30 s before a death) starts later, and everything drawn on the
// axis follows it.
struct PullAxis {
    float x0 = 0.0f;
    float x1 = 0.0f;
    int32_t lengthMs = 0;
    int32_t startMs = 0;

    // Clamped to [x0, x1]
    float xAt(int32_t ms) const;
    int32_t msAt(float x) const;
};

// The axis between a ledger block on the left and a column `rightColumn`
// wide on the right. False when the content is too narrow to give the time
// a track; draw the ledgers alone then.
bool MakePullAxis(float left, float right, int32_t lengthMs, float rightColumn, PullAxis* out);
// Where the track starts when there is one, measured from the content's left
float PullAxisLeftBlock(float contentWidth);

// The time labels along the axis, with a rule under. `cursorMs` >= 0 shows
// that time in a pill.
void TimeAxis(const PullAxis& axis, float y, float height, int32_t cursorMs);
// The same with labels relative to `zeroMs`: "-0:30" ... "0:00" for the 30 s
// before a death
void TimeAxis(const PullAxis& axis, float y, float height, int32_t cursorMs, int32_t zeroMs);

// Every second phase filled faintly, a line at each boundary, from `top`
// to `bottom`. `startsMs` are the starts of the second and later phases.
void PhaseBands(const PullAxis& axis, float top, float bottom, const int32_t* startsMs, int count);

// One tick per time in a row; the first drawn strong when `firstStrong`.
// Returns the index of the tick under the mouse, or -1.
int TrackTicks(const PullAxis& axis, float rowTop, float height, const int32_t* timesMs, int count,
               bool firstStrong);

struct TrackSpan {
    int32_t startMs = 0;
    int32_t endMs = 0;
    ImVec4 colour = theme::RefSeries;
    const char* label = nullptr;   // drawn inside when it fits
    ImVec4 labelColour = ImVec4(0.078f, 0.082f, 0.094f, 1.0f);   // dark, for light spans
};
// Spans in a row, `barHeight` tall and centred. Returns the index of the
// span under the mouse, or -1.
int TrackSpans(const PullAxis& axis, float rowTop, float height, const TrackSpan* spans, int count, float barHeight);

// `count` values `stepMs` apart as a filled line, scaled so `peak` fills
// the row; the fill under the line is `colour` at `fillAlpha`
void TrackArea(const PullAxis& axis, float rowTop, float height, const float* values, int count, int32_t stepMs,
               float peak, ImVec4 colour, float fillAlpha = 0.16f);
// Values at their own times (in order; not a fixed step) as a filled line,
// scaled so `peak` fills the row. Parts of the line below `lowBelow` (a
// share of peak) are drawn in `lowColour` when it is set, such as health
// under 35% in Danger.
void TrackArea(const PullAxis& axis, float rowTop, float height, const int32_t* timesMs, const float* values,
               int count, float peak, ImVec4 colour, float fillAlpha = 0.16f, const ImVec4* lowColour = nullptr,
               float lowBelow = 0.0f);

// Covers the track from `fromMs` to its end, such as the part of a pull that
// hasn't played yet
void TrackScrim(const PullAxis& axis, int32_t fromMs, float top, float bottom, ImVec4 colour);

// A picked part of the track: a light fill with an edge at each end
void TrackRange(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom);

// Pressing on the track and dragging picks a part of it: the part shows
// while dragging, with its span in a pill over it. Released after at least
// `minSpanMs`, it is `picked`; a press that moves less is a `clicked` at
// `clickMs`.
struct RangePick {
    bool dragging = false;
    bool picked = false;
    bool clicked = false;
    bool hovered = false;
    int32_t fromMs = -1;
    int32_t toMs = -1;
    int32_t clickMs = -1;
};
RangePick RangeSelect(const char* id, const PullAxis& axis, float top, float bottom, int32_t minSpanMs);

// Dims the track outside `fromMs`..`toMs`, for a range being picked; drawn
// over what is on the track
void TrackDimOutside(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom);
// A plain fill of `fromMs`..`toMs`, drawn under what is on the track
void TrackFill(const PullAxis& axis, int32_t fromMs, int32_t toMs, float top, float bottom, ImVec4 colour);

// Picking a range on a scrub track (the caller fills and dims it): each
// edge has a handle on the rail at `railY`. Dragging an edge moves it (the
// range stays at least `minSpanMs` and the edges can't cross); dragging
// anywhere else draws a new range; a press that doesn't move is a click,
// which the caller uses to seek. Edges snap to `snapMs` and the playhead
// within 6 px. A press on the playhead's knob scrubs instead. While an edge
// is hovered or dragged its time shows in a pill whose bottom is at
// `pillBottom`. The caller draws the rail and playhead after it.
struct RangeEditResult {
    bool changed = false;
    bool dragging = false;
    bool clicked = false;
    bool scrubbing = false;
    int32_t clickMs = -1;
    int32_t scrubMs = -1;
};
RangeEditResult RangeEdit(const char* id, const PullAxis& axis, float top, float railY, int32_t* fromMs, int32_t* toMs,
                          int32_t minSpanMs, const int32_t* snapMs, int snapCount, int32_t nowMs, float pillBottom);

// A lane's label at the left and its summary right-aligned before the
// track, with a rule under the row
void TrackLane(const char* label, const char* summary, const PullAxis& axis, float left, float right, float y,
               float height);

// --- Scrubbing a pull ---------------------------------------------------------------

// The pull's rail at `railY` with the played part, the playhead from `laneTop`
// through the rail, and a knob on it. Pressing anywhere from `laneTop` to the
// rail seeks there, and dragging scrubs; while hovered a line marks the mouse
// and its time shows in a pill whose bottom is at `pillBottom`. With
// `overMark` (the mouse is on an icon or mark the caller handles), a press
// that doesn't drag is reported as `clicked` instead of seeking.
struct ScrubResult {
    bool seek = false;        // move the playhead to `ms`
    bool dragging = false;    // a drag is under way
    bool started = false;     // the drag began this frame
    bool ended = false;       // the drag ended this frame
    bool clicked = false;     // a press and release over the caller's mark
    int32_t ms = 0;           // on the axis, 0..lengthMs
};
ScrubResult ScrubTrack(const char* id, const PullAxis& axis, float laneTop, float railY, int32_t nowMs, float pillBottom,
                       bool overMark);

// Icons at times along a lane, on rows `rowHeight` apart, each with a tick
// per time it stands for at the lane's foot and, when it stands for more
// than one, the count on its corner. Past ones dim. An icon on row -1 had no
// room: only its ticks are drawn, a little taller, and they answer the mouse
// for it. Returns the index under the mouse, or -1, with the hovered icon's
// (or tick's) rect in `hoveredMin`/`hoveredMax` when given.
struct LaneIcon {
    int32_t ms = 0;
    ImTextureID icon = ImTextureID{};
    int row = 0;
    const int32_t* ticksMs = nullptr;
    int tickCount = 0;
    // A preview of one kind of icon: the others faded to 28% with their
    // ticks muted, the picked ones ringed 1.5 px in TextPrimary 2 px out
    // and drawn after the rest
    bool faded = false;
    bool ringed = false;
};
int IconLane(const PullAxis& axis, float top, float rowHeight, int rows, float iconSize, const LaneIcon* icons, int count,
             int32_t nowMs, ImVec2* hoveredMin = nullptr, ImVec2* hoveredMax = nullptr);
// Rows for icons so none overlaps the one before it on its row by more than
// `overlap` pixels (a negative overlap keeps a gap); returns how many rows it
// took. With `maxRows`, a busy stretch stops growing there, and an icon with
// no room left gets row -1 and is drawn as its ticks alone.
int LaneRows(const PullAxis& axis, LaneIcon* icons, int count, float iconSize, float overlap, int maxRows = 0);
// How many icons LaneRows left without a row
int LaneOverflow(const LaneIcon* icons, int count);

// Times of one kind (a boss spell) close enough on the axis to share an icon:
// a time joins its kind's run while it is within `gapPx` of the run's last
// time, so a spell cast every few seconds across a long pull is one icon
// with a count, not a row of icons on top of each other. `timesMs` must be in
// order. Each run lists its times' indices, and runs come in order of their
// first time.
struct LaneRun {
    int32_t firstMs = 0;
    std::vector<int> members;
};
std::vector<LaneRun> LaneRuns(const PullAxis& axis, const int32_t* timesMs, const uint64_t* kinds, int count,
                              float gapPx);

// Marks pointing down at times, each with a line to `railY`: deaths. Marks
// closer than 6px drop a step rather than merge. Returns the index under the
// mouse, or -1.
int MarkLane(const PullAxis& axis, float top, float railY, const int32_t* timesMs, int count, ImVec4 colour);

// Practice: a window of time moving with the playhead. Casts to press come
// in from the right on the top row, with their keys; the player's presses
// land on the row under them, inside the on-time window or not.
enum class PracticeCastState {
    Coming,   // not reached yet
    Next,     // the next to press: ringed in the accent
    Matched,  // pressed on time
    Missed,   // its window passed without the press
};
struct PracticeCast {
    int32_t ms = 0;
    ImTextureID icon = ImTextureID{};
    const char* key = nullptr;   // drawn on the icon's corner
    PracticeCastState state = PracticeCastState::Coming;
};
struct PracticePress {
    int32_t ms = 0;
    const char* key = nullptr;
    ImVec4 colour = theme::TextMuted;   // the result's colour
    int32_t castMs = -1;                // the cast it matched, joined by a line; -1 for none
};
// `backMs` of the past and `aheadMs` to come, the playhead between. Each
// coming cast's on-time window (windowBeforeMs before to windowAfterMs after)
// is marked on the presses row.
void PracticeLane(ImVec2 min, ImVec2 max, int32_t nowMs, int32_t backMs, int32_t aheadMs, const PracticeCast* casts,
                  int castCount, const PracticePress* presses, int pressCount, int32_t windowBeforeMs,
                  int32_t windowAfterMs, const char* castsLabel, const char* pressesLabel);

// Lines joining a mark in one row to its match in another: from `fromMs` at
// `yFrom` to `toMs` at `yTo`
struct TrackLink {
    int32_t fromMs = 0;
    int32_t toMs = 0;
    ImVec4 colour = theme::TextMuted;
};
void TrackLinks(const PullAxis& axis, float yFrom, float yTo, const TrackLink* links, int count);

// A running difference as one line, the area to zero filled green above and
// red below, with gridlines at `gridStep` and their amounts at the left of
// the track. `bandFromMs`..`bandToMs` (when >= 0) is shaded behind it.
struct GapSeries {
    const int32_t* timesMs = nullptr;
    const double* values = nullptr;
    int count = 0;
    double gridStep = 0.0;
    int32_t bandFromMs = -1;
    int32_t bandToMs = -1;
};
void TrackGap(const PullAxis& axis, float top, float height, const GapSeries& series);
// A grid step for values between `low` and `high` that draws 3 to 5 lines
double GapGridStep(double low, double high);

// The band's "Next" readout: `label`, then the items in order from `min.x`
// to `max.x` on one line, each an icon, the name (elided at `maxName`) and
// the countdown; as many as fit, never part of one. Items at `soonMs` or
// under are drawn bright with a ring. With no items, `emptyText` after the
// label. Returns the index hovered (and its rect), and whether it was clicked.
struct NextCast {
    ImTextureID icon = {};
    const char* name = nullptr;
    const char* countdown = nullptr;   // formatted by the caller
    int32_t inMs = 0;
};
struct NextCastsResult {
    int hovered = -1;
    bool clicked = false;
    ImVec2 min;
    ImVec2 max;
    int shown = 0;
};
NextCastsResult NextCasts(const char* id, const char* label, const NextCast* items, int count, ImVec2 min, ImVec2 max,
                          float maxName, int32_t soonMs, const char* emptyText);
// How many of `items` NextCasts would fit in `width`
int NextCastsFit(const char* label, const NextCast* items, int count, float width, float maxName);

// The time under the mouse while it is over the track between `top` and
// `bottom`, else -1
int32_t TrackHoverMs(const PullAxis& axis, float top, float bottom);

// The hover line through every row between `top` and `bottom`
void TrackCursor(const PullAxis& axis, float top, float bottom, int32_t ms);

}  // namespace awlui
