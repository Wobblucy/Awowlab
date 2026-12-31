#pragma once

#include <imgui.h>
#include "AwlUI/Icons.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include <cstdint>

// Building blocks every panel was drawing by hand: tooltips, cards, dialogs,
// progress, banners and tables. Strings come in already translated.
namespace awlui {

// --- Tooltips ----------------------------------------------------------------

// Standard tooltip on the last item: wraps at a fixed width, shown on hover.
void ItemTooltip(const char* text);

// A tooltip `width` wide with its top-right corner at `topRight`, so it
// sits beside what it describes instead of over it. EndRichTooltip only
// when it returned true.
bool BeginRichTooltipLeftOf(ImVec2 topRight, float width);

// For tooltips with more than one line of text (tables, spell details).
// Returns true while the last item is hovered; call EndRichTooltip only then.
bool BeginRichTooltip();
void EndRichTooltip();

// A "(?)" after the last item that shows `text` on hover
void HelpMarker(const char* text);

// The standard tooltip, shown now; for hover areas that aren't one item
void ShowTooltip(const char* text);

// A tooltip of several lines shown now, for hover areas that aren't one
// item. EndRichTooltip only when it returned true.
bool BeginRichTooltipNow();

// --- Layout ------------------------------------------------------------------

// Vertical space on the spacing scale (theme::SpaceS by default)
void Gap(float height = theme::SpaceS);

// Same line with a gap on the spacing scale
void SameLineGap(float width = theme::SpaceS);

// A raised panel with padding and rounded corners. EndCard after every
// BeginCard, whatever it returned. A zero height fits the contents.
bool BeginCard(const char* id, ImVec2 size = ImVec2(0, 0));
void EndCard();

enum class CardStyle {
    Raised,    // Surface1 fill and a subtle border
    Outline,   // no fill, a stronger border; for help and asides
};

// A card in a given style with its own padding (already scaled). EndCard
// after it the same way.
bool BeginCard(const char* id, ImVec2 size, CardStyle style, float padding);

// A strip across the available width with an icon and one line of muted
// text, for "nothing here yet" messages inside a page
void InfoStrip(IconFn icon, const char* text, float height);

// A 20px icon then a title, `height` tall, for the title of a section
void IconTitle(IconFn icon, const char* title, float height, bool enabled = true);

// A thin line across the available width with `gap` above and below it,
// measured from the bottom of the item before
void Divider(float gap);

// The next popup opens under the last item, right edges lined up (or left
// edges, for a row of menus read left to right)
void PopupBelowLastItem(bool alignRight = true);

// A small triangle pointing right from a window's right edge at `tip`, in
// the window's body colour with a border on its outer edges, so a window
// beside another can point at the row it is about. `height` is its base.
void PointerNotch(ImVec2 tip, float height);

// A popup holding a panel rather than a menu, `width` wide with `padding`
// round it. Open it with OpenMenu.
bool BeginPanelPopup(const char* id, float width, float padding);
// The same placed against a rect of the caller's: under it, or above it
// when there is more room above (a button on the band along the bottom),
// never taller than `maxHeight`. With MenuAlign::Right the right edges line up.
bool BeginPanelPopup(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, float width, float padding, float maxHeight,
                     MenuAlign align = MenuAlign::Right);
void EndPanelPopup();

// Names to pick from as chips that wrap at `width`; none fold away. Each
// chip is a dot in its colour (`colours` may be null) and the name, elided
// at `maxNameWidth`. Each chip is a tab stop; Enter picks it. Returns the
// index clicked, or -1.
int NameChips(const char* id, const char* const names[], const ImVec4* colours, int count, float width,
              float maxNameWidth = 110.0f);
float NameChipsHeight(const char* const names[], int count, float width, float maxNameWidth = 110.0f);

// A section title with a divider under it
void SectionHeading(const char* text);

// Centres what is drawn between them in the width left on the line, using
// the width it took last frame. EndCentered after every BeginCentered.
void BeginCentered(const char* id);
void EndCentered();

// --- Dialogs -----------------------------------------------------------------

// Dialogs open by id, like ImGui popups. BeginModal sizes the dialog to
// `preferredSize`, never larger than 90% of the window, centres it, and
// closes it on Esc. EndModal only when BeginModal returned true.
void OpenModal(const char* id);
bool BeginModal(const char* id, const char* title, ImVec2 preferredSize = ImVec2(0, 0));
void EndModal();
void CloseModal();

enum class ConfirmResult {
    None,       // still open, or not open
    Confirmed,
    Cancelled,
};

// A yes/no dialog opened with OpenModal(id). Destructive confirmations get
// the danger button.
ConfirmResult Confirm(const char* id,
                      const char* title,
                      const char* message,
                      const char* confirmLabel,
                      const char* cancelLabel,
                      bool destructive = false);

// --- Feedback ----------------------------------------------------------------

// Progress for work the user is waiting on. A negative progress shows a
// spinner instead of a bar. With a cancel label, returns true on the frame
// cancel is clicked.
bool ProgressCard(const char* title,
                  const char* message,
                  float progress,
                  const char* cancelLabel = nullptr);

// A one-line message across the available width. With a dismiss label,
// returns true on the frame it is dismissed.
bool Banner(Status status, const char* text, const char* dismissLabel = nullptr);

enum class BannerResult {
    None,
    Action,
    Dismissed,
};

// A 40px banner `width` wide with an optional action button and an optional
// dismiss button on the right. Either label may be null.
BannerResult Banner(Status status, const char* text, const char* actionLabel,
                    const char* dismissLabel, float width);

// --- Steps -------------------------------------------------------------------

enum class StepState {
    Todo,     // the next thing to do
    Locked,   // waits on an earlier step
    Done,
};

// A 20px numbered disc for a step in a short sequence; a check once done
void StepMarker(int number, StepState state);

// A step's marker and its text on one row `height` tall, the text cut to
// the width. Locked steps grey their text. `joinPrevious` draws a line up
// to the step row drawn before it in this window, this frame.
void StepRow(int number, StepState state, const char* text, TextRole role, float width,
             float height = 20.0f, bool joinPrevious = false);

// Why the control above can't be used yet, under it in muted text
void DisabledReason(const char* text);

// A note in a status colour across the available width, wrapped, for what
// an action just did
void StatusNote(Status status, const char* text);

// A row of compact marks in the given colours (packed like IM_COL32), one per
// thing counted, such as players coloured by class. Marks that don't fit
// `maxWidth` are left out and counted as "+N". Nothing is drawn for zero.
void ColourMarks(const uint32_t* colours, int count, float maxWidth);

// How tall `lines` rows of marks are, and how wide `count` marks in a line
// are. `compact` marks are for narrow lists, so a whole raid still fits.
float ColourMarksHeight(int lines, bool compact = false);
float ColourMarksWidth(int count, bool compact = false);

// A group's players as marks in two blocks of two lines: tanks over
// healers, then melee over ranged starting `leftWidth` further on, so a
// list's rows can line their blocks up. Each line is packed like IM_COL32.
struct GroupMarks {
    enum Line { Tank, Healer, Melee, Ranged, LineCount };
    const uint32_t* colours[LineCount] = {};
    int counts[LineCount] = {};

    bool empty() const { return counts[0] + counts[1] + counts[2] + counts[3] == 0; }
};

// Draws the blocks with their top-left at `pos`, every player shown
void DrawGroupMarks(ImVec2 pos, const GroupMarks& group, float leftWidth, bool compact = false);

// The gap between the two blocks
float GroupMarksGap();

// --- Disclosure --------------------------------------------------------------

// A row that shows and hides the section under it: a chevron, the label,
// and a muted summary of what is inside. The section eases open and shut
// and keeps itself in view while it opens. `open` is the caller's, so it
// can be kept as long as wanted.
//
// Returns true while any of the section shows; draw it then and call
// EndDisclosure. The hover fill reaches 6px past the row on each side, into
// the padding of the card around it.
bool BeginDisclosure(const char* label, const char* summary, bool* open);
void EndDisclosure();

// --- Fades --------------------------------------------------------------------

// A fade from one opacity of `colour` to another through a middle stop at
// `tMid` (0..1), top to bottom
void GradientV(ImDrawList* draw, ImVec2 min, ImVec2 max, ImVec4 colour,
               float a0, float aMid, float tMid, float a1);

// --- Tables ------------------------------------------------------------------

struct Column {
    const char* label;
    float width = 0.0f;          // 0 stretches
    bool sortable = true;
    bool defaultSort = false;    // sort by this column first
    bool descending = false;     // its first direction
};

// A scrolling table with headers, row stripes and sortable columns. A zero
// size fills the space left. EndDataTable only when it returned true.
bool BeginDataTable(const char* id, const Column* columns, int count, ImVec2 size = ImVec2(0, 0));
void EndDataTable();

// The sort the user picked, once per change: true with the column index and
// direction when the rows need re-sorting.
bool DataTableSortChanged(int* column, bool* ascending);

// A single row spanning the table for "nothing here" messages
void DataTableEmptyRow(const char* text);

// A header row where a column can show an icon instead of its name; the
// name is then its tooltip. Pass one icon per column, null for a column
// that shows its name as usual. Call in place of ImGui::TableHeadersRow.
void TableHeadersWithIcons(const IconFn* icons, int count);

// --- In-place questions and references ---------------------------------------

// A question asked where the thing it is about was drawn, `height` tall:
// a tinted band with a danger edge, the message, then a Danger button and a
// Ghost one. Esc answers no.
// When the question and its buttons don't fit on one line, the question
// wraps over its own lines with the buttons right-aligned under it. It is
// never shorter than InlineConfirmHeight, so a zero `height` takes that. The cancel button has the keyboard
// when it first shows, so Enter alone answers no.
ConfirmResult InlineConfirm(const char* id, const char* message, const char* confirmLabel, const char* cancelLabel,
                            float width, float height);
// The height InlineConfirm needs: 44 on one line, more when the question wraps
float InlineConfirmHeight(const char* message, const char* confirmLabel, const char* cancelLabel, float width);
// The same question inside an open menu, as wide as the menu; answering
// yes closes the menu
ConfirmResult MenuConfirm(const char* id, const char* message, const char* confirmLabel, const char* cancelLabel);

// A saved reference: the player's name in their class colour, a detail
// after it, and a figure at the right that gives way to a delete button
// while the line is hovered. `selected` marks the one in use.
struct ReferenceLineResult {
    bool clicked = false;
    bool deleteClicked = false;
};
ReferenceLineResult ReferenceLine(const char* id, const char* name, ImU32 nameColour, const char* detail,
                                  const char* figure, const char* deleteTooltip, bool selected, float width,
                                  float height);

// --- Strips under a bar ---------------------------------------------------------

// The band under a top bar: the bar's fill, a rule along the bottom, and a
// 3px bar down the left edge when `edge` isn't null. Draws only.
void BarStrip(ImVec2 min, ImVec2 max, const ImVec4* edge);

// One line of state in a BarStrip: a caption at the left margin, then from
// `contentX` a monospaced code, the status text and its extras, and buttons
// at the right ending with a close button. Any part may be left null.
struct StripButton {
    const char* label = nullptr;
    ButtonVariant variant = ButtonVariant::Secondary;
    const char* shortcut = nullptr;   // a key drawn inside, such as "Enter"
    bool enabled = true;
    const char* tooltip = nullptr;    // for a disabled button, why
    const char* doneLabel = nullptr;  // "Saved", "Copied": shown with a check in Success for 2 s after a click
};
// One StripButton at the cursor, Md: its label, or for two seconds after a
// click its done label with a check. True on the click.
bool StripButtonAt(const char* id, const StripButton& button);
// The width StripButtonAt takes, the wider of its label and its done label
float StripButtonWidth(const StripButton& button);
struct StripContent {
    const char* caption = nullptr;    // what the strip is about, at the left margin
    IconFn captionIcon = nullptr;     // drawn before the caption, 16 px
    ImVec4 captionIconColour = theme::TextSecondary;
    TextRole codeRole = TextRole::Number;   // the code's text, Number by default
    float contentX = 0.0f;            // screen x where the code starts
    const char* code = nullptr;       // monospaced, such as a report code
    const char* codeDetail = nullptr; // monospaced and muted after the code
    const char* status = nullptr;     // the sentence; elides first, whole in its tooltip
    ImVec4 statusColour = theme::TextSecondary;
    bool spinner = false;             // a spinner before the status
    const char* figure = nullptr;     // small figures after the status, such as a countdown
    const char* hint = nullptr;       // a dotted-underlined word after the status; its tooltip is the caller's
    const StripButton* buttons = nullptr;   // left to right
    int buttonCount = 0;
    const char* closeTooltip = nullptr;     // null: no close button
};
struct StripResult {
    int pressed = -1;        // index into buttons
    bool closed = false;
    bool hintHovered = false;   // draw the hint's tooltip now
};
StripResult StripLine(const char* id, ImVec2 min, ImVec2 max, float margin, const StripContent& content);

// A count in a bar that opens more about it: a Ghost button with an icon and
// the count, 28 tall. `flash` (0..1) fills it with `iconColour` at a quarter
// of that, for a count that just grew. True on click.
bool BarCountChip(const char* id, IconFn icon, ImVec4 iconColour, const char* count, const char* tooltip, float flash);
float BarCountChipWidth(const char* count);

// One logged line: its time with a category under it in a column on the
// left, the message wrapped beside them, `width` wide in all. Returns the
// height it took.
float LogLine(const char* time, const char* category, const char* message, float width);

// --- Task screens ------------------------------------------------------------------

// A screen that is one step of a task (picking a player, ruling spells, a
// comparison's result), framed like the home page: the bar across the top
// with the mark, the app's name and a trail of where the task has got to,
// and the footer with the Esc key and the screen's other keys.
struct Crumb {
    const char* label = nullptr;
    ImU32 colour = 0;   // 0: the usual colours
};
struct KeyHint {
    const char* key = nullptr;    // "Enter"
    const char* label = nullptr;  // "Choose"
};
struct TaskFrame {
    ImVec2 min;          // the content area, between the bar and the footer
    ImVec2 max;
    float margin = 0.0f;
    ImVec2 trailEnd;         // where the trail stops, in the middle of the bar
    int crumbClicked = -1;   // the first crumbs can be clicked to go back
};
// Begins a full-window screen; draw the content into [min, max], then call
// EndTaskFrame. `clickableCrumbs` of the crumbs, from the first, take clicks.
TaskFrame BeginTaskFrame(const char* id, const char* appName, const Crumb* crumbs, int crumbCount,
                         int clickableCrumbs, const char* escLabel, const KeyHint* keys, int keyCount);
void EndTaskFrame();

// The app's mark and name at `x`, centred on `midY`; returns where they end
float AppMark(float x, float midY, const char* appName);
// A trail of crumbs from `x`, the last in full colour; the first `clickable`
// take clicks (the one clicked goes in *clicked, else -1). Returns where it
// ends.
float CrumbTrail(float x, float midY, const Crumb* crumbs, int count, int clickable, int* clicked);

// The replay's bar across the top: the mark and the trail at the left; the
// caller draws its controls at the right inside [min, max], then calls
// EndSceneBar
struct SceneBarFrame {
    ImVec2 min;
    ImVec2 max;
    float margin = 0.0f;
    float trailEnd = 0.0f;   // where the trail stops; controls stay right of it
    int crumbClicked = -1;
};
SceneBarFrame BeginSceneBar(const char* id, const char* appName, const Crumb* crumbs, int count, int clickable);
void EndSceneBar();
float SceneBarHeight();

// Keys and what they do, as keycaps and captions, laid out leftwards from
// `right` and centred on `midY`. Returns where the leftmost one starts.
float KeyHintsRight(float right, float midY, const KeyHint* keys, int count);

// --- Bands over the scene -------------------------------------------------------

// An opaque band across the bottom of the window, over the 3D scene, for
// Play Along's practice: draw into [min, max] (inside the margins), then
// EndBottomBand
struct BandFrame {
    ImVec2 min;
    ImVec2 max;
    float margin = 0.0f;
};
BandFrame BeginBottomBand(const char* id, float height);
void EndBottomBand();
// The same band at `top`, for a strip under the scene bar
BandFrame BeginBand(const char* id, float top, float height);
void EndBand();

// The newest result in three lines: what happened in Medium in `colour`,
// the detail in Body, when in Caption. Any line may be null.
void ResultReadout(ImVec2 min, float width, const char* title, ImVec4 colour, const char* detail, const char* when);

// A score: the big figure in Heading with a caption after it, rows of
// label and figure (an optional note after the figure), and a line of
// counts under them
struct ScoreRow {
    const char* label = nullptr;
    const char* value = nullptr;
    const char* note = nullptr;
};
void ScoreBlock(ImVec2 min, float width, const char* figure, const char* caption, const ScoreRow* rows, int rowCount,
                const char* counts);

// A big countdown digit over the scene, centred on `centre`, with a line of
// text under it
void CountdownDigit(ImVec2 centre, const char* digit, const char* below);

// A player to pick: the name in its class colour, its realm muted, the
// spec, an optional tag ("You"), and while hovered or under the cursor an
// action button at the right. `cursor` marks the row Enter would take.
struct PlayerRowResult {
    bool clicked = false;     // anywhere on the row, or its action
    bool hovered = false;
};
PlayerRowResult PlayerRow(const char* id, const char* name, const char* realm, ImU32 nameColour, const char* spec,
                          const char* tag, const char* actionLabel, bool cursor, float width, float height);

// --- Ledgers of figures -----------------------------------------------------------

// A figure column, right-aligned, `width` wide. Columns sit from the right
// edge leftwards, 16 apart, in the order given read right to left: the last
// column is the rightmost.
struct FigureColumn {
    const char* label = nullptr;
    float width = 0.0f;
};

// Column labels over a versus table: `nameLabel` at the name column (x+112)
void VersusHeader(const char* nameLabel, const FigureColumn* columns, int count, float width, float height);

// One side of a comparison: who it is in a caption at x+12, the name in its
// colour at x+112 and a detail after it, then the figures
void VersusLine(const char* who, const char* name, ImU32 nameColour, const char* detail,
                const char* const figures[], ImVec4 figureColour, const FigureColumn* columns, int count,
                float width, float height);

// The difference line closing a versus table: each column's signed value and
// its percent, in that column's colour. A null value leaves the cell empty.
void VersusDifference(const char* label, const char* const values[], const char* const percents[],
                      const ImVec4 colours[], const FigureColumn* columns, int count, float width, float height);

// Two values on one scale: the label, the user's bar over the reference's,
// each with its figure, and an edge saying who is ahead. `scaleMax` sets the
// full bar; zero scales to the larger of the two. Takes its own height.
void PairBar(const char* label, double userValue, double referenceValue, const char* userText,
             const char* referenceText, ImVec4 userColour, bool userAhead, float width, double scaleMax = 0.0);

// One mark per pull of a session, oldest first: above a midline when ahead,
// below when behind, the length its share of `scalePercent`; a pull that
// wasn't compared is a hollow mark. `shown` is outlined. With `reading` the
// next slot spins. Marks shrink to fit `maxWidth`; when even that's too
// tight the oldest slide off the left. Starts at `pos` (left edge, middle).
struct PullDelta {
    float percent = 0.0f;
    bool compared = true;
};
struct PullDeltaResult {
    int hovered = -1;
    int clicked = -1;
    float width = 0.0f;   // what it took
};
PullDeltaResult PullDeltaStrip(ImVec2 pos, const PullDelta* pulls, int count, float height, float maxWidth,
                               float scalePercent, int shown, bool reading);

// Green when a difference went the good way, red when it went the other,
// plain when there is none
ImVec4 DeltaColour(double delta, bool higherIsBetter);

// How a total splits: a caption, one bar in proportion, then a legend entry
// per part. Drawn on one line from `leftMid` (its left edge, at mid height).
struct SplitPart {
    const char* label;
    double amount;
    ImVec4 colour;
};
void SplitBar(ImVec2 leftMid, const char* caption, const SplitPart* parts, int count, float barWidth);
float SplitBarWidth(const char* caption, const SplitPart* parts, int count, float barWidth);

// A line of a ledger: an optional icon, the text (elided; the whole text is
// its tooltip), then the figures each in its colour. With `go` a chevron at
// the right says the line leads somewhere; `cursor` marks the line the keys
// act on.
struct LedgerLineResult {
    bool hovered = false;
    bool clicked = false;
    bool rightClicked = false;
    bool doubleClicked = false;
    bool disclosureClicked = false;
    bool tooltip = false;      // hovered long enough for a tooltip
    bool checkToggled = false; // the line's check was clicked; the caller flips its value
    bool revertClicked = false;
    ImVec2 min;
    ImVec2 max;
};
LedgerLineResult LedgerLine(const char* id, ImTextureID icon, const char* text, const char* const figures[],
                            const ImVec4 colours[], const FigureColumn* columns, int count, float width, float height,
                            bool go = false, bool cursor = false);

// --- Rulings --------------------------------------------------------------------

// A table of things to give a role, such as a spec's spells: the name at
// x+44 after an icon, why the role was suggested, figure columns, the role as
// a menu cell, and the state (a Confirm button, or a check and "Ruled").
struct RulingLayout {
    const FigureColumn* figures = nullptr;
    int figureCount = 0;
    float role = 236.0f;    // the role cell's width
    float state = 100.0f;   // the state cell's width
    float key = 0.0f;       // a key cell after the state (Play Along's keys); 0 for none
};
void RulingHeader(const char* nameLabel, const char* whyLabel, const char* roleLabel, const RulingLayout& layout,
                  float width, float height, const char* keyLabel = nullptr);

// The key a row's spell is pressed with, for a layout with a key cell
enum class KeyCellState {
    Set,        // the keycaps
    Wanted,     // no key yet and one is needed: `text` in Warn, in a Warn box
    Capturing,  // waiting for a press: `text` in an Accent box
    Refused,    // a key that can't be used was pressed: `text` in Warn, still waiting
    Empty,      // no key and none needed: a dash
};
struct RulingKey {
    KeyCellState state = KeyCellState::Empty;
    const char* const* parts = nullptr;   // the keycaps when Set: "Shift", "3"
    int partCount = 0;
    const char* text = nullptr;           // "Set a key", "Press a key"
    const char* tooltip = nullptr;
};

struct RulingRowResult {
    bool roleClicked = false;
    bool confirmClicked = false;
    bool keyClicked = false;
    bool hovered = false;
    ImVec2 roleMin;   // the role cell, for the menu to open under
    ImVec2 roleMax;
};
RulingRowResult RulingRow(const char* id, ImTextureID icon, const char* name, const char* nameDetail, const char* why,
                          const char* const figures[], const RulingLayout& layout, const char* role,
                          const char* suggestedLabel, bool ruled, const char* confirmLabel, const char* ruledLabel,
                          bool cursor, float width, float height, const RulingKey* key = nullptr);

// --- Views in place of the list ----------------------------------------------

// The bar over a view that replaces the home list: a Ghost back button
// with a left chevron, a short rule, the view's title, and a rule along the
// bottom. Returns true when back was pressed. `right` (may be null) is text
// drawn at the bar's right end, such as a running count.
bool ViewBar(const char* backLabel, const char* title, const char* right, ImVec2 min, float width, float height);

// A form line: `label` in the label column, ruled underneath. Reserves the
// line and returns where its value goes: the value column's x, and the
// line's middle y.
ImVec2 FormRow(const char* label, float labelWidth, float width, float height);

// A form line with everything a settings or trigger form needs: a (?) for
// help, a hint or an error under the control, an indent for a row that
// belongs to the one above, and where the value came from ("Yours",
// "Default") with a link back to the inherited value. Widths are already
// scaled; zeros take the theme's.
struct FormRowSpec {
    const char* label = nullptr;
    const char* help = nullptr;         // a (?) after the label, its tooltip
    const char* hint = nullptr;         // Caption TextMuted, wrapped to the value column, under the control
    const char* error = nullptr;        // Danger, in the hint's place; the control is the caller's to mark
    const char* source = nullptr;       // "Yours", "From roles", "Default": a Caption tag after the label
    bool sourceIsUser = false;          // the tag in TextPrimary on Surface3; otherwise TextMuted, no fill
    const char* revertLabel = nullptr;  // "Use the role": a Link at the right end, shown while the row is
                                        // hovered or its control has the keys, only when sourceIsUser
    int indent = 0;                     // steps of 24 in, for a row that belongs to the one above
    float labelWidth = 0.0f;            // 0: theme::FormLabelWidth
    float height = 0.0f;                // 0: theme::FormRowHeight; grows by the hint or error line
    bool enabled = true;                // false: the label in TextDisabled
};
struct FormRowFrame {
    ImVec2 value;             // the value column's x and the control line's middle y
    float valueWidth = 0.0f;  // to the right end, less the revert link's room
    bool reverted = false;    // the revert link was clicked (reported on the frame after the click)
    bool hovered = false;
    ImVec2 min;               // the whole row
    ImVec2 max;
    ImGuiID id = 0;           // for BeginRowValue and EndRowValue
    const char* revertLabel = nullptr;   // set when the row offers the link
};
FormRowFrame FormRow(const FormRowSpec& row, float width);

// The control goes between these: the cursor is put at the value column,
// centred for a control `controlHeight` tall (0: ControlHeight), and put back
// under the row after. NextItemWidth is set to valueWidth. EndRowValue draws
// the revert link, after the control in tab order.
void BeginRowValue(const FormRowFrame& row, float controlHeight = 0.0f);
void EndRowValue();

// A file or folder in a form row: the path in Number, cut from the left so
// the end shows, a detail line under it in NumberSmall, an optional state at
// the right, and a button ("Change", "Choose...", "Browse"). True when the
// button is pressed; opening the dialog is the caller's. The full path is the
// tooltip when it is cut.
struct PathRowSpec {
    const char* label = nullptr;
    const char* path = nullptr;
    const char* detail = nullptr;
    ImVec4 detailColour = theme::TextMuted;
    const char* state = nullptr;
    ImVec4 stateColour = theme::TextSecondary;
    const char* buttonLabel = nullptr;
    ButtonVariant variant = ButtonVariant::Ghost;
    const char* emptyText = nullptr;   // shown muted when there is no path yet
    float labelWidth = 0.0f;           // 0: theme::FormLabelWidth
    float height = 0.0f;               // 0: theme::FormRowHeight, and 16 more with a detail line
};
bool PathRow(const char* id, const PathRowSpec& row, float width);
// The part of `path` that fits `maxWidth` in the Number role, cut from the
// left with an ellipsis so its end shows; the whole path when it fits
const char* PathTail(const char* path, float maxWidth, bool* cut);

// --- Sentences of controls ---------------------------------------------------------

// A sentence with controls in it, `width` wide: "When [Vexamus] casts [Arcane
// Orbs], draw an [8 yd] [circle]". Text parts and slots go in order; a part
// that doesn't fit starts the next line, lines 28 apart with text centred on
// the controls. A text part splits at spaces so it wraps word by word; a
// slot never splits. A slot reserves `slotWidth` and puts the cursor there:
// draw one inline control right after it.
void BeginSentence(const char* id, float width);
void SentenceText(const char* text, TextRole role = TextRole::Body);
void SentenceSlot(float slotWidth, float slotHeight = 0.0f);
void EndSentence();
// The height the sentence took last frame, for laying out under it
float SentenceHeight(const char* id);

// A sentence of controls from a translated template, so each language
// orders the slots its own way: "When {who} casts {spell}, draw {shape}
// {size} {place} for {time}." The text between slots goes through
// SentenceText. For each {name}, `slot` is called: it calls SentenceSlot
// with its control's width, draws the control and returns true. Returning
// false draws the slot as written, braces and all. A slot can hold another
// template (call SentenceTemplate's parts through ReplaceSlot first).
using SentenceSlotFn = bool (*)(std::string_view name, void* user);
void SentenceTemplate(const char* id, const char* tmpl, float width, SentenceSlotFn slot, void* user);

namespace detail {

// Laying out a sentence's parts without a frame: each part's width and
// whether it is a slot (true) or a word (false); a word's width includes
// no space. Words on one line are `space` apart, slots `gap` from what is
// beside them. Writes each part's line and x, returns how many lines.
struct SentencePlace {
    int line = 0;
    float x = 0.0f;
};
int LayoutSentence(const float* widths, const bool* slots, int count, float width, float space, float gap,
                   SentencePlace* out);

}  // namespace detail

// --- Buttons in a row ----------------------------------------------------------------

// Buttons on one line `width` wide, from StripButton specs: right-aligned,
// SpaceS apart, the first `leftCount` at the left end instead (Cancel at the
// left, Back / Next at the right). Returns the index pressed, or -1. Enter
// presses the Primary when the page has the keys and nothing is being typed
// in; Esc presses a button whose shortcut is "Esc". At most one Primary.
int ButtonRow(const char* id, const StripButton* buttons, int count, float width, int leftCount = 0);
float ButtonRowWidth(const StripButton* buttons, int count);

// --- Unit frames ---------------------------------------------------------------------

// One unit in a grid of raid frames or enemies, `size` big: a health bar in
// the unit's colour, the name cut to fit and centred on the bar, a power bar
// or a line of icons under it, a cross at the right when dead (the bar
// grey), the whole cell at 40% when faded. `selected` draws the 2 px Accent
// edge, `held` the HeldOutline. Each cell is a tab stop; Enter clicks it.
// The menu (ContextMenuOnRect on min/max) and the tooltip's body stay the
// caller's.
struct UnitCellSpec {
    const char* name = nullptr;
    ImVec4 colour = theme::TextSecondary;
    float health = 1.0f;            // 0..1
    float absorb = 0.0f;            // 0..1 past health, drawn hatched
    float power = -1.0f;            // 0..1, < 0 for no power bar
    ImVec4 powerColour = theme::Info;
    const SpellIconSpec* icons = nullptr;   // in place of the power bar
    int iconCount = 0;
    bool dead = false;
    bool faded = false;
    bool selected = false;
    bool held = false;
};
struct UnitCellResult {
    bool hovered = false;
    bool clicked = false;
    bool tooltip = false;
    int iconHovered = -1;
    ImVec2 min;
    ImVec2 max;
};
UnitCellResult UnitCell(const char* id, ImVec2 size, const UnitCellSpec& unit);

// --- Run steps -------------------------------------------------------------------

enum class RunState { Waiting, Running, Done, Failed };

// One step of a run, ruled underneath: a marker (its number while waiting, a
// spinner while running, a check when done, a cross when it failed), the
// title, a detail line, and at the right a figure ("9 of 24") and a time.
// A running step with `progress` in 0..1 shows a 2px bar along its bottom.
void RunStep(int number, RunState state, const char* title, const char* detail, const char* figure,
             const char* time, float progress, float width, float height);

// --- Loading -------------------------------------------------------------------

// What the app is doing while a screen loads, centred in the window: a
// title, the current step and a thin bar. A negative `progress` is
// unknown, shown as a short segment sliding along the bar.
void LoadingPanel(const char* title, const char* message, float progress);

// --- Setup check -------------------------------------------------------------

// How a setup step stands: done, needs doing, couldn't be told, or nothing
// to say
enum class SetupState { None, Good, Bad, Unknown };

// One step of a setup check, `height` tall and ruled underneath: its
// number, a title, a line of detail and, at the right, its state. When
// `code` is set, the `%s` in `detail` is drawn as a code chip holding it.
// `actionWidth` keeps that much room at the right end for a control the
// caller draws; the return value is where its top-left goes, centred on
// the step for a control `T::ControlHeight` tall.
ImVec2 SetupStep(int number, const char* title, const char* detail, const char* code, bool detailMono,
                 SetupState state, const char* stateText, float width, float height, float actionWidth);

// --- Motion ------------------------------------------------------------------

// Moves a stored value towards `target` a little each frame (exponential,
// frame-rate independent). Keyed by id; returns the current value.
float Animate(ImGuiID id, float target, float speed = 12.0f);

// For motion that doesn't go through Animate: says something moved this frame
void KeepAnimating();

// Whether anything moved this frame or the last. A screen that is idle
// otherwise can wait for input instead of drawing frames nobody sees change.
bool Animating();

inline float easeOutCubic(float t) {
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

}  // namespace awlui
