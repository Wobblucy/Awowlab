"""Build a dungeon's Blender scene from the tiles headless-map.js exported.

    blender -b --factory-startup --python build_scene.py -- <export folder> <scene>.blend

Imports every tile (or the one world WMO) with the io_scene_wowobj addon, which
places the buildings and models each lists, then saves the scene. The addon has
to be the patched one; see tools/external/wow.export/README.md.
"""

import glob
import os
import sys
import time

import addon_utils
import bpy

folder, scene_path = sys.argv[sys.argv.index("--") + 1:][:2]
folder = os.path.abspath(folder)

bpy.ops.wm.read_factory_settings(use_empty=True)
if addon_utils.enable("io_scene_wowobj", default_set=False) is None:
    sys.exit("the io_scene_wowobj addon is not installed for this Blender")

files = sorted(glob.glob(os.path.join(folder, "adt_*.obj"))) or glob.glob(os.path.join(folder, "wmo_*.obj"))
if not files:
    sys.exit(f"no adt_*.obj or wmo_*.obj in {folder}")

# All in one call: neighbouring tiles list the same buildings, and the addon only
# skips the ones it has placed within a call. Emissive materials would glow over
# the floor in a top-down shot.
started = time.time()
bpy.ops.import_scene.wowobj(directory=folder + os.sep, files=[{"name": os.path.basename(f)} for f in files],
                            createEmissiveMaterials=False, importUVAnimations=False)
print(f"imported {len(files)} files in {time.time() - started:.0f} s", flush=True)

bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(scene_path), compress=True)
print(f"saved {scene_path}: {len(bpy.data.objects)} objects")
