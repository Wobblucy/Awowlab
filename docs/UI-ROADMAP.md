# UI roadmap

The UI grew one feature at a time: each screen runs its own render loop, each
panel picks its own colours and sizes, and cross-panel behaviour is wired by
hand in `UIWindowManager`. This document describes the structure we are moving
to and the order of the work. It is a plan for the existing stack (GLFW,
Vulkan, Dear ImGui, `awlui`), not a rewrite in another toolkit.

The audit behind it counted 87 user-visible surfaces (55 windows, 17 modals,
15 popups), 13 separate screen loops, 645 literal colours in six palettes and
33 hard-coded window sizes. Five panels cannot be opened at all.

## Target architecture

Five layers, each depending only on the ones above it.

```
1. awlui: tokens, type, components          (look and behaviour of every widget)
2. ui::shared: formatting, names, tooltips  (one copy of each helper)
3. Panels: IPanel + PanelRegistry + docking (what the replay is made of)
4. App state: Selection + actions + services (how panels talk, where data work lives)
5. Shell: one loop, screens, modals, tasks  (how the app moves between screens)
```

### 1. awlui: tokens, type and components

`awlui` already has spacing, radius and surface tokens and the basic widgets.
It grows into the only place that decides how things look.

- **Colour roles**, not colours: text (heading, body, muted, disabled), status
  (success, warning, error, info), accent, surfaces, borders, and domain sets
  (spell schools, power types, class colours, chart series, buff/debuff). The
  landing, playback, WarcraftLogs dialog, power-type and class palettes move
  into it. Panels never write an `ImVec4` colour.
- **Type scale**: ship Noto Sans Medium and Noto Sans Mono next to Regular,
  render text with ImGui's FreeType backend, and add `awlui::Heading`,
  `Subheading`, `Body`, `Label`, `Muted`, `Number`. UI scale rebuilds the font
  atlas at the chosen size instead of stretching it with `FontGlobalScale`.
  No `SetWindowFontScale`, no `Fonts[n]` by index.
- **Icons**: one icon font (Lucide, ISC licence) loaded into the atlas, used
  through named constants.
- **Components** for what every panel currently builds by hand:
  `Modal`, `Confirm` (with a "destructive" variant), `ProgressCard` (progress,
  cancel, error), `Banner` (non-blocking messages), `HelpMarker` and a standard
  tooltip, `SpellTooltip`, `DataTable` (sortable columns, filter, empty state),
  `EmptyState` (already exists), `Card`, and layout helpers `Row`, `Stack` and
  `Gap` on the spacing scale.
- **Motion**: one small easing helper for hover, open and close, used by the
  components rather than per panel.

### 2. Shared UI helpers

One copy of each helper the audit found duplicated, in
`UIManager/include/UI/Shared/`:

| Helper | Replaces |
|---|---|
| `ui::format` time, duration, timestamp (extends `NumberFormatter.h`) | about 10 named functions and 15 inline `"%d:%02d"` formats |
| `ui::difficulty` name and colour, taking the id space (WoW or WarcraftLogs) | 4 separate maps, one of which mixes both id spaces |
| `ui::actors` class and spec names and colours, through `L()` | English names in `SpecializationColors.h` |
| `SpellTooltip` (icon, name, id, school, description) | about 10 hand-written spell tooltips |
| `FightList` built on `DataTable` | the encounter selector, WarcraftLogs fight picker, cached fights browser and reference picker tables |
| `PlayerAuraPanel` (buffs or debuffs by parameter) | `UIPlayerBuffPanel` and `UIPlayerDebuffPanel` |

### 3. Panels

- **`IPanel`**: id, title key, category, default dock slot, whether it needs a
  selected player, `render(PanelContext&)`. Panels take their data through the
  context (as the phase editor and the overlay-reused panels already do) and
  never reach for singletons.
- **`PanelRegistry`**: every panel registers once. The View menu, the
  visibility flags, persistence and the "Reset layout" command come from the
  registry, replacing the three visibility mechanisms and the 43 hand-held
  members in `UIWindowManager`.
- **Docking**: move to ImGui's `docking` branch (`v1.91.5-docking`, same API
  plus docking, maintained by ImGui's author). The replay gets a dock space
  and a default layout built with DockBuilder; Reset layout rebuilds it.
  Multi-viewport stays off.
- **Stable ids**: every window title is `L("key") + "###panel.id"`, so a
  language change keeps positions. One `imgui.ini`, at a set path, replaces the
  manual Save layout.
- A panel that needs a selection shows an `EmptyState` ("Select a player")
  instead of disappearing.

### 4. App state

- **`Selection`**: the selected actor, target, fight and time, in one object
  every panel reads. Replaces the hand-written fan-out to three meters and the
  per-panel copies.
- **Actions**: cross-panel requests (open breakdown, add a map note, jump to
  time, open replay from the report card) are queued actions handled in one
  place, replacing the static mailboxes in `SpellContextMenu` and
  `RaidNoteContextMenu`.
- **Services** own data work that now runs inside UI code: phase rule
  persistence, raid-note instance lookup, death collection, cache browsing and
  deletion, updater launch. Panels call services; services never draw.

### 5. Shell

- **One main loop.** `UIManager::run` drives a `Screen` state machine
  (Landing, Encounter selector, Fight picker, Replay, Play Along, Benchmark
  screens) with a back stack. The six `drawFrameWith*` variants become one
  `drawFrame`. The poll/resize boilerplate copied 15 times goes away.
- **Flows instead of `Application.cpp`.** The 2,300-line orchestrator splits
  into flow objects (local log, WarcraftLogs, Play Along, benchmark, baseline,
  snapshot) that push screens and start tasks. Mode flags on
  `BenchmarkSession` become explicit flow parameters.
- **Tasks.** Log scans, parses, WarcraftLogs downloads and package exports run
  on a worker thread with a shared progress, cancel and error model, shown by
  `ProgressCard`. Failures reach the user as a `Banner` on the screen they
  return to.
- **Modal stack** owned by the shell: one dimming, sizing, Esc and focus
  behaviour for every dialog. Full-screen loops posing as modals go away, and
  with them the nested-loop crash noted in `UIManager.cpp`.
- **Shortcuts** from one table that feeds the handlers, the menu hints and the
  F1 panel.

## Phases

Each phase ships on its own and leaves the app better than it found it.
Sizes: S is a day or two, M up to a week, L more.

### Phase 0: evidence (in progress)

- Debug-build UI capture mode: captures every screen, panel, tab, menu and
  dialog to PNGs at a fixed size.
- A baseline capture set, kept with the audit, to compare every later phase
  against.

### Phase 1: stop the bleeding (S)

- Remove the landing theme leak: `applyLandingTheme` overwrites the global
  style every frame on the pre-replay screens and is never undone, so the
  replay inherits it. Express the landing look as tokens scoped to the landing
  window; apply the app theme once.
- Ship Noto Sans Medium and Mono (the Benchmark headings already ask for them).
- Navigation traps: hiding the menu bar removes the only way back (replace with
  an auto-hide bar and a hotkey); Esc on the landing page quits without asking;
  "Change encounter" and F5 in a WarcraftLogs replay go to the landing page
  instead of the fight list; Reset layout cannot move open windows.
- Decide on the five unreachable panels (Creatures/Vehicles/Pets, Raid CD 2
  and 3, Aura debug, the Nameplate settings modal): expose or delete.
- Remove duplicates: UI scale (two ranges), Save/Reset layout, nameplate
  settings, the second Upcoming Boss Casts flag.
- Confirm destructive actions that don't ask yet (Reset layout, settings
  reset, mob weights reset, keybinds clear, annotation delete).

### Phase 2: foundations (M)

- Colour roles and the type scale in `awlui`; FreeType text; icon font.
- Components: `Modal`, `Confirm`, `ProgressCard`, `Banner`, `HelpMarker`,
  `SpellTooltip`, `DataTable`, layout helpers.
- Shared helpers from the table above.
- Sweep the worst files onto them, by folder: Play Along keybind modal and
  playback colours, AnnotationManager (most raw widgets and 202 sentence-style
  string keys), WarcraftLogs dialog, breakdown tables, the localisation gaps
  (about 107 literal strings).
- Checks that keep it that way: a test that fails on new `ImVec4(` colour
  literals or literal strings in widget calls outside `awlui`.

### Phase 3: panels and layout (L)

- Docking branch, `IPanel`, `PanelRegistry`, stable ids, one persistence path.
- Default dock layout for the replay; Reset layout rebuilds it.
- Empty states instead of vanishing panels.
- Settings hub as the only home for settings; features register sections.
- `FightList` for all four fight tables, sortable.

### Phase 4: state and services (M-L)

- `Selection` and actions; meters, breakdowns, raid frames and cooldown panels
  read the selection.
- Move data work out of `UIWindowManager` and panels into services.
- The report card can open the replay at a time (today its buttons do nothing).

### Phase 5: shell (L)

- Main loop and `Screen` state machine with a back stack.
- Fold the 13 loops in one at a time, starting with the progress screen and
  the fight pickers, then the benchmark screens, then Play Along.
- Worker-thread tasks with progress and cancel; errors as banners.
- Split `Application.cpp` into flows.

### Phase 6: screen redesigns (ongoing)

With the structure in place, redesign screens one at a time against captures:
the landing page grouped by task with one primary action per card; Benchmark
reachable from a replay; manual and auto annotations
as one map notes area; the death views (Deaths panel, breakout, recap,
meter view) as one.

## Rules for UI changes from now on

- Every UI change comes with before and after captures from the capture mode.
- Colours, sizes and text styles come from `awlui`; no literal colours, no
  pixel sizes outside tokens, no `SetWindowFontScale`.
- New widgets use `awlui`; new helpers go in `UI/Shared` if a second panel
  could use them.
- Every user-visible string goes through `L()` with a dotted key; every window
  id carries a `###stable.id`.
- Long work runs as a task with progress; errors are shown, not only logged.
- Destructive actions confirm.

## Later

- Raid note export to an in-game add-on (timed lines in MRT's note format).
  The first version was underdeveloped and was removed on 2026-11-03. Bring it
  back as a new design, not a restore of the old code.
