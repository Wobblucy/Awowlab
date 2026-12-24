#pragma once

#include "imgui.h"
#include "AwlUI/Components.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"

// Ledgers: rows of cells under column labels, laid out by the caller. A row
// takes the hover and the click; buttons and fields drawn inside it after
// BeginRow still get their own clicks.
namespace awlui {

struct RowState {
    bool hovered = false;
    bool clicked = false;
    bool cursor = false;   // the row the keys act on
    bool visible = true;   // false when scrolled out of sight: skip asking for its icon
    ImVec2 min;
    ImVec2 max;
};

// Starts a row at the cursor: its band for hover, or for `cursor` (the row
// the keys act on), with an accent edge. Draw cells, then EndRow.
RowState BeginRow(const char* id, float width, float height, bool cursor = false);
// The divider under the row; moves the cursor below it
void EndRow();

// Cells, at x measured from the row's left edge, centred on the row's height
void CellText(const RowState& row, float x, float maxWidth, TextRole role, const char* text);
void CellText(const RowState& row, float x, float maxWidth, TextRole role, const char* text, ImVec4 colour);
// A figure in the Number role, its right edge at `right`
void CellFigure(const RowState& row, float right, const char* text, ImVec4 colour = theme::TextPrimary);
void CellIcon(const RowState& row, float x, ImTextureID icon, float size);
// A check in a row's cell, its box centred on `x` from the row's left edge,
// in a 24 px square that takes the click (not the row). True when clicked
// or toggled with Space; the caller flips its value. A disabled one shows
// its tooltip, which should say why.
bool CellCheck(const RowState& row, const char* id, float x, bool value, const char* tooltip = nullptr,
               bool enabled = true);

// Where a row's value came from ("From roles", "Yours"), its right edge at
// `right` from the row's left edge: a Caption TextMuted tag, or for the
// user's own value a filled tag (TextPrimary on Surface3). While the row is
// hovered, a user's tag gives way to `revertLabel` as a link. True when the
// link is clicked, or Backspace is pressed while the row is the cursor.
bool CellSource(const RowState& row, float right, const char* source, bool isUser, const char* revertLabel);
// How wide the cell is: the wider of the tag and the link, so nothing moves on hover
float CellSourceWidth(const char* source, const char* revertLabel);

// Icons in a line from `pos`, 3 apart, stepping down to 12 and then
// overlapping to fit `maxWidth`. Every icon is drawn; none fold away.
void IconRun(ImVec2 pos, const ImTextureID* icons, int count, float maxWidth, float size);
float IconRunWidth(int count, float size);

// A signed difference as a bar in [min, max]: left of a centre tick when it
// went the worse way, right when better, |delta| / scaleMax of half the width
void DeltaBar(ImVec2 min, ImVec2 max, double delta, double scaleMax, bool higherIsBetter);

// A block under a row for its details: drawn content between Begin and End
// gets a Surface1 fill and a rule down its left edge
void BeginInset(const char* id, float width);
void EndInset();

// Column labels over a ledger at the cursor, a rule under them
struct ColumnLabel {
    const char* text = nullptr;
    float x = 0.0f;       // from the left edge; the right edge when `right`
    bool right = false;
};
void ColumnLabels(const ColumnLabel* labels, int count, float width, float height);

// One check: a tick when fine, a warn mark and edge when not; the title,
// a detail line (on the same line when `twoLines` is false), the figure at
// the right, and a link to where it is fixed
struct CheckLineResult {
    bool fixClicked = false;
    bool hovered = false;
};
CheckLineResult CheckLine(const char* id, bool fine, const char* title, const char* detail, const char* figure,
                          const char* fixLabel, bool twoLines, float width, float height);

// --- Meter lines ----------------------------------------------------------------
// Tighter than the versus tables: figure columns sit from the right edge
// leftwards, FigureGap apart, FigureInset in from the edge; the last column
// is the rightmost. The name stops 12 short of the first column.
inline constexpr float FigureGap = 10.0f;
inline constexpr float FigureInset = 6.0f;

// One line of a meter or a breakdown. Leave out what the line doesn't show.
struct LedgerLineSpec {
    ImTextureID icon = {};
    float iconSize = 20.0f;
    const char* text = nullptr;          // elided; the whole text is its tooltip when cut
    const char* tooltipText = nullptr;   // shown instead when cut ("Download-Blackhand")
    const char* tag = nullptr;           // Caption TextMuted after the text ("Yours")
    const char* detail = nullptr;        // TextMuted after the text when there is room (realm)
    int rank = 0;                        // > 0: NumberSmall TextMuted in a 24px column
    float barFraction = -1.0f;           // >= 0: a bar behind the line (meter)
    ImU32 barColour = 0;                 //   opaque, from MeterBarColour
    float footFraction = -1.0f;          // >= 0: a 2px bar along the foot (breakdown)
    ImU32 footColour = 0;
    const char* const* figures = nullptr;
    const bool* smallFigures = nullptr;  // per figure: NumberSmall TextSecondary instead of Number TextPrimary
    const ImVec4* figureColours = nullptr;  // per figure, in place of its usual colour (damage taken, healing)
    bool cursor = false;                 // selection: the hover fill and a 2px Accent edge
    bool held = false;                   // keep the hover look (its menu is open)
    bool ownTooltip = false;             // the caller shows a tooltip of its own; no cut-text tooltip
    float indent = 0.0f;                 // pet spells under their pet
    bool disclosure = false;             // a chevron before the icon
    bool open = false;
    // A 16 px check after the disclosure and before the icon. A click on the
    // box (or Space while the line is the cursor) sets checkToggled, not
    // clicked; the caller flips its value.
    const bool* checked = nullptr;
    bool checkMixed = false;             // with `checked` on: a dash, for a group that is partly on
    // Where the line came from ("Yours" / "From roles"): a tag cell left of
    // the figures. With sourceIsUser the tag is filled, and while the line
    // is hovered `revertLabel` takes its place as a link (Backspace too while
    // the line is the cursor). The cell is as wide as the wider of the two,
    // so figures don't move on hover.
    const char* source = nullptr;
    bool sourceIsUser = false;
    const char* revertLabel = nullptr;
};
LedgerLineResult LedgerLine(const char* id, const LedgerLineSpec& line, const FigureColumn* columns, int count,
                            float width, float height);
// Where LedgerLine starts the text of a line laid out like `line`, from the
// row's left edge, for the name's column label
float LedgerTextX(const LedgerLineSpec& line);

// Column labels right-aligned over figure columns, Caption TextMuted, a rule
// under them. `nameLabel` (may be null) goes at `nameX` from the left edge.
void FigureLabels(const char* nameLabel, float nameX, const FigureColumn* columns, int count, float width,
                  float height);
// Widens each column to its label, and to its sample figure when given (one
// per column, may be null), so translated labels never overlap
void FitFigureColumns(FigureColumn* columns, int count, const char* const sampleFigures[]);

// The total line under a meter, ruled above: the caption, the total in
// Number, the rate smaller after it, and the span at the right. Any but the
// caption may be null.
void LedgerFooter(const char* caption, const char* total, const char* rate, const char* span, float width);
float LedgerFooterHeight();

// A quiet 26px line on Surface2: a caption, the text, and a link at the
// right. Returns true when the link is clicked.
bool NoteLine(const char* id, const char* caption, const char* text, bool textMono, const char* linkLabel,
              float width);
float NoteLineHeight();

// Centred lines for an empty body: a headline, a hint under it and a link.
// Any may be null. Returns true when the link is clicked.
bool EmptyNote(const char* id, const char* headline, const char* hint, const char* linkLabel, ImVec2 min,
               ImVec2 max);

// --- Breakdown lines ------------------------------------------------------------

// Figures side by side in equal cells, each a caption over its value, with a
// divider between cells
struct StatCell {
    const char* label = nullptr;
    const char* value = nullptr;
};
void StatCells(const StatCell* cells, int count, float width);
float StatCellsHeight();

// A group's header inside a ledger: its name and count on Surface0, and its
// figures in the line's columns (Number for the first, NumberSmall after).
// A click on it opens or closes the group; returns true then.
bool LedgerGroup(const char* id, const char* label, int count, const char* const figures[],
                 const FigureColumn* columns, int figureCount, float width, float height, bool* open);

// How a total splits, as one thin bar in parts and a legend under it that
// wraps rather than clips. Parts with no share are left out. Hovering a part
// (in the bar or the legend) lifts it and fades the rest.
struct SharePart {
    const char* label = nullptr;
    double amount = 0.0;
    ImVec4 colour;
};
struct ShareStripResult {
    int hovered = -1;
    int clicked = -1;
};
ShareStripResult ShareStrip(const char* id, const SharePart* parts, int count, float width);

}  // namespace awlui
