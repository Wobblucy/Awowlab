#!/usr/bin/env python3
"""
Write how big each season creature is in the game: data/creature_sizes.csv

  python creature_sizes.py --build 12.2.0.71601 [--keys more_assignments.json ...] [--cache-wdb <creaturecache.wdb> ...]

The replay's models are all baked to one footprint, so the app needs the size apart.
It is the model as it stands (first frame of its Stand animation, in yards) times
CreatureDisplayInfo.CreatureModelScale and CreatureModelData.ModelScale.

The server can add its own multiplier, which no game table holds. A client that has
met the creature keeps it in Cache/WDB/<language>/creaturecache.wdb; pass those files
to use what they know. About one creature in ten has one. It is in width and height
already; `server` has it apart for the Encounter Preview, which knows a creature by its
display and has the rest of its size from the game's files.

Creatures come from season_nameGroup_assignments.json, and from any --keys in its format;
a later file's look for a creature replaces an earlier one's.
Rows already in the output stay when a key no longer lists them, so a new season keeps
the last one's. Needs numpy and Pillow; the game is read from the local install.
"""
import argparse
import csv
import json
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent / "ability-preview"), str(HERE.parent / "ability-preview" / "prototype")]
import game_files
from export_scene import M2

OUT = HERE.parent.parent / "AwowLab" / "data" / "creature_sizes.csv"

# The server's multiplier for creatures no client of ours has met, estimated from logs: how
# far from its middle melee swings on it land, next to bosses whose size is known. A creature
# cache that knows better wins.
MEASURED = {
    271466: 3.0, 272734: 3.0,   # Azhemoth: swings land up to 12.5 yards out, as on bosses 10 to 15 yards wide
}


def server_scales(paths):
    """{(npc, display): multiplier} from a client's creature cache.

    A record's displays are (u32 display, float multiplier, float chance); the text before
    them varies in length, so they are found by a display this creature is known to have."""
    found = {}
    for path in paths:
        data, at = path.read_bytes(), 24
        if data[:4] != b"BOMW":
            sys.exit(f"{path} is not a creature cache")
        while at + 8 <= len(data):
            npc, size = struct.unpack_from("<II", data, at)
            if not npc:
                break
            found.setdefault(npc, []).append(data[at + 8:at + 8 + size])
            at += 8 + size
    def scale(npc, display):
        for record in found.get(npc, []):
            p = record.find(struct.pack("<I", display))
            if 0 <= p <= len(record) - 12:
                own, chance = struct.unpack_from("<2f", record, p + 4)
                if 0.05 < own < 20 and 0 <= chance <= 1:
                    return own
        return MEASURED.get(npc, 1.0)
    return scale


def extent(game, fdid):
    """(width, height) in yards as the model stands: the larger of its two sides, and its top."""
    model = M2(game, fdid, {0})
    n, o = model.arr(60)
    vertices = np.frombuffer(model.md, np.uint8, 48 * n, o).reshape(-1, 48)
    indices, batches = model.batches()
    # Glows and shadow cards reach far past the body
    solid = [indices[b["start"]:b["start"] + b["count"]] for b in batches if b["blend"] < 2]
    keep = np.unique(np.concatenate(solid or [indices]))
    body = vertices[keep] if len(keep) else vertices
    # Bones in a .skel file aren't read; those models are measured as they were made
    posed = (model.rest_pose(body)[0] if model.arr(44)[0] else body)[:, :12].copy().view("<f4")
    low, high = posed.min(0), posed.max(0)
    return float(max(high[0] - low[0], high[1] - low[1])), float(high[2])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    game_files.add_arguments(ap)
    ap.add_argument("--keys", type=Path, nargs="*", default=[])
    ap.add_argument("--cache-wdb", type=Path, nargs="*", default=[])
    ap.add_argument("--out", type=Path, default=OUT)
    args = ap.parse_args()
    game = game_files.from_arguments(args)
    own = server_scales(args.cache_wdb)

    displays = {}
    for key in [HERE / "season_nameGroup_assignments.json", *args.keys]:
        for row in json.loads(key.read_text(encoding="utf-8")).values():
            if row.get("npcId") and row.get("displayId"):
                displays[int(row["npcId"])] = int(row["displayId"])
    looks = game.by_id("CreatureDisplayInfo", set(displays.values()))
    models = game.by_id("CreatureModelData", {int(r["ModelID"]) for r in looks.values()})
    files = {int(m["FileDataID"]) for m in models.values()}

    def measure(fdid):
        try:
            return fdid, extent(game, fdid)
        except Exception as error:
            print(f"  {fdid}: {type(error).__name__} {error}")
            return fdid, None
    with ThreadPoolExecutor(8) as pool:
        sizes = dict(pool.map(measure, sorted(files)))

    rows = {}
    if args.out.exists():
        with open(args.out, encoding="utf-8", newline="") as f:
            rows = {int(r["npcId"]): (float(r["width"]), float(r["height"]), int(r.get("display") or 0),
                                      float(r.get("server") or 1)) for r in csv.DictReader(f)}
    missing, multiplied = 0, 0
    for npc, display in displays.items():
        look = looks.get(display)
        model = look and models.get(int(look["ModelID"]))
        size = model and sizes.get(int(model["FileDataID"]))
        if not size or min(size) <= 0:
            missing += 1
            continue
        extra = own(npc, display)
        multiplied += extra != 1.0
        scale = float(look["CreatureModelScale"]) * float(model["ModelScale"]) * extra
        rows[npc] = (size[0] * scale, size[1] * scale, display, extra)
    with open(args.out, "w", encoding="utf-8", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(["npcId", "width", "height", "display", "server"])
        out.writerows([npc, f"{w:.2f}", f"{h:.2f}", d, f"{s:g}"] for npc, (w, h, d, s) in sorted(rows.items()))
    print(f"{len(rows)} creatures in {args.out.name}; {missing} without a usable model, "
          f"{multiplied} with the server's own multiplier")


if __name__ == "__main__":
    main()
