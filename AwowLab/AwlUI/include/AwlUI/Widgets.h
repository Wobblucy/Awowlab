#pragma once

#include <cstddef>
#include <cstdint>

#include <imgui.h>
#include "AwlUI/Icons.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"

// AwlUI widgets: custom drawing on top of ImGui's interaction primitives
// (InvisibleButton for hit-testing and layout, IsItemHovered/Active for state,
// the window draw list for pixels).
//
// Each widget takes a label or id for its ImGui id, and draws a focus outline
// when IsItemFocused() so keyboard navigation matches the built-in widgets.
namespace awlui {

// Which edges of a menu and what opened it line up
enum class MenuAlign { Left, Right };

enum class ButtonVariant {
    Primary,     // reserved-accent fill; use for the CTA on a surface
    Secondary,   // neutral Surface2 fill; use for non-primary actions
    Ghost,       // no fill idle, subtle hover; use for chrome / toggles
    Danger,      // Danger-colored fill; destructive actions
    Link,        // text only, underlined on hover; links and quiet actions
};

enum class ButtonSize {
    Sm,   // 22px height, tighter padding
    Md,   // 28px height (default)
    Lg,   // 48px height, heading font; the main actions of a screen
};

// Returns true on click, like ImGui::Button. A zero size.x or size.y is
// sized to fit the label and padding.
bool Button(const char* label,
            ButtonVariant variant = ButtonVariant::Secondary,
            ButtonSize sizePreset = ButtonSize::Md,
            ImVec2 size = ImVec2(0, 0));

// The same with an icon before the label and, for buttons that open a menu,
// a chevron after it. `leading` may be null.
bool Button(const char* label,
            ButtonVariant variant,
            ButtonSize sizePreset,
            ImVec2 size,
            IconFn leading,
            bool trailingChevron = false,
            const char* shortcut = nullptr);
// `shortcut` is a key drawn after the label in small figures ("Enter"), for
// the button a key presses

// The width Button would give itself for this label, for laying out a row
// before drawing it
float ButtonWidth(const char* label,
                  ButtonSize sizePreset = ButtonSize::Md,
                  bool hasIcon = false,
                  bool trailingChevron = false,
                  ButtonVariant variant = ButtonVariant::Secondary,
                  const char* shortcut = nullptr);

// Two Secondary buttons sharing `width`: side by side, or stacked when either
// label is wider than half the width minus 24. Returns 0 or 1 for the one
// clicked, -1 for neither.
int ButtonPair(const char* labelA, bool enabledA,
               const char* labelB, bool enabledB,
               float width);

// A small status at a footer's edge: a muted label, its state in
// `stateColour`, and an optional figure after it, all one click target that
// returns true when clicked. `pos` is its left edge and the line's middle.
bool StatusItem(const char* id, const char* label, const char* state, ImVec4 stateColour, const char* figure,
                ImVec2 pos);
float StatusItemWidth(const char* label, const char* state, const char* figure);

// A key name drawn as a key, for shortcuts shown in the UI ("Esc")
void Keycap(const char* text);
// The width Keycap draws
float KeycapWidth(const char* text);

// A link that leaves the app, with an outward arrow after it. Returns true
// on click; opening the address is the caller's job. The tooltip is usually
// the address itself.
bool ExternalLink(const char* label, const char* tooltip);
float ExternalLinkWidth(const char* label);

// Square icon-only button (close, lock, chevron). `glyph` is a short string
// centred in the button.
bool IconButton(const char* id,
                const char* glyph,
                ButtonVariant variant = ButtonVariant::Ghost);

// Returns true on the frame the state changes.
bool Checkbox(const char* label, bool* v);

// A player's transport button. Play and Pause are 40 wide, the skips 28;
// `primary` draws it in the accent (the next thing to do).
enum class Transport { Back, Play, Pause, Forward };
bool TransportButton(const char* id, Transport kind, bool primary, bool enabled, const char* tooltip);

// An on/off choice as a chip: a check and the label when on, an empty box
// when off, and the key that toggles it in a keycap after (null for none)
bool ChipToggle(const char* label, const char* key, bool* value, const char* tooltip);
float ChipToggleWidth(const char* label, const char* key);

// Pill switch, for options that toggle a mode (auto-freeze, click-through)
// rather than filter-style flags.
bool Toggle(const char* label, bool* v);
// The width Toggle takes, for placing it before drawing
float ToggleWidth(const char* label);

// Slider with the label and current value on a row above the track.
// Returns true on the frame the value changes.
bool SliderFloat(const char* label, float* v, float lo, float hi,
                 const char* fmt = "%.2f");
bool SliderInt(const char* label, int* v, int lo, int hi,
               const char* fmt = "%d");

// A slider on one line, for the value column of a form row: the track, then
// the value at the right in small figures, the unit part of `fmt`. The value
// column is as wide as the wider of `lo` and `hi` formatted, so tracks in a
// form line up. Double-click the value to type one in (Enter keeps, Esc drops).
// With the keys: Left/Right step, Shift+Left/Right ten steps, Home/End the
// ends, Delete puts back `resetTo` when there is one. Returns true on the
// frames the value changes; typed values are clamped to lo..hi as well.
struct SliderSpec {
    float lo = 0.0f;
    float hi = 1.0f;
    float step = 0.0f;               // 0: a hundredth of the range; SliderInt never steps under 1
    const char* fmt = "%.1f";        // formats a float, for SliderInt too: "%.0f px", "%.1f yd", "%.0f%%"
    float width = 0.0f;              // the track and the value; 0: the room left on the line
    const float* resetTo = nullptr;  // the default, for Delete
    const char* tooltip = nullptr;   // shown on hover of the track or the value
};
bool SliderFloat(const char* id, float* v, const SliderSpec& spec);
bool SliderInt(const char* id, int* v, const SliderSpec& spec);
// How wide the value column is for this spec, for laying out before drawing
float SliderValueWidth(const SliderSpec& spec);

// A small drawing for a menu row, a combo item or a menu's subject: `kind`
// says which of a set (a marker, a shape), `colour` what it is drawn in
using GlyphFn = void (*)(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour);

// Combo box shaped like a Secondary button with a chevron. `current` is a
// 0-based index into `items`. Returns true when the selection changes.
bool Combo(const char* label,
           int* current,
           const char* const items[],
           int count);

// The same drawn as a Secondary button with an icon before the current item
// and a chevron after it; the list opens under it, right edges lined up.
// `id` is not shown.
bool Combo(const char* id,
           int* current,
           const char* const items[],
           int count,
           IconFn leading);

// A choice from a list, closed as a Secondary face with the current item and
// a chevron, open as a menu like every other (28px rows, a check on the
// current one). Items can say what choosing them does (their tooltip in the
// list, and the closed combo's tooltip while chosen), be disabled with a
// reason, or be captions that head a group ("Built in", "Custom models").
// Keys: Enter or Space opens; Up/Down skip captions and disabled rows; Enter
// picks; Esc closes and keeps the old choice; a letter jumps to the next item
// starting with it. The overloads above draw through this one.
struct ComboItem {
    const char* label = nullptr;
    const char* detail = nullptr;   // what choosing it does
    bool enabled = true;
    const char* reason = nullptr;   // why it can't be chosen, at the row's right
    const ImVec4* colour = nullptr;
    bool caption = false;           // a heading in the list; not a choice
    // What the item draws, before its label in the list and before the
    // current item on the closed combo
    GlyphFn glyph = nullptr;
    int glyphKind = 0;
    ImU32 glyphColour = 0;          // 0: the label's colour
};
struct ComboSpec {
    float width = 0.0f;             // 0: the widest item; the list is never narrower than the combo
    IconFn leading = nullptr;       // an icon before the current item
    const char* tooltip = nullptr;  // when the current item has no detail
    MenuAlign align = MenuAlign::Left;   // which edges of the combo and its list line up
};
bool Combo(const char* id, int* current, const ComboItem* items, int count, const ComboSpec& spec = {});
float ComboWidth(const ComboItem* items, int count, const ComboSpec& spec = {});

// Flat segmented tab strip, split equally across the available width.
// Returns true when the selection changes.
bool TabBar(const char* id,
            int* current,
            const char* const items[],
            int count);

// --- Menus ---------------------------------------------------------------------
// One look for every popup menu: 4px padding pushed by the menu itself (so a
// caller's style can't leak in), 28px items with a hover band, a check for
// the current choice, a Danger style for destructive items.

// Opens under the item just drawn, left edges lined up, or right edges for
// an opener on the right of the window. EndMenuPopup only when it returned
// true.
bool BeginMenuPopup(const char* id, MenuAlign align = MenuAlign::Left);
// The same under a rectangle of the caller's, for an opener that isn't the
// last item
bool BeginMenuPopup(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, MenuAlign align);
// The same above the rectangle, for an opener along the bottom of the window
bool BeginMenuPopupAbove(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, MenuAlign align);
void EndMenuPopup();

enum class MenuItemStyle { Normal, Danger, External };

// One entry. A disabled one still shows `tooltip`, which should say why.
// `colour` (may be null) colours the label, for choices that carry one.
bool MenuItem(const char* label, const char* shortcut = nullptr, bool enabled = true,
              const char* tooltip = nullptr, MenuItemStyle style = MenuItemStyle::Normal,
              bool checked = false, const ImVec4* colour = nullptr);
void MenuSeparator();
void MenuCaption(const char* text);
// A caption in a colour of its own (null: the usual), with a small figure at
// the right (may be null), such as a player's name over their menu
void MenuCaption(const char* text, const ImVec4* colour, const char* figure);
// One of a set of choices, a ring before it filled for the one chosen, and a
// small figure at the right (may be null), such as the span a time covers
bool MenuRadio(const char* label, bool selected, const char* figure = nullptr, bool enabled = true);
// An entry with a chevron that opens a menu beside it while hovered; it
// opens to the right, or to the left at the window's edge, and moves up to
// stay on screen. Draw its entries and call EndSubMenu only when it returned
// true.
bool BeginSubMenu(const char* label, bool enabled = true);
void EndSubMenu();

// --- Context menus -------------------------------------------------------------
// The menu a right-click opens: one look for every subject (a player, a spell,
// a spot on the map, a placed note). Built from the same rows as the menus
// above; inside a context menu the labels indent under the subject's line,
// checks sit at the left, and choosing anything closes the whole menu.
//
// A context menu opens when the right button comes up where it went down
// (within 4 px), so a right-drag can still turn the camera.

// True on the frame the last item, or the rectangle, was right-clicked that
// way: record the subject, then OpenContextMenu
bool ContextMenuOnItem();
bool ContextMenuOnRect(ImVec2 min, ImVec2 max);

// Opens the context menu `id` at `at` (usually the mouse). It may be opened
// in one window and drawn in another: the id is global, not per window.
// `upward` puts it above the point, for a menu opened from the band along
// the bottom.
void OpenContextMenu(const char* id, ImVec2 at, bool upward = false);
// Draw its rows and call EndContextMenu only when it returned true. It sits
// 2 px right of and below its point, flips left near the right edge and
// opens upward when it would cross the bottom of the popup bounds.
bool BeginContextMenu(const char* id);
void EndContextMenu();
// While the menu is open, so its subject can be drawn "held"
bool ContextMenuHeld(const char* id);
// Closes the context menu `id` from outside it
void CloseContextMenu(const char* id);
// The area context menus keep inside, set each frame by a screen with a band
// along its bottom; without it, the window
void SetPopupBounds(ImVec2 min, ImVec2 max);

// A menu row with everything it can carry. A disabled row shows its
// `reason` at the right and `tooltip` on hover, and keys skip it.
struct MenuItemSpec {
    const char* label = nullptr;
    const char* shortcut = nullptr;   // "Enter", "R", "Ctrl+click"
    const char* figure = nullptr;     // a time or a count, left of the key
    const char* reason = nullptr;     // why it can't be used now ("Didn't die")
    const char* tooltip = nullptr;    // the whole reason, or more about the row
    MenuItemStyle style = MenuItemStyle::Normal;
    bool enabled = true;
    bool checked = false;             // a check before the label (context menus) or after it
    bool keepOpen = false;            // choosing it leaves the menu open (it asks a question there)
    const ImVec4* colour = nullptr;
    // A 16 px drawing in the check column (context menus) or before the
    // label (other menus), for a row that shows what it makes. A checked row
    // shows its check instead.
    GlyphFn glyph = nullptr;
    int glyphKind = 0;
    ImU32 glyphColour = 0;            // 0: TextSecondary
};
bool MenuItem(const MenuItemSpec& item);

// The first row of a context menu, naming what it is about: the name in
// `colour` (null: TextPrimary), an optional glyph before it, and a figure at
// the right in Caption, or in small figures when `figureMono`
struct MenuSubjectSpec {
    const char* name = nullptr;
    const ImVec4* colour = nullptr;
    const char* figure = nullptr;
    bool figureMono = false;
    GlyphFn glyph = nullptr;
    int glyphKind = 0;
};
void MenuSubject(const MenuSubjectSpec& subject);

// A submenu row with a figure left of its chevron (the current choice)
bool BeginSubMenu(const char* label, bool enabled, const char* figure);

// A row of drawn cells, one click each; returns the index clicked or -1.
// `current` is ringed. Each cell's name shows under the menu while hovered.
int MenuGlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int current = -1);

// Draw functions for MenuGlyphRow, GlyphRow and MenuSubject: `kind` is a
// theme::MarkerKind, an icons::ShapeKind, or an actor shape (ActorShape's
// order, icons::ActorShapeCount of them)
void MarkerGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour);
void ShapeGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour);
void ActorShapeGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour);

// Drawn choices in a row on a page, `cell` square each (0: theme::GlyphCell),
// on Surface2; the chosen one ringed 1.5 px in TextPrimary. The hovered or
// focused cell's name shows in Caption under the row. True when the choice
// changed. While a cell has the keys, Left/Right move the choice and
// Home/End go to the ends; `enabled` (may be null) greys cells that can't be
// chosen, and the keys skip them.
bool GlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int* current,
              float cell = 0.0f, const bool* enabled = nullptr);
float GlyphRowWidth(int count, float cell = 0.0f);
// The height GlyphRow takes, with the line for the name under it
float GlyphRowHeight(float cell = 0.0f);

// The same with more to say. With `nameCurrent` the line under the row
// names the chosen cell (TextMuted) while nothing is hovered or focused, so
// a form of glyph rows reads without knowing the drawings; the hovered or
// focused cell's name shows in TextSecondary. With a `wrapWidth` the cells
// flow onto as many lines as they need inside it, 4 apart, every cell drawn
// (none folded), and Up/Down move a line while a cell has the keys.
struct GlyphRowSpec {
    float cell = 0.0f;               // 0: theme::GlyphCell
    const bool* enabled = nullptr;   // per cell
    bool nameCurrent = false;
    bool showNames = true;           // false: no name line (the caller names the shape)
    bool disabled = false;           // the whole row greyed and not focusable
    float wrapWidth = 0.0f;          // 0: one line however long
};
bool GlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int* current,
              const GlyphRowSpec& spec);
// The height it takes for `count` cells, with the name line when it has one
float GlyphRowHeight(const GlyphRowSpec& spec, int count);
// How many cells go on one line
int GlyphRowPerLine(const GlyphRowSpec& spec, int count);

// A subject drawn "held" while its menu is open (not selected: no amber).
// An outline `outset` px outside a cell or icon, 1.5 px, on the current window.
void HeldOutline(ImVec2 min, ImVec2 max, float outset = 2.0f);
// A ring round a unit in the scene, over everything
void HeldRing(ImVec2 centre, float radius);
// The spot a map menu is about: a small ring with a dark halo and a dot
void SpotMark(ImVec2 centre);

// A label and a chevron that opens the menu `id` under itself; draw the menu
// with BeginMenuPopup(id) straight after. The label is cut to `maxWidth`
// (its tooltip then holds the whole of it). A Label role draws it in
// TextPrimary, any other in TextSecondary until hovered. True while the menu
// is open.
bool MenuButton(const char* id, const char* label, TextRole role, float maxWidth);
float MenuButtonWidth(const char* label, TextRole role, float maxWidth);

// A 28px Ghost button showing one of awlui's icons. `active` keeps the
// pressed look, for a button whose menu is open. The tooltip may be null.
bool IconButton(const char* id, IconFn icon, const char* tooltip, bool active);

// A 28px Ghost button with the copy icon. For two seconds after a click it
// shows a check in Success and `copiedTooltip` instead of `tooltip`. True on
// the click; the copying is the caller's.
bool CopyButton(const char* id, const char* tooltip, const char* copiedTooltip, bool enabled);

// A filter as plain text and a chevron. With *current at -1 it shows
// `placeholder`; the list's first entry is `anyLabel`, which sets -1. With
// no `anyLabel` one item is always chosen.
// `enabled` (may be null) disables items. `itemColours` (may be null) colours
// each item, in the list and when it is the one shown.
bool TextMenu(const char* id, const char* placeholder, const char* anyLabel, int* current,
              const char* const items[], int count, const bool* enabled = nullptr,
              const ImVec4* itemColours = nullptr);
float TextMenuWidth(const char* label);

// Tabs as words with a count after each ("Raid 112"), the open one
// underlined in ControlOn. `counts` and `enabled` may be null. With a
// `ruleWidth`, a rule runs under the row that wide, the open tab's line on it.
// Returns true when another tab is chosen.
bool CountTabs(const char* id, const char* const labels[], const char* const counts[], int count, int* active,
               const bool* enabled = nullptr, float ruleWidth = 0.0f);
float CountTabsWidth(const char* const labels[], const char* const counts[], int count);
float CountTabsHeight();

// A one-line field for narrowing a list, in the paste field's look. Returns
// true while the text changes.
bool SearchField(const char* id, char* buf, size_t size, const char* hint, float width);

// A one-line field for pasting a link into. Returns true on Enter, or as
// soon as something is pasted, with the text in `buf`.
bool PasteField(const char* id, char* buf, size_t size, const char* hint, float width);

// A plain line of text that does something when clicked, with a chevron
// at its right end, like an entry in the game's menus. A disabled one
// still shows its tooltip, which should say why.
// `selected` marks the row whose action is under way, such as the one
// that started a pick. `figure` (may be null) is a number shown before the
// chevron, such as how many things the action would affect.
// `tag` is a word on how far along it is, such as Alpha, next to the label
bool ActionRow(const char* id, const char* label, float width, bool enabled = true, const char* tooltip = nullptr,
               bool selected = false, const char* figure = nullptr, const char* tag = nullptr);

// Such a word by itself, its left edge at `leftMiddle`; returns its width
float WordTag(ImVec2 leftMiddle, const char* text);

// A small table of figures: a label at the left and right-aligned columns,
// each `right` from the table's left edge
struct MiniTableColumn {
    const char* label;
    float right;
};
void MiniTableHeader(const MiniTableColumn* columns, int count, float height);
// `active` lines are in full colour, the rest greyed out
void MiniTableRow(const char* label, const char* const values[], const MiniTableColumn* columns, int count,
                  bool active, float height);

// A small line graph of `count` values, oldest first, in min..max on an inset
// fill. `top` is the value at the top edge; `guide` draws a faint level line
// (a frame budget, say) when above 0. Draws only; nothing to click.
void Sparkline(ImVec2 min, ImVec2 max, const float* values, int count, float top, ImVec4 colour,
               float guide = 0.0f);

// A band over a list saying the user is choosing from it: what for, how,
// and a way out. Returns true when they cancel.
bool PickBar(const char* purpose, const char* instruction, const char* cancelLabel, float width, float height);

// A small label over a section with a rule running from it to the right
// edge, and an optional state at that end ("2 saved", "Not running")
void SectionCaption(const char* label, const char* state, ImVec4 stateColour, float width);

// A section of a form page (Settings): the name at heading size with a rule
// under it the full width, so the sections stand apart from their rows
void FormSection(const char* label, float width);

// Collapsible section header. Returns whether the section is open.
// EndSection must be called after every BeginSection, whether it returned
// true or false.
bool BeginSection(const char* label, bool defaultOpen = true);
void EndSection();

// Text in the monospaced font (gFontMono) when it is loaded, for numbers
// that need to line up in columns.
void TextNumber(const char* fmt, ...);

// Small spinner with an inline label, for work in progress such as a log
// re-parse. Advances the cursor like TextUnformatted.
void Spinner(const char* label, float radius = 8.0f);

// --- Choices and lists in forms --------------------------------------------------

// One choice from a short list, each row a ring, the label, and a muted
// detail after it (or under it when it doesn't fit). Disabled rows show their
// reason in Caption at the right. True when the choice changed. The list is
// one tab stop: Up/Down move the choice and skip disabled rows, Home/End go
// to the ends.
struct RadioItem {
    const char* label = nullptr;
    const char* detail = nullptr;
    bool enabled = true;
    const char* reason = nullptr;
};
bool RadioList(const char* id, const RadioItem* items, int count, int* chosen, float width);
float RadioListHeight(const RadioItem* items, int count, float width);

// A list of items as chips, each with a remove cross, then a field to add
// one and an Add button. Chips wrap; none fold away. Returns what happened;
// the caller changes its list. Chips are tab stops: Delete or Backspace on a
// focused chip removes it; Enter in the field adds.
struct TagListResult {
    int removed = -1;
    bool added = false;   // Enter in the field, or Add; the text is in `buf`
};
TagListResult TagList(const char* id, const char* const labels[], int count, char* buf, size_t size,
                      const char* hint, const char* addLabel, float width, const char* emptyText = nullptr);

// A colour as a swatch, SwatchSize square, radius 4, with a BorderStrong edge.
// A click opens a panel under it: rows of preset colours, the picker, a
// "#rrggbb" field, and a link back to the default when there is one. True
// in `changed` on the frames the colour changes (while dragging in the
// picker as well). Keys: Enter/Space opens; inside, the arrows walk the
// preset swatches, Enter takes one and closes, Esc closes and puts the
// colour back to what it was when opened.
struct ColourPreset {
    const char* label = nullptr;          // the row's caption: "Classes", "Roles", "Saved"
    const ImVec4* colours = nullptr;
    const char* const* names = nullptr;   // each swatch's tooltip (may be null)
    int count = 0;
};
struct ColourSwatchSpec {
    const ColourPreset* presets = nullptr;
    int presetCount = 0;
    const ImVec4* defaultColour = nullptr;   // offers `defaultLabel`; the swatch shows hatched when unset
    const char* defaultLabel = nullptr;      // "Use default"
    bool unset = false;                      // no colour of its own yet: the default shows, hatched
    bool alpha = false;                      // an opacity slider in the panel
    bool readOnly = false;                   // a swatch that only shows a colour (lists)
    const char* tooltip = nullptr;
    // Slots the user can save the current colour into, by right-click on an
    // empty one; drawn as a last row under `saveLabel`. The caller stores them.
    ImVec4* saveSlots = nullptr;
    int saveSlotCount = 0;
    const char* saveLabel = nullptr;
    const char* saveTooltip = nullptr;       // on an empty slot: "Right-click to save the current colour"
};
struct ColourSwatchResult {
    bool changed = false;
    bool reset = false;      // the default was picked
    int savedSlot = -1;      // the colour was saved into this slot
};
ColourSwatchResult ColourSwatch(const char* id, ImVec4* colour, const ColourSwatchSpec& spec = {});

// --- Spell icons ---------------------------------------------------------------

// A spell icon in one of the states the cooldown and aura panels show:
// ready (a 1.5 px TextPrimary edge at 60%), cooling (dimmed to 40% with the
// countdown on it), active (a Success edge and the stack count), or plain.
// A null texture draws a Surface3 square. Text on the icon is NumberSmall in
// white with a 1 px dark outline.
enum class SpellIconState : unsigned char { Plain, Ready, Cooling, Active };
struct SpellIconSpec {
    ImTextureID texture = {};
    float size = 32.0f;                // before Scale()
    SpellIconState state = SpellIconState::Plain;
    int32_t remainingMs = 0;           // the countdown while Cooling, or an aura's time left (0: none)
    int stacks = 0;                    // shown from 2
    bool dimmed = false;               // out of range, not visible
    const ImVec4* edge = nullptr;      // a border of the caller's colour (debuff type)
    // 0..1 still to cool while Cooling: a dark wedge from 12 o'clock
    // clockwise over the icon at full colour, so it stays recognisable at
    // 22-30 px; below 0 the icon is dimmed to 40% instead
    float coolFraction = -1.0f;
    bool shortCountdown = false;       // "2m", "48", "9.4": fits icons under 32 px
};
struct SpellIconResult {
    bool hovered = false;
    bool clicked = false;
    bool tooltip = false;              // hovered long enough
    ImVec2 min;
    ImVec2 max;
};
// At the cursor, advancing it like an item
SpellIconResult SpellIcon(const char* id, const SpellIconSpec& icon);
// At a place, without moving the cursor (inside cells and lanes)
SpellIconResult SpellIconAt(const char* id, ImVec2 topLeft, const SpellIconSpec& icon);
// Icons in rows that wrap at `width`, `gap` apart (already scaled); every
// icon drawn. Returns the index under the mouse, or -1, and the height taken.
int SpellIconGrid(const char* id, const SpellIconSpec* icons, int count, float width, float gap, float* height);

// Centred block for panels with nothing to show: a large glyph, a headline,
// an optional hint and an optional action button. Returns true on the frame
// the button is clicked.
bool EmptyState(const char* id,
                const char* glyph,
                const char* headline,
                const char* hint = nullptr,
                const char* actionLabel = nullptr);

namespace detail {

// The last item has keyboard focus and the user is navigating by keyboard.
// After a mouse click the item keeps focus but shows no ring.
bool ItemShowsFocus();

// The keyboard focus ring every awlui widget draws: 2px of accent, 3px
// outside the item, its corners following the item's
void FocusRing(ImVec2 min, ImVec2 max, float radius);

// The cell whose name the last GlyphRow wrote under it (-1: none), and
// whether it was the chosen one named while nothing was pointed at
int GlyphRowNamed(bool* chosenOnly = nullptr);

// While the last item has keyboard focus, these keys act on it instead of
// moving the focus to the item beside it (a slider's arrows)
void ClaimKeys(const ImGuiKey* keys, int count);

// The box of a check: CheckboxBox square, on in ControlOn with a tick in
// Surface0, off in Surface2 with a BorderStrong edge. `mixed` (with `on`)
// draws a dash for a group that is partly on.
void CheckBox(ImVec2 min, bool on, bool hovered, bool enabled, bool mixed = false);

}  // namespace detail

}  // namespace awlui
