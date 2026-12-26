# UI capture

Debug builds can drive their own UI through a list of screens and save a PNG
of each. Use it to review the UI without clicking through it, and to show the
before and after of a UI change.

```
AwowLab.exe --ui-capture all --out C:\temp\ui
AwowLab.exe --ui-capture landing,meter__view-combo --out C:\temp\ui --size 1920x1080
AwowLab.exe --ui-capture --list
```

| Flag | |
|------|-|
| `--ui-capture <screens>` | `all`, or a comma-separated list of screen names and areas (an area is the part of a name before `__`, so `settings` runs every `settings__...` screen) |
| `--out <folder>` | Where the PNGs and `index.txt` go. Created if missing |
| `--size WxH` | Window size, 1600x900 when not given. The screen has to fit it |
| `--log <file>` | Combat log for the encounter and replay screens. Defaults to `tests/fixtures/combat/vexamus.txt`, found by walking up from the executable |
| `--dump-items` | Also writes `<screen>.items.txt`: every item ImGui drew, with its window, label and rectangle. This is how you find what a new screen should click |
| `--list` | Prints the screens and exits |
| `--ui-capture-cycles <count>` | Takes no screenshots. Opens the replay and returns to the landing page `count` times, building the replay from scratch each time the way the app does, and prints the process memory after each return (working set, private bytes, and in Debug the CRT heap). `--out` is optional; when given, the numbers also go to `cycles.tsv` there. Memory that keeps rising from one cycle to the next is something a replay leaves behind |

`index.txt` lists each screen, its file and a one-line description. The exit
code is 0 when every screen was saved; a screen that fails says why on the
console and in `awowlab_errors.log`, and the rest still run.

Only Debug builds have any of this. CMake defines `AWOWLAB_UI_CAPTURE` (and
`IMGUI_ENABLE_TEST_ENGINE`, which feeds it) for the Debug configuration only,
and every capture code path is inside `#if AWOWLAB_UI_CAPTURE`. A Release
build ignores the flag.

## What a run does not touch

- Settings start from first-run defaults and are never saved
  (`SettingsCache::initializeWithoutFile`). UI scale is 1.0 and the language
  English unless a screen changes it for itself.
- `imgui.ini` is neither read nor written, so windows open at their default
  positions.
- No network, no sign-in, and the WarcraftLogs cache is never read: the
  landing page is given an empty report cache. Screens that need a report
  (fight selector, Play Along, comparisons) are not captured yet.
- The clipboard is replaced with an empty one, so a dialog that prefills from
  it, or a button that copies to it, leaves yours alone.
- The real mouse and keyboard are cut off; every input comes from the screen
  table.

## How it stays the same from run to run

Every screen starts from one state, whether it runs alone or after others:
open popups closed, window stacking, scroll, tab and section state reset,
panels back to the default layout, the selection and camera restored, the
replay paused 30% into the fight. ImGui runs on a fixed time step, and its
clock is set per screen so anything that pulses is caught on the same phase.
Before each capture it draws a few frames and waits for spell icons that are
still loading. The debug-only overlays (frame profiler, floor coordinates)
are hidden so screenshots match what a Release build shows.

Running the same screens twice gives identical files, with one exception:
`replay__error-popup` lists the time the example error was logged.

The art comes from the build's `PNG` folder. Without spell icons, icons show
as grey squares; that is the only difference between a fresh checkout and a
full install.

## Adding a screen

Screens live in one table in `AwowLab/Core/UiCapture.cpp` (`screenTable()`).
Each row is a name, a description, the stage it starts from (`Landing`,
`Encounters` or `Replay`) and a list of steps:

```cpp
{"meter__time-combo", "Meter 1, time mode picker open",
 Stage::Replay, viewMenu("menu.meter_1") + click("##TimeMode1", "Meter 1")},
```

| Step | |
|------|-|
| `clickKey(key, window)` | Clicks the item whose text is the localisation string for `key`. Prefer this: it keeps working when the English text changes |
| `click(text, window)` | Clicks by English text, or by the full label (`"##TimeMode1"`) for items without visible text. `"Name*"` matches any label starting with `Name` |
| `rightClick(text, window)` | Same, right button |
| `hover(text, window)` | Leaves the mouse over an item, for sub-menus that open on hover |
| `clickPoint(fn)` / `rightClickPoint(fn)` | Clicks a screen position, for the map. `playerOnMap` and `emptyMapSpot` are provided |
| `scroll(text, wheel, window)` | Turns the mouse wheel over an item |
| `press(ImGuiKey_F1)` | Presses a key |
| `focus(window)` | Brings a window to the front |
| `call(fn)` | Anything else, run between frames |
| `viewMenu(key)`, `toolsMenu(key)`, `settingsPage(key)` | Open a panel the way its menu does |

`window` is optional and matches part of the window name, which helps when
the same text appears twice (the menu bar's "Settings" and the Settings
window). Steps join with `+`.

To find what to click, run the screen that gets you closest with
`--dump-items` and read its `.items.txt`. Labels there are what `click`
matches. An item with an empty label can still be clicked by the label its
code passes to ImGui, since the capture mode hashes that the way ImGui does.

A step that changes state the reset does not cover (a panel left pointing at
a player, a setting toggled) affects the screens after it. Either reset that
state in the panel's `resetForCapture`, or put the screen at the end of its
stage, as the player right-click screens are.

## Adding a stage

A stage is a starting point plus the frame function that draws it
(`Driver::enterStage` and `Driver::frame`). A screen that needs a
WarcraftLogs report would add a stage that loads a cached report from a
fixture folder through `reportCache_` instead of the empty one, the same way
`Replay` loads the test combat log.

## Filming a session

`AWOWLAB_SESSION` plays a script of mouse and key steps in the real app and films it, off the screen, at 60 frames a second whatever the PC manages. It is in debug builds and in builds configured with `-DAWOWLAB_FILM_BUILD=ON`, never in the released app.

```
AWOWLAB_SESSION="script.txt|video.mp4|2560x1440|folder for logs"
```

`ffmpeg` has to be on the path. The logs folder replaces the player's own, so none of their logs can end up in the picture. Next to the video it writes `.marks.txt` (when each `mark` was), `.presses.txt` (when each click and key press was, to put their sound under the film), `.log`, and `.NAME.items.txt` for each `dump NAME`.

One step a line; `#` starts a comment:

| Step | Does |
|---|---|
| `wait MS`, `mark NAME`, `dump NAME`, `scale N` | Waits, notes the time, lists every label on screen, sets the interface scale |
| `move "Label" [in=window] [n=1] [x=] [y=] [ms=]` | Moves the mouse to something by its label; `*` at the end matches the rest |
| `to X Y [ms=]` | Moves to a spot of the window, 0 to 1 |
| `click [right]`, `drag DX DY MS [left]`, `wheel STEPS MS` | The mouse; `drag` holds the right button unless told otherwise, in window heights |
| `key NAME`, `hold NAME`, `release NAME`, `type "text"` | The keyboard |
| `until "Label"`, `gone "Label"`, `icons`, `pull MS` | Waits for something to appear, to go, for icons to load, or for a moment of the pull |
| `camera FILE`, `camera off` | Moves the camera along a path by the pull's clock: rows of `pullMs targetX targetY yaw pitch distance`, with Follow off |
| `walk on`, `press on`, `late MS`, `skip` | Play Along: follows the player, presses their casts, and gets the next one wrong |
| `record on/off`, `pointer on/off` | Stops and starts the film or the pointer |
