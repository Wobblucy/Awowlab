# Game Version Update Flow

What to run, in what order, when WoW ships a new patch and AwowLab needs to follow.

The short version: convert the DB2 files to text, find out which tables changed
shape, fix those, then rerun the generators and copy their output into
`AwowLab/data/` and `AwowLab/PNG/`.

## The one thing that will bite you

The text exports are **positional dumps**. Line 1 is `Layout: <hash>`, every line
after is `<id>: field,field,field,...` with **no column names**. Every tool reads
fields by index.

When Blizzard adds or removes a column, each index after it shifts. The file still
parses. The field count often does not even change. You get plausible, wrong
numbers and no error.

`Layout:` is the structure fingerprint that makes this detectable, so
`tools/db2_layouts.json` records the known-good hash per table per version, and
`python tools/db2_layouts.py --check <exports> --version <v>` compares a whole
export folder against it. Every script checks the tables it reads as well, and stops
on one it has no record of. **A layout check that fails is doing its job - never
work around it.**

The second trap is the build. A test realm and the launch are both "12.2", so a file
somebody forgot to make again looks like a fresh one. Each generator therefore notes
in `tools/data_builds.json` which game build its output came from (the export folder's
`build.txt`, which Step 1 writes) and the file's hash. `release.py` stops when the
shipped files are not all from one build, or when one isn't the file that was noted.

A changed hash means *inspect*, not *remap*. In 12.1, `spellclassoptions` changed
hash but its columns did not move; `skilllineability` genuinely dropped its leading
`RaceMask` field and slid everything left by one. Diff real rows before you touch
a parser.

## Prerequisites

Run `python tools/check_setup.py` first. It lists, step by step, which of the
programs, packages and settings below are present on your machine and which are
missing, and checks your DB2 exports against the recorded layouts. It changes
nothing.

- **Python 3.9+**, with `python -m pip install -r tools/requirements.txt`
- **PHP 8.3+** - for the DB2 converter
- **db2reader** - a separate project (erorus/db2) that converts raw `.db2` into
  text exports. Set it up from `tools/external/db2reader/README.md`, which
  holds the one patch and the batch script we use with it.
- **pngquant** - only for the icon and map compression steps, from
  https://pngquant.org/ . On PATH is simplest; the map stitcher also looks in
  `tools/worldmap-builder/pngquant/` and the icon scripts in `tools/worldmap-builder/`.
  Version 2.17.0 reproduces the shipped map images byte for byte.
- A World of Warcraft install carrying the patch you are building for (retail or
  PTR). The export script in Step 1 reads it directly.

## Step 1 - Export the DB2 tables as text

Nothing in this repo reads raw `.db2`. One script pulls the tables out of the
game install, converts them with db2reader and checks their layouts:

```bash
# wow is retail, wowt the PTR; check .build.info for which one has the new patch
python tools/db2-export/export_db2.py --product wowt --out "<exports>"
```

It needs node, PHP, a wow.export checkout and a db2reader checkout; see
`tools/db2-export/README.md` for where it looks for each. By default it exports
only the tables below (from `tools/db2-export/tables.csv`); `--all` exports every
table. The summary names any table taken from the CDN, any with encrypted rows
left blank, and any whose layout no longer matches `tools/db2_layouts.json`.

Put the result somewhere stable. Every tool finds the exports the same way: the
folder given on its command line, else the `AWOWLAB_DB2_DIR` environment
variable, else `rawdb2/<version>` at the repository root. Setting
`AWOWLAB_DB2_DIR` once lets you leave `"<exports>"` off the commands below.

Either naming convention works (`{name}.txt` or `{name}_export.txt`) - the tools
resolve both through `find_export()`. The current exporter produces plain `.txt`.

### When a table will not extract

Export that file from `dbfilesclient/` in CASC Explorer instead
(`docs/CASC-EXTRACTION.md` covers the listfile and product), then convert it from
the db2reader checkout:

```bash
php example.php <dump>/uimap.db2 > <exports>/uimap.txt

# or a whole folder, each written as {table}.txt
php export_batch.php <dump-folder> <exports-folder> --keep-name
```

Pass **forward-slash** paths when calling php from bash; backslashes eat shell
variables. CASC readers disagree about which files they can read, so a file one
tool fails on is often fine in another.

### Tables that matter

Only 43 of the ~1100 tables are used:

| Purpose | Tables |
|---|---|
| Maps | `uimap`, `uimapxmapart`, `uimaparttile`, `manifestinterfacedata`, `uimapassignment` |
| Spells | `spellname`, `spellcooldowns`, `spellcasttimes`, `spellmisc`, `skilllineability`, `spellcategory`, `spellcategories`, `spellclassoptions`, `spelleffect`, `spelllabel`, `spellpower`, `spell`, `spellauraoptions`, `spellradius`, `spellduration`, `spelltargetrestrictions`, `cooldownset`, `cooldownsetspell`, `specializationspells` |
| Items | `itemeffect` |
| Talents | `traitdefinition`, `traitnodeentry`, `traitsubtree` |
| Encounters | `dungeonencounter`, `journalencounter`, `journalencountersection`, `journalsectionxdifficulty`, `journalinstance` |
| Season | `mythicplusseasontrackedmap`, `mapchallengemode`, `journaltierxinstance` |
| Circles on the ground | `spellvisualkitdecalattach`, `spellvisualevent`, `spellxspellvisual` |
| Models | `creature`, `creaturedisplayinfo`, `creaturemodeldata`, `journalencountercreature` |

From 12.2 the game has no `spellname` table: the name is the first field of
`spell`. The export script still writes `spellname.txt`, from that field, and
`build_cooldown_tables.py` uses it to take the name off each `spell` row. A
`spell.txt` converted by hand needs `export_batch.php` for the same reason.

## Step 2 - Find out what changed

Before running anything else, record the new version's hashes and diff them:

```bash
# Print a block of the new dump's hashes
python tools/db2_layouts.py --scan "<exports>" --version 12.2

# Paste that into tools/db2_layouts.json under "versions", then:
python tools/db2_layouts.py --diff 12.1 12.2
```

That prints exactly which tables changed shape. **This is the scope of your work.**
In the 12.0 -> 12.1 bump it was 2 of 23, and only one needed a code change.

For each changed table, dump a row from the old and new exports side by side and
compare field by field. If the columns moved, fix the parser and add the new hash
to its column map - see `SKILLLINEABILITY_COLUMNS` in
`tools/spell-data-generator/extract_spell_gcd.py` for the pattern, and its test
beside it.

Then bump `DEFAULT_VERSION` in `tools/db2_layouts.py`, which renames the generated
files and selects which layout the tools check against, and `spellDataVersion` in
`AwowLab/Core/UnifiedSettings.h`, which is the version the app loads. They have to
say the same.

If the level cap or the item level squish moved, read what haste rating is worth
again: `hasteRatingToPermille` in `AwowLab/Parser/Include/Haste/HasteBuffTable.h` has
the "Haste" figure of the game's `gametables/combatratings.txt` (file 1391669)
for the new cap, and the points of curve 21024 in `curvepoint`, which takes some off
past 30%. Nothing else notices: 2.1.0 still had The War Within's 660 when 44 was right, and every global
cooldown came out too long.

## Step 3 - Generate spell data

Order matters here: `db2_extractor` needs `spell-data-generator`'s output.

```bash
# 1. Per-class spell lists - the primary GCD source
python tools/spell-data-generator/extract_spell_gcd.py "<exports>"
#    -> tools/spell-data-generator/output/{class}_spells.csv

# 2. The binary the app loads
python tools/db2_extractor/build_cooldown_tables.py "<exports>" \
       tools/db2_extractor/output tools/spell-data-generator/output
#    -> output/spell_data_{version}.bin        <- copy to AwowLab/data/

# 3. WCL talent ids folded into the modifier file (edits AwowLab/data/ in place)
python tools/db2_extractor/build_talent_mapping.py "<exports>"
```

Which cooldowns and global cooldowns haste shortens comes out of the same run, from
the hidden passive each class and spec has (`mark_haste()`); there is no list to keep.

```bash
# 4. The spells of each class and spec, for the spell pickers
python tools/spell-data-generator/build_class_spells.py "<exports>"
#    -> AwowLab/data/class_spells_{version}.bin
```

Steps 2, 3 and 4 target `DEFAULT_VERSION`; add `--version <v>` to regenerate an
older version's files.

`cooldown_modifiers_{version}.json` is hand-maintained: its flat, resource and
charge entries are edited by hand and carried forward, and step 3 only adds the
WarcraftLogs talent ids. Copy the previous version's file to the new version's
name before running, or it will not find one. `charge_spells.json` is hand-written
too; no script produces it.

## Step 3b - Haste buffs

```bash
python tools/db2_extractor/build_haste_buffs.py "<exports>"
#    -> AwowLab/data/haste_buffs_{version}.json
```

Every aura a player can gain that changes haste by a percentage (Bloodlust, Icy
Veins, Berserking...), with its value and how far it stacks. The haste tracker
reads it to work out each cast's global cooldown. Haste rating from gear comes
from COMBATANT_INFO and is not in this file.

A buff here is a spell effect applying aura 193, kept when a player can come by
the spell: a class spell, a skill line, a talent, an item, or something one of
those triggers. The script's header explains the rule. It prints the buffs it
left out because their value is set by a server script rather than the spell
data; those show no haste. A few buffs are granted by a script with nothing in
the data linking them to a player at all, and `SCRIPT_GRANTED` in the script
names them. If a pair there stops matching, the run stops and says which.

`--version <v>` regenerates an older version's file.

## Step 4 - Spell names and icons

```bash
# English spell names. Reads spellname from the export
# folder, or pass the file.
python tools/spell-name-converter/convert_spellnames.py
#    -> AwowLab/data/spellnames/spell_names.csv.gz
#
# The other languages are read by the app from the player's own game. When the
# `spell` layout changes, change kLayout in AwowLab/GameFiles/SpellNames.cpp
# with it, after running game_files_tests "[names]" with AWOWLAB_WOW_INSTALL and
# AWOWLAB_SPELL_NAMES set. Until then those names stay as they were.

# Icon table -> binary
#    The listfile names the icons the manifest leaves out; without it the
#    script stops when there are any.
python tools/spell-icon-generator/generate_spell_icon_table.py "<exports>" \
       --listfile <community-listfile.csv>
python tools/spell-icon-generator/generate_spell_icon_binary.py
#    -> AwowLab/data/spell_icon_table.bin
```

The icon images come from the game client:

1. Export them: `python tools/icon-export/export_icons.py` writes every
   `interface/icons` texture as a lowercase PNG into `icon-pack/PNG/Spell Icons/`
   at the repository root, finding them through the `manifestinterfacedata`
   export from Step 1. It needs node, the wow.export checkout and `mmap.node`,
   as Step 1 does; see `tools/icon-export/README.md`. Add
   `--listfile <community-listfile.csv>` to pick up the few icons the manifest
   leaves out.
   If it cannot read some icons, export `interface/icons` as PNG with CASC
   Explorer instead (`docs/CASC-EXTRACTION.md`) into the same folder.
2. Compress them: `python tools/spell-icon-generator/compress_icons.py`
   writes `icon-pack/PNG/Spell Icons - Compressed/`.
3. Keep only the icons the app can show:
   `python tools/icon-culler/cull_icon_pack.py` reads the compressed set and
   writes the kept icons to `tools/icon-culler/output/`. Copy them into
   `AwowLab/PNG/Spell Icons/`.

All three take `--out` (and the last two `--source`) to work on other folders.

`tools/icon-culler/build_icon_pack.py` packages a culled set into the chunked
archives a release publishes, and writes them into `tools/release/assets-hashes.json`. A source build that does not need to regenerate the
icons can download the published set with `python tools/fetch-assets.py`.

## Step 5 - Maps

```bash
# 1. Every map's bounds and tile layout
python tools/worldmap-builder/generate_master_coordinates.py "<exports>"
#    -> master_map_alignment_coordinates.json (~18 MB, not committed)

# 2. The CSV the app reads
python tools/worldmap-builder/extract_map_bounds.py
#    -> AwowLab/PNG/Worldmaps/map_world_bounds.csv
```

`extract_map_bounds.py` writes straight to the canonical location - there is no
copy step. A map id missing from that CSV renders as a blank grid floor.

Older builds wrote a row with map id 99999 into this file at runtime. Current
builds leave the file alone; a leftover 99999 row in an existing install just
loads as bounds for a map that never comes up, and the next rebuild drops it.

### Map images

The bounds CSV only positions a map; the image itself is stitched from BLP tiles
extracted from the client. A map id with bounds but no PNG renders as a blank
grid floor.

```bash
# 1. Which tiles does this season need? (uimap ids, comma separated)
#    --listfile writes the fileDataID list that step 2 extracts.
python tools/worldmap-builder/list_required_files.py "2433,2500,2513,..." \
       --listfile tools/worldmap-builder/season_<version>_listfile.csv

# 2. Extract them - one batch call; see the script header for the product trap.
#    AWOWLAB_WOW_DIR overrides the default install root, AWOWLAB_LISTFILE the
#    listfile, RUSTYDEMON_CLI the extractor.
./tools/worldmap-builder/extract_season_tiles.sh wowt     # -> tiles_blp/

# 3. BLP -> PNG (Pillow decodes BLP directly, no external converter)
python tools/worldmap-builder/convert_tiles_to_png.py     # tiles_blp/ -> tiles/

# 4. Stitch. It asks for the tiles folder (defaulting to tiles/) and the
#    pngquant quality (default 65-80, which matches the shipped maps).
python tools/worldmap-builder/stitch_map_tiles.py         # -> output/{uimapId}.png
```

Copy only the PNGs from `output/`. The stitcher also writes its own
`map_world_bounds.csv` there; the one in
`AwowLab/PNG/Worldmaps/` comes from `extract_map_bounds.py` and must not be
overwritten.

**Only install maps whose tiles are all present.** The stitcher happily builds a
partial map, and the result has blank holes where tiles were missing - worse than
no map at all. Check each map is `12/12` before copying its PNG into
`AwowLab/PNG/Worldmaps/`.

No script makes the archives: zip the PNGs **and** `map_world_bounds.csv` into
`Worldmaps.zip`, without a folder inside, and the arena pictures into
`EncounterMaps.zip`. Step 8 takes them from there.

For getting the tiles out of the client in the first place — updating the
listfile, picking the right product, what to do when a file will not extract —
see [CASC-EXTRACTION.md](CASC-EXTRACTION.md).

Extraction tools disagree about which files they can read from the same build:
during 12.1, rustydemon 404'd on 87 tiles that CASC Explorer extracted fine, and
merging both extracts was what completed the set. If a tile appears to be missing,
try the other tool before concluding it was never shipped. CASC Explorer also
needs a current listfile from https://github.com/wowdev/wow-listfile - a stale one
hides whole folders whose names it does not yet know.

For new map tiles, see [tools/worldmap-builder/howtobuildWorldMaps.md](../tools/worldmap-builder/howtobuildWorldMaps.md).

## Step 5b - Hero talents

WarcraftLogs lists every talent a character took as trait node entry ids on its
combatantinfo event, but never says which of them are hero talents -
`customPowerSet` and the fields beside it come through empty. Hero choice
changes rotation, buffs and cooldown usage, so an imported fight without it
compares two different playstyles as if they were one.

`traitsubtree` supplies the names, and `traitnodeentry.TraitSubTreeID` says
which entries belong to one:

```
WCL talentTree[].id -> traitnodeentry.TraitSubTreeID -> traitsubtree.Name
```

```bash
python tools/db2_extractor/build_hero_talents.py <export_dir> --verify out/build/x64-debug/AwowLab/Debug/wcl_cache
```

Writes `AwowLab/data/hero_talents_{version}.json`, which ships inside data.zip.

Pass `--verify` whenever there are cached reports. A character has exactly one
hero tree, so a build resolving to two means the mapping is wrong - and that is
not visible from the DB2 tables alone, only from real characters. The 12.1 run
resolved 219 of 219 builds with none ambiguous.

Which hero trees each spec can choose is not in the client data; it lives in a
hand-kept table, `tools/db2_extractor/hero_talent_specs.py`. A patch that adds a
hero tree needs a line there first, or the script stops and names the tree it does
not know (12.1's Void-Scarred is the example).

Two traps in these tables:

- Subtree descriptions contain commas, so the numeric columns cannot be found by
  counting from the left. Read them from the end of the row.
- The table ships UI test rows marked `[DNT]`; they are not hero trees.

## Step 6 - The names of the seasons

"This season" and the patch names on the home page are texts and lists in the code,
not data: look for the old version's number in `AwowLab/` and `tools/`
(`git grep -n "12\.2"`) and go through what it finds.

## Step 6b - Boss arena maps

Top-down renders of each boss room, made in Blender from wow.export's geometry.
The whole flow, from export to the compressed images, is in
`tools/arena-maps/README.md`. Where a picture goes is in its **filename**
(`encounter_{id}_x{cx}_y{cy}_s{scale}.png`), which `EncounterTextureManager.cpp`
reads; there is no table of bounds.

## Step 6c - Enemy models

The creature model pack, `season_models_{version}.awmp`: update the list of
creatures, export their models with wow.export and bake them. See
`tools/model-extractor/SEASON_MODELS_README.md`. The bake writes
`season_models_12.2.awmp`; pass `--out` for another version. Delete the pack it
replaces, and its line in `GAME_DATA` in `tools/release/package-release.py`: the app
loads every pack in the folder. The 12.2 pack holds only its
own season's creatures (`update_season_key.py --season-only`), to keep the
download small, so replays of older seasons show the plain markers.

## Step 6c-2 - Encounter Preview recipes

Encounter Preview plays the game's own spell effects, which AwowLab doesn't ship.
What ships is a recipe per encounter in `AwowLab/data/encounter_previews/`: texts,
timings, which game files to convert, and the checksum of what should come out. The
player's app makes the art from their own install (`AwowLab/GameFiles/`).

The tools read the game install directly, so install the version you're building for.
They need numpy, Pillow and lupa. One command makes every shipped recipe again, and
the addon's `Fight*.lua` with them, in about six minutes:

```bash
# In a working folder outside the repository: it takes the game's art
python tools/ability-preview/make_recipes.py <work> --build 12.2.0.71601
# and puts them where the app and the addon have them
python tools/ability-preview/make_recipes.py <work> --build 12.2.0.71601 --ship
```

What each encounter was made with is the `BOSSES` table in that script. A new boss
goes in there, after trying its options out by hand:

```bash
# 1. Trace the abilities and convert their art. --boss is the boss's display id;
#    --phase-boss PHASE:DISPLAY if the model changes in a phase.
python tools/ability-preview/build_preview.py work/2909 --build 12.2.0.71601 --encounter 2909 --boss 147740 --phase-boss 4:146537
# 2. A finished pack, to look at. It holds game art: never commit or ship it.
python tools/ability-preview/pack_preview.py work/2909 work/3547.awap
# 3. The recipe
python tools/ability-preview/write_recipe.py work/2909 work/3547.awrc --build 12.2.0.71601
```

Three more options for `build_preview.py`, all used for Xal'atath:

- `--hidden SPELL[:seen] ...` adds abilities the boss guide leaves out. They get their
  own section, "Not in the boss guide". To find them, look for spells named and described
  like the encounter's own, that no guide section uses and that aren't only another
  spell's text. Add `:seen` when a real pull has it in its log. Leave out any marked as
  not used.
- `--done-by SPELL=NAME=DISPLAY ...` names the creature an ability brings in, when it is
  also the one doing what the guide lists under that ability: her six memories.
- `--drawn-as SPELL=CAST=DISPLAY=SHRINK ...` shows an ability as another of its casts, by a
  body the guide doesn't have, that many times smaller than in the game: Devour the
  Worldsoul, whose effects are made for a giant.

```bash
--drawn-as 1315643=1315920=149564=5 --hidden 1315523 1329981 1315634 \
  --done-by "1319686=Queen Ansurek=147741" "1322680=Chrome King Gallywix=148766" \
  "1319688=Nexus-King Salhadaar=147602" "1319689=Dimensius=147742" \
  "1319690=Alleria Windrunner=147743" "1319691=L'ura=147744"
```

The two 12.1 bosses we have art for are made from the 12.2 game files too, with the
12.1 hints (add `--hints AwowLab/data/boss_spell_hints_12.1.json` to both):

```bash
--encounter 2895 --boss 140369 --casts 1292566 1301512 1313754 \
  --look "Weakened Doomscale=145464" --hidden 1295995:seen 1313754:seen 1300252     # 3492
--encounter 2871 --boss 142788 --casts 1277002 1277027 1277101 1277031 1286033 \
  1287072 1285425 1305959 --hidden 1293336                                          # 3420
```

`--encounter` takes the journal encounter id; the files are named after the
encounter id in combat logs. Copy only the `.awrc` files to
`AwowLab/data/encounter_previews/`.

Then prove the app makes the same packs, at every quality. It takes a few
minutes:

```bash
AWOWLAB_WOW_INSTALL="C:/Program Files (x86)/World of Warcraft" AWOWLAB_RECIPES="<recipe folder>" game_files_tests.exe "[install]"
```

A change to `ArtConverter.cpp` or to `prototype/export_scene.py` has to be made in
both, and every recipe written again, or the checksums stop matching.

When recipes that were already released change, raise `VERSION` in `pack_preview.py` and
`kVersion` in `PreviewPack.cpp` together before writing them. Players keep the art they
made; the number is the only thing that tells the app to have them make it again.

## Step 6c-3 - What enemy spells do

```bash
# The spells enemies used in logs of the season, dungeons too. --new-season starts the list again.
python tools/ability-preview/collect_enemy_spells.py <combat log> [...] --new-season
# What each does, for the tooltips
python tools/ability-preview/build_spell_facts.py --build 12.2.0.71601
#    -> AwowLab/data/enemy_spell_facts.json
```

## Step 6c-4 - Fight planner timelines

`AwowLab/data/boss_timelines/{encounter}-{difficulty}.awplan` holds what each boss casts
and when, for a plan that starts without a log. They come from kills: make a plan of
one in the Fight Planner ("From a log"), save it, and give several of them to the script, which keeps the casts and drops every player:

```bash
python tools/planner/make_timeline.py <plan.awplan> [...] --out AwowLab/data/boss_timelines
```

Look into each new file before it ships: no player's name belongs in there. PTR timings
move, so make them again from live kills in the first weeks.

## Step 6d - Boss map rules

The shipped map notes in `AwowLab/data/triggers/` (one file per boss, named as
the log names the encounter) are built from the Adventure Guide and the spell
tables, for Mythic: 16 for the raid, and the journal's Mythic and Mythic
Keystone (23 and 8) for dungeons. The bosses come from `TARGET_INSTANCES` in
`tools/icon-culler/config.py`, so update that first.

In one run, from the installed game to the finished notes:

```bash
python tools/spell-data-generator/season_notes.py --version <new> --product wow --out <staging>
```

It exports the tables (step 1), stops if the dungeons in the season list are not
those of the game's newest Mythic+ season, lists the expansion's raids so you can
see that the season's are in it, and builds the notes. That set is meant to ship
as it is: measuring six Normal kills of The Worldcore changed what one note draws
on. The steps on their own, and with a log:

```bash
# 1. From the game data alone, into a folder of its own
python tools/spell-data-generator/build_boss_rules.py --version <new> --out <staging>

# 2. Measure each boss in a local Mythic kill (once per log; it adds to the file)
python tools/spell-data-generator/check_boss_rules_log.py "<staging>/<Boss>.json" "<combat log>"     --kills --measure-out <staging>/measured.json --out <staging>/log-check-<Boss>.md

# 3. Build again with what the kills showed
python tools/spell-data-generator/build_boss_rules.py --version <new> --out <staging>     --measured <staging>/measured.json
```

Instead of a combat log, step 2 also takes a report the app has saved from
WarcraftLogs: its folder in `wcl_cache`. A Normal or Heroic kill is worth
measuring when there is no Mythic one yet. It shows which events the log has for
each spell; its damage isn't used, and an ability it never showed that may be
Mythic only keeps its rule.

Step 1 alone gives the full set, and is what ships at a season start. A log
only refines it; where it has none, the data answers:

- **Pools that don't matter.** With a log, ground damage whose median stand
  costs under 10% of a player's health is left out (Caustic Residue on Sszorak,
  4%). Without one, a pool is left out when its damage value is under a fifth of
  the median of the boss's abilities (Caustic Residue: 5 against 90).
- **Drop then touch.** A debuff that leaves a glob when it ends, which someone
  then has to touch, gets a mark at the drop spot that goes when the touch puts
  its debuff on someone within 8 yd of it. From the data alone the pair is kept
  and marked unconfirmed in `skipped.md`; with a log it is kept when at least
  three quarters of the touches had someone at a mark.
- **Ahead of the hit.** A hit round a player who was marked for it first (a
  short debuff that only marks them, such as Guillotine's "Targeted for
  Guillotine!") is drawn on the mark while it lasts, at the hit's size. A soak
  with no mark is drawn where it lands, shown from as long before as its cast
  takes. With a log, a mark is kept when three quarters of the marks went
  within 250 ms of the hit, and a soak's lead is the measured time from its
  cast's start (`skipped.md`, "Hits drawn ahead").
- **Which spell the log shows.** The data already moves a rule off a spell the
  game keeps out of the log, off the instant hit of a cast, and off a cast aimed
  at a spot (drawn where it lands). An instant spell that does the damage itself
  logs no cast (37 of 40 in six Worldcore kills), so it is drawn on the players
  its text says are marked for it (Alignment Blade), else when it hits (Energy
  Beam). A log moves a rule whose event never
  showed to another spell of the same ability that did, and notes the ones
  nothing showed (`skipped.md`, "Rules moved to what the log shows").
- **What adds do.** Much of it has no area in the spell tables, so the words
  place it: a line from the add to the player it fixates on, tethers or channels
  on; a small circle on players marked or linked to each other, and on an add
  that carries a barrier; a cone where the text says "in front of". An ability
  that has a place but neither a size nor such words gets no note.
- **What the words add.** A description often borrows another spell's text, and is
  read whole, with the numbers of the spell it came from. A shot at a player that
  hits whoever is in the way is a line to that player, from the debuff that warns
  them if there is one, else from the cast or the hit. "Within N yards of the
  impact" is a size even where the spell only hands out a debuff. A debuff that
  ends in another ability shows that one's circle while it lasts (Unstable Energy
  shows Void Eruption's 5 yd). A leap is drawn where it lands.
- **Lasting hits** are drawn once, where they land. The log counts every later
  tick as a hit too (Cosmic Rip: 60 landed, 1257 ticks).
- **Marks logged as buffs.** Almost every aura a boss puts on players is a debuff
  in the log; the data does not tell the few that aren't, a log does.
- **Sizes** come from the data; a glob mark is 3 yd and a pool with no size in
  the data takes the app's pool size, 10 yd. The size of an area trigger stays on
  the server, but the circle the game draws on the ground for it often has one
  (`spellvisualkitdecalattach`), which agrees with the spell's own radius for 22
  of the 26 spells that have both.

Read `skipped.md` for what was left out and why, check the `log-check` reports
for rules that never fired, and only then copy the rule files into
`AwowLab/data/triggers/`, replacing the last season's. They ship in `data.zip`
with the next app release; no assets release is needed. Shipped rules draw by
default, and a user's own copy of a boss's file in `triggers/` wins.

Copy `season_encounters.json` and `boss_spell_hints_<version>.json` from the same
run into `AwowLab/data/` too. The first is the season's bosses and dungeons, for
the home page (see "Season list"). Map notes' suggestions read the second: where the Adventure Guide gives an
ability a role and a size, the suggestion uses them ("From the Adventure
Guide: 9 yd") instead of what the pull measured. Its `abilities` list holds
every journal spell of each boss and the spells each leads to, with what it is
(debuff, buff, one target, whole raid, tank hit, server script). Map notes >
Automatic lists the ones no rule draws, unticked, so leaving an ability out of
the rules never hides it from the user.

## Step 6e - Kills for the Progress Report

The Progress Report tells a mistake from a normal hit by how often each spell
hits players in kills. A new raid has none on day one: until this is run, the
page judges by the raid's own pulls and says so. Run it once every boss has
15 kills on Heroic, and again when Mythic has them. It needs a debug build
signed in to WarcraftLogs, and about 4 points a kill.

```bash
cd tools/spell-data-generator
# 1. The kills: who was hit by what and when, no names. Skips those it has.
python build_encounter_norms.py fetch <work folder> --encounters 3470,3445,...
# 2. All of them put together
python build_encounter_norms.py build <work folder>
#    -> AwowLab/data/encounter_norms.json
```

Only encounters with kills in the work folder end up in the file, so keep the
old raid's folder and add the new one's kills to it. `build` names the phases
it found no start for; the page then counts those with the phase before.

### Season start

There are no Mythic logs of a new season before the rules have to ship, so:

1. **When the PTR build lands**, export its tables (product `wowt`) and run
   step 1 alone. That set ships.
2. **When PTR fights are on WarcraftLogs**, check the set against them. PTR
   content sits in zones of its own ("The Venomous Abyss (PTR)", "Mythic+
   Season 2 (PTR)"); they have no rankings, so list them with
   `reportData.reports(zoneID: ...)` and pick kills. The raid is rarely tested
   on Mythic there, the dungeons are. Pull whole fights (every actor), not one
   player's.
3. **After release**, measure live Mythic kills, WarcraftLogs or local logs,
   and build again with `--measured`.

### Season list

The home page's "This season" filter knows a season from two shipped files:

- `AwowLab/data/season_encounters.json`, from the game data (step 6d): the
  season's raid bosses by encounter id, its dungeons by challenge mode id, and
  their names. It works from launch day, before WarcraftLogs has the season, and
  in logs of any language.
- `AwowLab/data/season_zones.json`, WarcraftLogs' zone listing. Its open zones
  count too, and it says when a season is over: once the bosses above are only
  in frozen zones, that file no longer counts. The season baselines need it.

The app never asks WarcraftLogs for the listing by itself. Rebuild under Season
baselines fetches it into `wcl_cache/season_zones.json`, which then wins over
the shipped one. When WarcraftLogs opens the new season's zones, sign in, press
Rebuild, and copy `wcl_cache/season_zones.json` over the shipped one.

## Step 7 - Verify

Regeneration is part of every release, not an occasional chore: at one point the
shipped `spell_data_12.0.bin` was 10 records behind what its own exports produced,
with 85 spells carrying stale cooldowns.

- [ ] All tests pass: `ctest --test-dir out/build/x64-debug -C Debug -j 8`. The Python
      tools' and the addon's tests are among them. "Skipped" means the data for it
      wasn't there, not that it passed
- [ ] The whole way from a log of the new version, which the run above skips without one:
      `AWOWLAB_E2E_LOG=<combat log> AWOWLAB_E2E_DATA=<repository>/AwowLab/data rollforward_e2e.exe`
- [ ] `python tools/db2_layouts.py --check "<exports>" --version <new>` passes
- [ ] `python tools/spell-data-generator/test_skilllineability_columns.py` passes
- [ ] `python tools/spell-data-generator/test_boss_rules.py "<12.1 exports>"` passes.
  Run it on the 12.2 export too, for the Worldcore checks.
  Its known spells are 12.1 bosses, each checked against Mythic pulls, so it
  runs on the 12.1 export: on 12.2's, 5 of those checks fail only because those
  bosses' numbers changed. Move it to the new season's bosses once there are
  Mythic pulls to check them against
- [ ] `python tools/db2_extractor/test_talent_mapping_preserves.py` passes
- [ ] `python tools/db2_extractor/test_haste_buffs.py` passes
- [ ] `haste_buffs_{version}.json` still has Bloodlust (2825) at 300, and its buff
      count is close to the previous version's (262 for 12.1)
- [ ] Regenerated `spell_data_{version}.bin` record count is sane (~35k) and close
      to the previous version's
- [ ] Spot-check a few known spells' cooldowns against Wowhead. A column shift
      corrupts thousands of rows uniformly; real balance drift touches a handful
      in plausible directions
- [ ] A map loads in-app rather than rendering as a blank grid
- [ ] The app runs with `spellDataVersion` set to the new version

The runtime picks the version from the `spellDataVersion` setting
(`Core/UnifiedSettings.h`) and builds filenames by concatenation, so a version with
no matching files in `AwowLab/data/` **degrades silently** - no cooldowns, no error.

## Step 8 - Publish

`tools/release/release.py` does the whole release. It needs the private signing
key, because the updater refuses unsigned releases (`tools/release/SIGNING.md`),
and it uploads nothing until you ask it to in a second run.

```bash
# Bump AwowLab/Core/Version.h first; release.py refuses a version that differs.
# The signing key is signing_key_path in awowlab.config.json.

# See what it would do. Writes nothing.
python tools/release/release.py {VERSION} --dry-run

# Build, stage release/, write and sign the manifest, check the folder.
python tools/release/release.py {VERSION}

# Upload release/ to update_repo in awowlab.config.json.
python tools/release/release.py {VERSION} --publish --notes-file notes.md
```

Before it packs anything it stops on uncommitted changes in what ships, on data files
of different game builds, on a build made with the wrong settings, and on a failing
test. `--publish` also wants the public source to be at this version already, so push
that first. The maintainers' scripts for the source and the addon are beside
`release.py` and say at the top how they are used. A publish that broke off half way is
carried on by running the same command again.

`--skip-build` reuses an existing build, `--skip-tests` leaves the tests out. `--offline` skips the read-only check
that every static asset is published on the assets tag. `--stage-only` stops
before signing, for checking the packaging without the key; that folder cannot
be published.

The app release carries the executables, `shaders.zip` and `data.zip`, which
holds the map rules, so new rules ship with the app. Maps, icons and the big
files of `AwowLab/data` (enemy models, spell names, the spell icon table) sit on
a separate assets tag, recorded in `tools/release/assets-hashes.json`; they
change rarely and are large. When they change, put the complete set in one folder
(never in `release/`; start from a copy of the last one) and cut a new tag rather
than editing the old one - manifests published earlier still point at it:

```bash
# The big data files, from AwowLab/data. Unchanged ones come out byte for byte the same.
python tools/release/package-release.py --game-data release-assets

python tools/release/release.py {VERSION} --assets-tag assets-v{N} --assets-dir release-assets
python tools/release/release.py {VERSION} --publish --notes-file notes.md \
    --assets-tag assets-v{N} --assets-dir release-assets
```

The first run rewrites `assets-hashes.json` for the new tag (commit it); it
refuses if any archive or icon chunk the file lists is missing
from the folder, or if `Worldmaps.zip` lacks `map_world_bounds.csv`. The publish
run creates the assets release before the app release.
`tools/release/generate-assets-hashes.py` is the same step on its own.

**The big data files are left out of `data.zip`.** An update fetches `data.zip`
whole when anything in it changed, but of the `GameData` parts only the ones that
did. They install to `gamedata/`, since the updater empties `data/` first. The list
is `GAME_DATA` in `package-release.py`; code opens them with
`awow::shippedDataFile`. `release.py` stops if one of them differs from what the
recorded assets tag holds, so a rebaked model pack can't be forgotten. Keep the part
numbers, and note that a part can't delete: a season's model pack that is no longer
shipped stays on installs, loads before the newer ones and does no harm.

**Carry every archive forward.** An assets tag is a complete set, not a delta - the
updater fetches all of them from whichever tag the manifest names. A file was once
left behind on assets-v3 and three later manifests pointed at a tag that did not have
it, so everyone who needed it got a 404 for two releases.

**The staging folder is not scratch space.** `generate-manifest.py` treats every loose
file in `release/` as something to ship and writes it into the manifest with a URL on
the version tag. Build archives somewhere else. `release.py` now fails on any file in
`release/` that is not in the manifest or the upload set, but the discipline is what
matters.

**An archive is only as good as what is inside it.** `Worldmaps.zip` was built from
`*.png` and shipped without `map_world_bounds.csv` - the only copy of it anywhere in a
release. Every map rendered as a blank grid floor. `ARCHIVE_MUST_CONTAIN` in
`generate-assets-hashes.py` and `generate-manifest.py` now guards that file, and
`required_files` in `package-release.py` does the same for `shaders.zip` and
`data.zip`; extend them when an archive gains a single-source dependency.

Publishing checklist:

- [ ] `release.py` finishes with "is ready in" and exits 0. It has checked the
      version against `Core/Version.h`, every manifest entry against the staged
      files, the signature against `signing_public_key`, and (unless `--offline`)
      that the assets tag carries every static asset
- [ ] Download the published `Worldmaps.zip` and confirm the bounds csv is in it
- [ ] Install into an empty folder, run the updater, and open a dungeon. A pull
      that renders is worth more than any hash check

## A worked example: 12.0 to 12.1

What the 12.1 roll-forward actually took, as a sense of scale.

**Layouts.** All 23 tables matched the recorded hashes, so no parser work. That is the
good case and it is common - the 12.0 to 12.1 bump before it moved one table. Convert
first and diff before planning anything.

**The dump matters more than the patch number.** A PTR dump and a retail dump of the
"same" 12.1 differ: retail carried 108 more spells and a changed `dungeonencounter`.
Pull from the client you are shipping against.

**Child maps are easy to miss.** Murder Row rendered the wrong room because uimap 2433
has two child floors, 2434 and 2435, and neither had a PNG. The app asked for a floor
it had no image for and kept whatever texture was already loaded, so the failure looked
like a bad map rather than a missing one. Resolve a season's maps through the
`parentUiMapID` chain, not by instance name.

**Extraction is partial by default.** Of 24 tiles for those two floors, rustydemon got
16; the rest were absent locally and 404 from the CDN. CASC Explorer had all of them.
See [CASC-EXTRACTION.md](CASC-EXTRACTION.md), and check the other tool before
concluding a file was never shipped.

**Count-only reporting hides real problems.** The icon culler reported "20 missing" for
months. Named, 17 were mounts and pets that cannot appear in a combat log and 3 were
current raid tier trinket procs that render as blank squares in a meter. Separately,
`build_icon_pack.py` swapped `.blp` for `.png` before lowercasing, so uppercase table
entries never matched a file: **188 icons had been silently absent from every shipped
pack.** Both tools now name what they could not find.

## What ships

`data.zip` packages all of `AwowLab/data`, so anything left there is downloaded by
every user on every update. Keep debug artifacts out of it.

Loaded at runtime:

| File | Read by |
|---|---|
| `spell_data_{version}.bin` | `Database/SpellDataTable.cpp` |
| `cooldown_modifiers_{version}.json` | `Database/CooldownModifiers/CooldownModifierRegistry.cpp` |
| `hero_talents_{version}.json` | `Core/HeroTalents.cpp` |
| `haste_buffs_{version}.json` | `Database/HasteBuffData.cpp` |
| `season_models_{version}.awmp` | `UIManager/src/Geometry/BakedModelPack.cpp` |
| `class_spells_{version}.bin` | `Database/ClassSpellTable.cpp` |
| `creature_sizes.csv` | `UIManager/src/UI/ActorAppearanceSettings.cpp` |
| `charge_spells.json` | `Core/EncounterDataLoader.cpp` |
| `spell_icon_table.bin` | `UIManager/src/UI/SpellIconLoader.cpp` |
| `spellnames/spell_names.csv.gz` | `Core/SpellNameDatabase.cpp` |
| `lang/*.csv`, `fonts/` | `Core/LocalizationManager.cpp`, `UIManager/src/Core/ImGuiManager.cpp` |
| `triggers/` | `AnnotationManager/src/AnnotationManager.cpp` |
| `boss_spell_hints_{version}.json` | the map notes' suggestions |
| `season_encounters.json`, `season_zones.json` | the home page's "This season" |
| `encounter_norms.json` | the Progress Report |
| `enemy_spell_facts.json` | spell tooltips |
| `boss_timelines/`, `example_plans/`, `plan_page.html` | the fight planner |
| `encounter_previews/{encounterId}.awrc` | `GameFiles/ArtSetup.cpp` |
| `PNG/Worldmaps/map_world_bounds.csv` | `UIManager/src/UI/WorldMapTextureManager.cpp` |
| `PNG/Worldmaps/{mapId}.png` | `UIManager/src/UI/WorldMapTextureManager.cpp` |
| `PNG/EncounterMaps/encounter_*.png` (assets release only, not in git) | `UIManager/src/UI/EncounterTextureManager.cpp` |

## Notes

- `tools/` is excluded by default in `.gitignore`; the pipeline is opted back in
  with `!` rules. Because git will not descend into an excluded directory, a
  directory must be re-included before any file inside it can be. Generated output
  and the DB2 dumps stay out.
- `awowlab.config.json` holds the DeepL API key and must never be committed.
  Dry-run `git add -An` before staging under `tools/` anyway: an old checkout
  may still have `tools/translate/config.json` and the Google Sheets
  `credentials.json` and `token.json` there.
