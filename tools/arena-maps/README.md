# Arena Maps

Top-down images of each boss arena, shown under the replay. The app finds them
in `AwowLab/PNG/EncounterMaps/` by file name:

```
encounter_{encounterId}_x{X}_y{Y}_s{scale}.png
```

`X`, `Y` are the camera position and `scale` its orthographic scale, all in the
Blender scene's coordinates. The app reads them back from the name to line
combat-log positions up with the picture
(`UIManager/src/UI/EncounterTextureManager.cpp`), so never rename a rendered
file.

## What you need

- Blender 4.2 or later (5.0 used for 12.1), with the patched `io_scene_wowobj`
  addon installed - see `tools/external/wow.export/README.md`
- A patched wow.export - see `tools/external/wow.export/`
- Python with Pillow, for the contact sheets
- pngquant, for the last step

## Steps

Paths below: `<work>` is a folder of your own outside the checkout; a raid takes
a few GB there.

### 1. Get the boss positions

```bash
python boss_positions.py 3051 3086 3095 --out-dir <work>
```

Reads the Adventure Guide's spot for each boss from the DB2 exports and writes
`encounters_<map id>.json`. The map ids are in `dungeonencounter`. There is no
height in the data, which is what step 4 is for.

### 2. Export the geometry

From the patched wow.export checkout, with `headless-map.js` copied into it and
`WOWEXPORT_MMAP_NODE` set (see `tools/external/wow.export/README.md`):

```bash
node --max-old-space-size=8192 headless-map.js "<wow-install>" <wow|wowt|wowxptr> \
    <work>/encounters_3051.json <work>/export_3051
```

This writes the terrain tiles within 250 yards of a boss with every building and
model on them. Export one map at a time: they share wow.export's cache.

The ground comes out of that step coarse and with hard-edged squares, for the
exporter's quick way of mixing its textures. Bake it again the way the game
mixes it, with `headless-ground.js` copied next to `headless-map.js`:

```bash
node --max-old-space-size=8192 headless-map.js "<wow-install>" <wow|wowt|wowxptr> \
    <work>/encounters_3051.json <work>/ground_3051 --ground 4096
```

### 3. Build the scene

```bash
blender -b --factory-startup --python build_scene.py -- <work>/export_3051 <work>/worldcore.blend
```

Everything after this runs headless against that file.

A pool stored inside a building (a WMO) is left out by the addon. Where an arena
comes out dry, build it from the `.json` written beside that building's `.obj`,
giving the building's object name as Blender shows it:

```bash
blender -b scene.blend --python import_wmo_liquid.py -- <export>.json 12du_ulatek_raid01_set0.obj
```

A floor that breaks during the fight is placed whole and in pieces on the same
spot, as buildings of their own, and the game shows one or the other. Hide the
pieces before rendering or they show through each other. Ula'tek's platform is
`7549724`, its quarters `7549725`, `7754172`, `7754173` and `7754174`.

### 4. Pick the framing

A first pass from the journal positions alone:

```bash
blender -b scene.blend --python render_arenas.py -- first_pass --encounters <work>/encounters_<map id>.json
```

Rooms in these dungeons are stacked, so a boss position alone often frames the
roof or the room below. For each arena that comes out wrong, sweep it and look:

```bash
blender -b scene.blend --python sweep_arena.py -- sweep \
    --id 3455 --at -232 -477 --scales 240 300 --floors 438 466 518 557
python contact_sheet.py sweep -o sweep.png
```

`--floors` tries candidate storeys; `--camera-z` sets camera heights directly
for open rooms where no floor and ceiling pair gives a clean view. The floor
heights printed by the first pass are a good place to start. They leave out
terrain, so where a boss stands on open ground (Kith'ix) use `--camera-z`.

Write the chosen values into `framing/<dungeon>.json`, one entry per encounter:
`x`, `y`, `scale`, and either `floor` or `camera_z`. Add `"liquid": false` for
an arena where the liquid from `import_wmo_liquid.py` renders badly; Sszorak's ring, for one,
comes out covered in white sheets. See `framing/venomous_abyss_12.1.json`.

### 5. Render

```bash
blender -b scene.blend --python render_arenas.py -- renders \
    --framing framing/<dungeon>.json --encounters <work>/encounters_<map id>.json \
    --ground <work>/ground_<map id>
```

Encounters in the framing file use the picked values; any others get a
first-pass render from their journal position.

### 6. Compress into the app

```bash
python tools/encounter-map-compressor/compress_encounter_maps.py renders
```

This quantises each image with pngquant and copies it, name unchanged, into
`AwowLab/PNG/EncounterMaps/`.

## Files

| File | Runs in | Does |
|------|---------|------|
| `boss_positions.py` | Python | Boss positions in the world, from the DB2 exports |
| `build_scene.py` | Blender | Imports the exported tiles and saves the scene |
| `arena_scene.py` | Blender | Lighting, liquid, see-through surfaces and camera setup shared by the render and sweep |
| `render_arenas.py` | Blender | Renders every arena, named for the app |
| `sweep_arena.py` | Blender | Renders one arena at several scales and heights |
| `contact_sheet.py` | Python | Lays sweep shots out side by side |
| `import_wmo_liquid.py` | Blender | Builds WMO liquid from a wow.export JSON and saves the scene |
| `framing/*.json` | - | Picked framing per dungeon |
