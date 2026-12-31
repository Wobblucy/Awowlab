#pragma once

#include "imgui.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Theme.h"

#include <string>

// Placing things, reading keys and plain drawing for panels. Thin on purpose:
// most of these are one ImGui call, so a panel never has to call ImGui itself
// and every page reads and behaves the same way.
namespace awlui {

// The UI scale; every pixel size in a panel is multiplied by it
float Scale();
// Another scale for a picture that isn't the window's, for as long as it lives
class ScaleFor {
public:
    explicit ScaleFor(float scale);
    ~ScaleFor();
    ScaleFor(const ScaleFor&) = delete;
    ScaleFor& operator=(const ScaleFor&) = delete;

private:
    float was_;
};
// Seconds since the app started, for timers and fades
double Now();
// How long the last frame took, in seconds
float FrameSeconds();

// A page that fills the main window's work area, drawn on `background`
void BeginPage(const char* id, ImVec4 background);
void EndPage();
ImVec2 PageOrigin();
ImVec2 PageSize();

// Where the next item goes, in screen coordinates
ImVec2 Cursor();
void MoveTo(ImVec2 screenPos);
// Inside a scrolling area: relative to the top of its content
void MoveToInArea(ImVec2 pos);
// The next item on the same line, the usual gap after the last
void SameLine();
// The next item on the same line, `x` from the area's left edge
void SameLineAt(float x);
// The width of the next field or menu
void NextItemWidth(float width);
// Room left in the current area from the cursor
ImVec2 Available();
// Takes up space without drawing
void Reserve(ImVec2 size);
// A hit area with nothing drawn; true when clicked
// What the click driver calls the item before this one; nothing in a normal build
void NameLastItem(const char* name);
bool HitArea(const char* id, ImVec2 size, const char* says = nullptr);   // `says`: the words drawn over it

ImVec2 LastItemMin();
ImVec2 LastItemMax();
bool LastItemHovered();
bool MouseIn(ImVec2 min, ImVec2 max);
ImVec2 MousePos();
// The whole window's size, for placing things over the 3D scene
ImVec2 DisplaySize();
// The current window or one inside it has the keyboard
bool WindowFocused();
// A left click this frame, anywhere
bool MouseClicked();
// Gives the last item keyboard focus when its page first opens
void FocusLastItem();
// Puts the keyboard in the next field drawn
void FocusNext();
// True on the frame the current window or popup first shows
bool JustOpened();
// The next page drawn takes the keyboard
void FocusNextPage();

void PushId(const char* id);
// A stable id for a name, the same from any window, for Animate and the like
ImGuiID IdOf(const char* name);
void PushId(int id);
void PopId();

// Everything between the two is greyed out and ignores input when `disabled`
void BeginDisabled(bool disabled);
void EndDisabled();

// The gap between items placed one after another
void PushSpacing(ImVec2 spacing);
void PopSpacing();

// Text placed in the flow wraps `width` from the cursor
void PushWrapWidth(float width);
void PopWrapWidth();

// A window of its own that the user can move, resize and close (the
// replay's and the overlay's tools), first opened at `firstSize`. Its body
// is the content rect returned through `min`/`max`. Call EndToolWindow
// whatever this returns.
// A tool window centred in the area; `key` keeps its place under one id in
// every language (the title by default)
bool BeginToolWindow(const char* title, bool* open, ImVec2 firstSize, bool focus, ImVec2* min, ImVec2* max,
                     const char* key = nullptr);

// The frame every replay panel draws in: an opaque body under a 32px title
// row with collapse and close. Fixed puts it in the place the layout gives
// it and it can't be moved or resized (a drag says why); Free lets the user
// drag it by its title and resize it from its edges. Either way its title
// row stays inside ToolWindowArea.
enum class ToolWindowLayout { Fixed, Free };
struct ToolWindowSpec {
    const char* id = nullptr;        // stable: "###awl.meter1"; the title can change with the language
    const char* title = nullptr;     // already translated
    ImVec2 firstSize;                // Free: its size the first time
    ImVec2 minSize;
    ImVec2 placeMin;                 // Fixed: the place this frame; Free: where it starts the first time
    ImVec2 placeMax;
    ToolWindowLayout layout = ToolWindowLayout::Free;
    bool* open = nullptr;            // null: no close button
    bool collapsible = true;
    const char* lockedTip = nullptr; // Fixed: shown when the title is dragged
    bool focus = false;              // bring it to the front this frame
};
struct ToolWindowFrame {
    bool shown = false;              // false when collapsed: skip the body
    bool collapsed = false;
    ImVec2 min;                      // the body
    ImVec2 max;
};
ToolWindowFrame BeginToolWindow(const ToolWindowSpec& spec);
// True between a tool window's Begin and End. A tool window's body is
// Surface1 already, so rows drawn in it hover in Surface2 (see RowHover).
bool InToolWindowBody();
// The fill of a hovered row: Surface2 in a tool window, Surface1 on a page
ImVec4 RowHover();
// Whether a frame is collapsed, by its id, for a layout working out heights
bool ToolWindowCollapsed(const char* id);
// Folds or unfolds a frame by its id, as its chevron does, for a layout that
// makes room for another panel
void SetToolWindowCollapsed(const char* id, bool collapsed);
// The title row's height
float ToolWindowTitleHeight();
// Where frames may sit: between the replay's bar and band, set each frame
void SetToolWindowArea(ImVec2 min, ImVec2 max);
ImVec2 ToolWindowArea(ImVec2* max);
void EndToolWindow();
ImVec2 ToolWindowSize();
// Forgets where the user put a window (by its id, "###awl.meter1"), so it
// opens in its first place again; saved with the other places
void ForgetWindowPlace(const char* id);

// A plain opaque box over the scene, for what no tool window's title row
// fits: a line about what is shown, a panel that hangs from the bar. Draw
// into [min, max]; EndSceneBox after it.
void BeginSceneBox(const char* id, ImVec2 min, ImVec2 max, float rounding = theme::RadiusCard);
void EndSceneBox();

// Text size: the steps offered, and setting one. The size is the layout
// scale (Scale() reads it back), so text, controls and gaps grow together.
constexpr float kUiScaleSteps[] = {0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f};
constexpr int kUiScaleStepCount = static_cast<int>(sizeof(kUiScaleSteps) / sizeof(kUiScaleSteps[0]));
// The step a scale is, or -1 when it is between steps (an older saved value)
int UiScaleStepIndex(float scale);
// The nearest step to a scale
float NearestUiScale(float scale);
// Sets the text size. The app saves it and rebakes the fonts at that size
// once it stops changing.
void RequestUiScale(float scale);
// The seven steps as tabs ("90%" ... "200%"); true when one was picked, which
// has then been requested
bool UiScaleTabs(const char* id);

// A clipped area of the page, scrolling with the wheel when its content is
// taller; `scrollbar` shows the bar as well
void BeginArea(const char* id, ImVec2 size, ImVec2 padding = ImVec2(0.0f, 0.0f), bool scrollbar = false);
void EndArea();
float AreaScroll();
void SetAreaScroll(float y);
float AreaHeight();
// Scrolls so the cursor's line sits at `ratio` of the area's height
void ScrollToCursor(float ratio);
// Scrolls as little as it takes to see all from `top` (as Cursor() gave it)
// to the cursor, or its beginning when it is taller than the area
void ScrollIntoView(float top, float margin);
// A fade over the area's bottom edge while there is more below
void FadeAreaBottom(float height, ImVec4 colour);

// A popup menu or dialog; drawn with BeginMenuPopup and friends
void OpenMenu(const char* id);
// Where the next popup opens: `pivot` (0..1 each way) of it at `pos`, for a
// popup lined up with something other than the last item
void PlaceNextPopup(ImVec2 pos, ImVec2 pivot);
bool AnyMenuOpen();
bool MenuOpen(const char* id);
// Closes the popup being drawn, from inside it (a pick made in a panel popup)
void CloseMenu();

// The keyboard belongs to the page: no menu open, nothing being typed into
// or dragged, and no key being taken for a binding. Every page key goes
// through this.
bool KeysFree();

// Taking a key for a binding: the next key pressed, with the Ctrl, Shift and
// Alt held as it went down. Call every frame while waiting; page keys are off
// meanwhile (KeysFree is false), so Enter or a number key can't also act on
// the page. Esc cancels and Backspace clears; neither can be bound.
struct CapturedKey {
    ImGuiKey key = ImGuiKey_None;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
};
enum class KeyCapture { Waiting, Bound, Cleared, Cancelled, Refused };
// `refused` keys are turned away with any modifiers; `which` says which one
KeyCapture CaptureKey(CapturedKey* out, const ImGuiKey* refused, int refusedCount, ImGuiKey* which);
bool KeyPressed(ImGuiKey key);
// The same, firing again while held only with `repeat` (the overlay's arrows
// fire once per press)
bool KeyPressed(ImGuiKey key, bool repeat);
bool EnterPressed();
bool ChordPressed(ImGuiKeyChord chord);
// A shortcut that works anywhere in the window
bool GlobalShortcut(ImGuiKeyChord chord);
bool CtrlHeld();
bool ShiftHeld();
// Shift+F10 or the Menu key: open the context menu of what has the keys
bool MenuKeyPressed();

// The text on the clipboard, if any
std::string Clipboard();
// Puts text on the clipboard
void SetClipboard(const char* text);

// The mouse, for dragging something the app moves itself (the overlay's
// handle moves its OS window)
// Left button held
bool MouseDown();
// The last item is being pressed or dragged
bool LastItemActive();
// How far the mouse has moved since the left button went down; zero when it
// isn't dragging
ImVec2 MouseDragDelta();
enum class MouseShape { Arrow, Move, ResizeH, ResizeV, Text, Hand };
void SetMouseShape(MouseShape shape);
// A left click this frame on the window or an area inside it, not on any
// item (the overlay's drag from empty space). Ask after the window's items
// are drawn.
bool BackgroundClicked();

// The last item was clicked with the left button this frame
bool LastItemClicked();
// The last item is held and the mouse is dragging it with the left button
// (the minimap's pan)
bool LastItemDragged();
bool AltHeld();

// --- The scene behind the windows ----------------------------------------------
// The 3D view and the minimap read the mouse and keys themselves: picking,
// camera drags and the replay's hotkeys.

enum class MouseButton { Left, Right, Middle };
// Pressed this frame
bool MouseClicked(MouseButton button);
// Let go this frame
bool MouseReleased(MouseButton button);
bool MouseDown(MouseButton button);
// How far the mouse moved this frame
ImVec2 MouseMoved();
// The wheel this frame, positive away from the user; zero when still
float MouseWheel();
// The mouse is over a window, or a popup is open: the scene leaves the
// mouse alone
bool MouseOnUi();
// The mouse is over any window, popups and tooltips aside
bool MouseOverAnyWindow();
// A text field has the keyboard. The scene's keys stop while one does, but
// not merely because a panel has focus.
bool Typing();
// A control shows the keyboard focus ring, so Space presses that control
bool FocusRingShown();
// A key press for the row the keyboard is on (Space ticks it, Del deletes
// it). It is that row's alone: the scene doesn't see it this frame.
bool RowKeyPressed(ImGuiKey key);
// A key press for the scene. Unlike KeyPressed it isn't held back by an
// open menu or a key being bound; the caller checks KeysFree() or Typing().
bool SceneKeyPressed(ImGuiKey key, bool repeat = true);
// A key held down, for movement that runs while held; also the caller
// checks Typing()
bool SceneKeyHeld(ImGuiKey key);
// Asked for in every frame, this key is only the scene's: it doesn't move the
// focus ring from one control to the next
void KeepForScene(ImGuiKey key);
// The frame being drawn, counted from the start
int FrameNumber();
// Input came in since the last frame (keys, the mouse, the window), so the
// next frame can't be skipped
bool InputPending();

// Drawing by hand: on the current window, or straight onto the screen
// behind every window (labels and shapes over the 3D scene)
ImDrawList* DrawList();
ImDrawList* SceneDrawList();
// The font text is drawn in now, and a string measured in it
ImFont* CurrentFont();
ImVec2 TextSize(const char* text);
float TextLineHeight();
// The font atlas's size in pixels, for the memory log
ImVec2 FontAtlasSize();
// A texture as an item `size` big, so hover and click tests work on it
void ImageItem(ImTextureID texture, ImVec2 size);

// Indents what follows by `width` (already scaled), for flowing content.
// Every PushIndent needs its PopIndent.
void PushIndent(float width);
void PopIndent();

// Two areas side by side in the room left: a list on the left `leftWidth`
// wide (0: theme::PaneListWidth) and the rest on the right, a rule between
// them. Each scrolls on its own. With `resizable` the rule can be dragged
// (6 px grip, ResizeH cursor) and the width is remembered under `id`;
// Ctrl+Left/Right moves it 16 px while either side has the keys. Under 480
// px of room the panes stack instead: the list over the body, the list at
// most 40% of the height.
// Draw the left, call SplitPaneRight, draw the right, then EndSplitPane.
void BeginSplitPane(const char* id, float leftWidth = 0.0f, bool resizable = false, float minLeft = 140.0f,
                    float minRight = 240.0f);
void SplitPaneRight();
void EndSplitPane();
// The list side's width this frame (its height when stacked), for tests and
// for a caller laying out to it
float SplitPaneLeftSize(const char* id);

// Plain shapes on the current window
void FillRect(ImVec2 min, ImVec2 max, ImVec4 colour, float rounding = 0.0f);
void StrokeRect(ImVec2 min, ImVec2 max, ImVec4 colour, float rounding = 0.0f, float thickness = 1.0f);
void LineH(ImVec2 from, float width, ImVec4 colour = theme::BorderSubtle);
void LineV(ImVec2 from, float height, ImVec4 colour = theme::BorderSubtle);
void Line(ImVec2 from, ImVec2 to, ImVec4 colour, float thickness = 1.0f);
void DrawImage(ImTextureID texture, ImVec2 min, ImVec2 max, ImVec4 tint = ImVec4(1, 1, 1, 1));
ImVec4 ToColour(ImU32 colour);
ImU32 ToU32(ImVec4 colour);
// One of awlui's icons on the current window
void DrawIcon(IconFn icon, ImVec2 topLeft, float size, ImVec4 colour);
// A drawing of a set (a marker, a shape) on the current window, centred on
// `centre`; `draw` is a GlyphFn (Widgets.h)
void DrawGlyph(void (*draw)(ImDrawList*, ImVec2, float, int, ImU32), ImVec2 centre, float size, int kind, ImU32 colour);

}  // namespace awlui
