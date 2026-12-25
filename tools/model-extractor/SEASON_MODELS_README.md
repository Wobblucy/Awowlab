# Season Enemy Models

The app draws each dungeon creature with its real model, from one baked pack:
`AwowLab/data/season_models_12.2.awmp`. Building the pack takes three steps.

## 1. The key

Two files in this folder say which model each creature uses:

| File | What it is |
|------|------------|
| `season_model_fdids.txt` | Every `.m2` model to export, one fileDataID per line |
| `season_nameGroup_assignments.json` | Creature name to npcId and model (`model_<fdid>`) |

For a new season, bring both up to date:

```bash
python update_season_key.py --reports <wcl_cache folder> [--ids ids.tsv] [--displays wh.tsv]
```

It adds the season's bosses and adds, taking each one's look from the Adventure
Guide and its npc id from the actor list of any cached WarcraftLogs report of
that raid or dungeon, and prints the ones no report has yet. Before a season
has reports, Wowhead's creature list of each instance gives the ids:
`python wowhead_displayids.py --print-list-js` prints a snippet to run in a
browser on a Wowhead page, once per instance, and its lines go in `--ids`.

Add `--season-only` to leave out the creatures of past seasons. The 12.2 pack
is built that way: with last season's it was 48 MB, without them 24 MB, and
every user downloads it. A replay of an older season then shows the plain
markers. Without the option they stay, and one pack covers their replays too.

Trash takes two steps, because the game files know which creatures a dungeon's
trash is but not what they look like:

```bash
# 1. The npc ids of each dungeon's Mythic+ trash, from the game's own enemy
#    forces count. The tables come from headless-tables.js (see its header).
python mplus_trash_npcs.py <tables-folder> --out trash_npcs.txt

# 2. Their display ids, from Wowhead, in a browser
python wowhead_displayids.py --print-js
```

Paste the ids into that snippet, run it in the console of any Wowhead page, and
save what it returns as `wh.tsv` for `--displays`. It asks for one page every
2.5 s: faster, and Wowhead refuses everything for a few minutes. Trash outside the Mythic+
count (and a raid's) still needs its ids from a log or report.

## 2. Export the models with wow.export

Set up the patched wow.export from `tools/external/wow.export/README.md`, then
export every fileDataID in the list as OBJ, named `model_<fdid>.obj`, into
`season_models/` in this folder. The headless script does the whole list in one
go:

```bash
export WOWEXPORT_MMAP_NODE="C:/path/to/wow.export/mmap.node"
node headless-extract.js "<wow-install>" <wow|wowt|wowxptr> \
    /path/to/AwowLab/tools/model-extractor/season_model_fdids.txt \
    /path/to/AwowLab/tools/model-extractor/season_models
```

Run it from the root of the patched wow.export checkout, with
`headless-extract.js` copied there from `tools/external/wow.export/scripts/`.
`wowt` is the PTR, `wow` is retail; use whichever client carries the patch you
are building for.

## 3. Bake the pack

```bash
python bake_season_models.py
```

Reads `season_models/` and the assignments, and writes
`AwowLab/data/season_models_12.2.awmp`. The bake decimates each model to an
actor-sized triangle budget, normalises it to a unit cube, and embeds the
npcId-to-model table, so the app loads it without parsing. `--budget`,
`--models`, `--assign` and `--out` override the defaults.

The same exports and key always give the same pack, byte for byte.

To correct a few creatures in a pack whose exports are gone, list them in a file of the
key's format, export only those and add them to the pack:

```bash
python export_models.py --build <full build> --key season_12.1_raid_fixes.json --out fixes
python bake_season_models.py --models fixes --assign season_12.1_raid_fixes.json \
    --base <the pack> --out <the pack>
```

`export_models.py` reads the local install, without wow.export. That is how the raid of
12.1 was corrected: its key had encounter and section ids where 35 display ids belonged.
A display id under 7000 on a new boss is a sign of that. The client's own creature cache
(`Cache/WDB/<language>/creaturecache.wdb`) has the right one for anything it has met.

## 4. Write the sizes

```bash
python creature_sizes.py --build <full build> --cache-wdb <creaturecache.wdb> ...
```

Every baked model has the same footprint, so `AwowLab/data/creature_sizes.csv` says how big
each creature really is, in yards. Creatures already in it stay. The server can enlarge a
creature on top of what the files say, bosses above all (Sszorak 1.75 times), and only a
client that has met it knows by how much: visit the new raid once, close the game, then
pass its cache. Enemies that aren't in the file are sized by their health.
