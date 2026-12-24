#!/usr/bin/env python3
"""
Bring the season model key up to a new season.

    python update_season_key.py --reports <wcl_cache> [--reports <another>]
                                [--ids ids.tsv] [--displays wh.tsv] [--season-only]

season_nameGroup_assignments.json says which model each creature (by npc id)
uses, season_model_fdids.txt which models that takes. This keeps every creature
already there, so replays of past seasons keep their models, and

  - works each one's model out again from its display id, taking a boss's or
    add's display from the Adventure Guide
  - adds the Guide's bosses and adds for the season (TARGET_INSTANCES in
    tools/icon-culler/config.py) whose npc id a cached WarcraftLogs report has
  - takes npc ids from --ids as well, npcId<TAB>name<TAB>instance lines (journal
    instance ids, joined by + when a creature is in several), for a season no
    report covers yet. A name counts only inside its own instance, and may be a
    letter or two off the Guide's ("Arcanotron" for its "Arcanoton")
  - adds creatures from --displays, npcId<TAB>displayId[<TAB>name] lines, for
    trash, whose display no client table has (see wowhead_displayids.py)

--season-only drops the creatures that are not this season's, so the pack only
carries what the season's replays draw; an older season's replay then shows the
plain markers. A creature is this season's when the Guide names it in one of
the season's instances, or a report, --ids or --displays has its npc id.

Reports are only read. Prints the season's creatures still without an npc id.
"""

import argparse
import difflib
import json
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parent / "icon-culler"))
from config import TARGET_INSTANCES  # noqa: E402
from db2_layouts import DEFAULT_VERSION, resolve_db2_dir  # noqa: E402
from resolve_models import ModelResolver, journal_creatures, load_rows  # noqa: E402

KEY = HERE / "season_nameGroup_assignments.json"
FDIDS = HERE / "season_model_fdids.txt"


def season_fights(db2_dir, version):
    """(raid encounter ids, map ids) of the season's instances"""
    encounters, maps = set(), set()
    for row_id, row in load_rows(db2_dir, "journalencounter", version).items():
        spot = re.search(rf"\],{row_id},(\d+),(\d+),", row)
        if spot and int(spot[1]) in TARGET_INSTANCES:
            encounters.add(int(spot[2]))
    for row_id, row in load_rows(db2_dir, "dungeonencounter", version).items():
        spot = re.search(rf",{row_id},(\d+),", row)
        if spot and row_id in encounters:
            maps.add(int(spot[1]))
    return encounters, maps


def report_npcs(folders, encounters, maps):
    """name -> npc ids, from the cached reports of the season's instances. Other
    reports would lend a name's npc ids from elsewhere (Xal'atath is in most
    dungeons)."""
    npcs = {}
    for folder in folders:
        for meta in Path(folder).glob("*/report_meta.json"):
            try:
                report = json.loads(meta.read_text(encoding="utf-8"))
            except (OSError, ValueError):
                continue
            actors = report.get("actors", [])
            # WarcraftLogs numbers a PTR raid boss 50000 up, and a keystone run
            # by its map, some ten thousands up
            fights = {f.get("encounterID") or 0 for f in report.get("fights", [])}
            if not any(f % 50000 in encounters or (f > 10000 and f % 10000 in maps) for f in fights):
                continue
            for actor in actors:
                if actor.get("type") == "NPC" and actor.get("gameID"):
                    npcs.setdefault(actor["name"], set()).add(int(actor["gameID"]))
    return npcs


def listed_npcs(path):
    """(instance, name) -> npc ids, from an --ids file"""
    found = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        if len(parts) >= 3 and parts[0].isdigit():
            for instance in parts[2].split("+"):
                if instance.isdigit():
                    found.setdefault((int(instance), parts[1]), set()).add(int(parts[0]))
    return found


def listed_ids(listed, instance, name):
    """The ids --ids gives a Guide creature: its name in its instance, else the
    one name there that is nearly the same."""
    if (instance, name) in listed:
        return listed[(instance, name)]
    near = difflib.get_close_matches(name, [n for i, n in listed if i == instance], n=1, cutoff=0.9)
    return listed[(instance, near[0])] if near else set()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--reports", action="append", default=[])
    parser.add_argument("--ids")
    parser.add_argument("--displays")
    parser.add_argument("--season-only", action="store_true")
    parser.add_argument("--db2")
    parser.add_argument("--old-version", default="12.1",
                        help="its exports still name creatures the new Guide dropped or renamed")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    args = parser.parse_args()

    db2_dir = Path(resolve_db2_dir(args.db2, args.version))
    resolver = ModelResolver(db2_dir, args.version)
    guide = {name: display for name, _, display in journal_creatures(db2_dir, args.version)}
    old_dir = db2_dir.parent / args.old_version
    if old_dir.is_dir():
        guide = {name: display for name, _, display in journal_creatures(old_dir, args.old_version)} | guide
    npcs = report_npcs(args.reports, *season_fights(db2_dir, args.version))
    listed = listed_npcs(args.ids) if args.ids else {}
    instance_of = {}
    for row_id, row in load_rows(db2_dir, "journalencounter", args.version).items():
        spot = re.search(rf"\],{row_id},(\d+),", row)
        if spot:
            instance_of[row_id] = int(spot[1])
    key = json.loads(KEY.read_text(encoding="utf-8"))

    def entry(npc_id, display, source):
        fdid = resolver.display_to_m2(display)[1]
        return fdid and {"customShapeName": f"model_{fdid}", "npcId": str(npc_id) if npc_id else None,
                         "displayId": str(display), "m2_fdid": fdid, "source": source}

    changed, dropped = [], []
    for name, info in list(key.items()):
        # What a boss row's display was read from before was its own row number
        display = guide.get(re.sub(r" \(\d+\)$", "", name)) if info["source"] == "boss" else int(info["displayId"])
        fresh = display and entry(info["npcId"], display, info["source"])
        if not fresh:
            dropped.append(name)
            del key[name]
        elif fresh != info:
            if fresh["m2_fdid"] != info["m2_fdid"]:
                changed.append(name)
            key[name] = fresh

    known = {int(v["npcId"]) for v in key.values() if v["npcId"]}
    added, waiting = [], []

    def add(name, npc_id, display, source):
        fresh = entry(npc_id, display, source)
        if fresh and npc_id not in known:
            # The names are labels: a second creature of one name gets its id too
            taken = name in key and key[name]["npcId"]
            key[f"{name} ({npc_id})" if taken else name] = fresh
            known.add(npc_id)
            added.append(name)

    for name, encounter, display in journal_creatures(db2_dir, args.version, set(TARGET_INSTANCES)):
        ids = npcs.get(name, set()) | listed_ids(listed, instance_of.get(encounter), name)
        for npc_id in sorted(ids):
            add(name, npc_id, display, "boss")
        if not ids:
            waiting.append(name)
    if args.displays:
        names = {i: n for n, ids in npcs.items() for i in ids}
        for line in Path(args.displays).read_text(encoding="utf-8").splitlines():
            parts = line.split("\t")
            if len(parts) >= 2 and parts[0].isdigit() and parts[1].isdigit():
                npc_id = int(parts[0])
                add(parts[2] if len(parts) > 2 else names.get(npc_id, f"npc {npc_id}"), npc_id, int(parts[1]), "trash")

    past = []
    if args.season_only:
        season_names = {name for name, _, _ in journal_creatures(db2_dir, args.version, set(TARGET_INSTANCES))}
        season_ids = {i for ids in npcs.values() for i in ids} | {i for ids in listed.values() for i in ids}
        if args.displays:
            season_ids |= {int(line.split("\t")[0]) for line in Path(args.displays).read_text(encoding="utf-8").splitlines()
                           if line.split("\t")[0].isdigit()}
        for name, info in list(key.items()):
            if info["source"] == "boss":
                ours = re.sub(r" \(\d+\)$", "", name) in season_names
            else:
                ours = bool(info["npcId"]) and int(info["npcId"]) in season_ids
            if not ours:
                past.append(name)
                del key[name]

    KEY.write_text(json.dumps(dict(sorted(key.items())), indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    models = sorted({v["m2_fdid"] for v in key.values()})
    FDIDS.write_text("".join(f"{m}\n" for m in models), encoding="utf-8", newline="\n")
    print(f"{len(changed)} creatures had the wrong model: {', '.join(changed)}")
    print(f"{len(dropped)} dropped, their display is not known: {', '.join(dropped)}")
    print(f"{len(added)} added: {', '.join(added)}")
    if args.season_only:
        print(f"{len(past)} of past seasons left out: {', '.join(past)}")
    print(f"{len(waiting)} of the season's bosses and adds have no npc id yet: {', '.join(waiting)}")
    print(f"{len(key)} creatures, {len(models)} models")


if __name__ == "__main__":
    main()
