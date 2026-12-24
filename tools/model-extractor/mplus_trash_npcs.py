#!/usr/bin/env python3
"""
List the npc ids of each season dungeon's Mythic+ trash, from the game files.

    python mplus_trash_npcs.py <tables-folder> [--db2 <exports>] [--out trash_npcs.txt]

The client counts enemy forces itself, so each dungeon's Mythic+ scenario lists
its trash as kill criteria, by npc id. That gives the ids before any log exists.
It does not give what they look like: the display comes from the server, so the
ids still go through wowhead_displayids.py.

<tables-folder> holds Criteria.json, CriteriaTree.json, Scenario.json and
ScenarioStep.json, written by tools/external/wow.export/scripts/headless-tables.js.
The dungeons are TARGET_INSTANCES in tools/icon-culler/config.py.

Bosses are not here, apart from a few old ones: a boss kill is counted by its
encounter, not its npc.
"""

import argparse
import collections
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parent / "icon-culler"))
from config import TARGET_INSTANCES  # noqa: E402
from db2_layouts import DEFAULT_VERSION, resolve_db2_dir  # noqa: E402
from resolve_models import load_rows  # noqa: E402

KILL_NPC = 0          # Criteria.Type: kill a creature, Asset is its npc id
DEFEAT_ENCOUNTER = 165  # Criteria.Type: Asset is a DungeonEncounter id
CHALLENGE_MODE = 1    # Scenario.Type of a Mythic+ run


def instance_encounters(db2_dir, version):
    """journal instance id -> its dungeon encounter ids"""
    found = collections.defaultdict(set)
    for row_id, row in load_rows(db2_dir, "journalencounter", version).items():
        spot = re.search(rf"\],{row_id},(\d+),(\d+),", row)
        if spot:
            found[int(spot[1])].add(int(spot[2]))
    return found


def trash_by_instance(tables, encounters):
    """journal instance id -> {npc id: enemy forces it counts for}"""
    def table(name):
        return json.loads((Path(tables) / f"{name}.json").read_text(encoding="utf-8"))

    criteria = {row["ID"]: row for row in table("Criteria")}
    tree = {row["ID"]: row for row in table("CriteriaTree")}
    children = collections.defaultdict(list)
    for row in tree.values():
        children[row["Parent"]].append(row["ID"])
    steps = collections.defaultdict(list)
    for row in table("ScenarioStep"):
        steps[row["ScenarioID"]].append(row["CriteriatreeID"])

    def under(node, depth=0):
        yield node
        if depth < 8:
            for child in children[node]:
                yield from under(child, depth + 1)

    found = collections.defaultdict(dict)
    for scenario in table("Scenario"):
        if scenario["Type"] != CHALLENGE_MODE:
            continue
        goals = [(criteria[tree[n]["CriteriaID"]], tree[n])
                 for root in steps[scenario["ID"]] for n in under(root)
                 if n in tree and tree[n]["CriteriaID"] in criteria]
        beaten = {c["Asset"] for c, _ in goals if c["Type"] == DEFEAT_ENCOUNTER}
        for instance in TARGET_INSTANCES:
            if beaten & encounters[instance]:
                for c, node in goals:
                    if c["Type"] == KILL_NPC and c["Asset"]:
                        found[instance][c["Asset"]] = node["Amount"]
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tables")
    parser.add_argument("--db2")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    parser.add_argument("--out", help="write the npc ids here, one per line")
    args = parser.parse_args()

    db2_dir = Path(resolve_db2_dir(args.db2, args.version))
    found = trash_by_instance(args.tables, instance_encounters(db2_dir, args.version))
    for instance in TARGET_INSTANCES:
        ids = sorted(found.get(instance, ()))
        print(f"{instance}: {len(ids)} npcs" + (f"  {','.join(map(str, ids))}" if ids else "  (no Mythic+ scenario)"))
    every = sorted({i for ids in found.values() for i in ids})
    print(f"{len(every)} npc ids in all")
    if args.out:
        Path(args.out).write_text("".join(f"{i}\n" for i in every), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
