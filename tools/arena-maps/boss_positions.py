#!/usr/bin/env python3
"""Where each boss of a dungeon or raid stands, from the DB2 text exports.

    python boss_positions.py <map id> [<map id> ...] --out-dir <folder>

The Adventure Guide gives a boss a spot on one of the instance's map floors, and
that floor's assignment gives the world rectangle it covers. Writes
encounters_<map id>.json for headless-map.js and render_arenas.py. There is no
height in the data; sweep_arena.py finds it.

Reads journalencounter, journalinstance, dungeonencounter and uimapassignment.
"""

import argparse
import json
import re
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TOOLS / "spell-data-generator"))
from db2_layouts import DEFAULT_VERSION, resolve_db2_dir, verify_layout, find_export
from build_boss_rules import records

SPOT = re.compile(r"\[([-\d.eE]+),([-\d.eE]+)\],((?:-?\d+,)*-?\d+)$")
ASSIGNMENT = re.compile(r"\[[^\]]+\],\[[^\]]+\],\[([^\]]+)\],(\d+),(\d+),(\d+),(\d+),")


def table(db2_dir, name, version):
    path = find_export(db2_dir, name)
    if path is None:
        sys.exit(f"{name} is not in {db2_dir}")
    verify_layout(path, name, version)
    return records(path)


def boss_positions(db2_dir, map_ids, version=DEFAULT_VERSION):
    """{map id: [{encounter_id, label, world_x, world_y, ui_map}]}"""
    # A floor's rectangle: x and y of one corner, a height, then the other's
    floors = {}
    for _, text in table(db2_dir, "uimapassignment", version):
        match = ASSIGNMENT.match(text)
        if match:
            bounds = [float(v) for v in match[1].split(",")]
            ui_map, order, map_id = int(match[3]), int(match[4]), int(match[5])
            known = floors.get((map_id, ui_map))
            if known is None or order < known[0]:
                floors[(map_id, ui_map)] = (order, bounds)

    log_names, map_of = {}, {}
    for row_id, text in table(db2_dir, "dungeonencounter", version):
        name, _, rest = text.partition(f",{row_id},")
        log_names[row_id] = name
        first = rest.split(",", 1)[0]
        map_of[row_id] = int(first) if first.isdigit() else 0

    found = {map_id: [] for map_id in map_ids}
    for _, text in table(db2_dir, "journalencounter", version):
        spot = SPOT.search(text)
        if not spot:
            continue
        # id, instance, dungeon encounter, order, first section, floor, ...
        fields = [int(v) for v in spot[3].split(",")]
        encounter, ui_map = fields[2], fields[5]
        map_id = map_of.get(encounter)
        if map_id not in found:
            continue
        floor = floors.get((map_id, ui_map))
        if floor is None:
            print(f"  {log_names[encounter]}: floor {ui_map} has no place on map {map_id}")
            continue
        x0, y0, _, x1, y1, _ = floor[1]
        across, down = float(spot[1]), float(spot[2])
        # Up the map is +x and left is +y
        found[map_id].append({"encounter_id": encounter, "label": log_names[encounter],
                              "world_x": round(x1 - down * (x1 - x0), 2),
                              "world_y": round(y1 - across * (y1 - y0), 2), "ui_map": ui_map})
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("maps", type=int, nargs="+")
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--db2-dir")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    args = parser.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    positions = boss_positions(resolve_db2_dir(args.db2_dir, args.version), args.maps, args.version)
    for map_id, encounters in positions.items():
        path = out_dir / f"encounters_{map_id}.json"
        path.write_text(json.dumps({"map_id": map_id, "encounters": encounters}, indent=2), encoding="utf-8")
        print(f"map {map_id}: {len(encounters)} bosses -> {path}")
        for e in encounters:
            print(f"  {e['encounter_id']:5} {e['world_x']:9.1f} {e['world_y']:9.1f}  floor {e['ui_map']}  {e['label']}")


if __name__ == "__main__":
    main()
