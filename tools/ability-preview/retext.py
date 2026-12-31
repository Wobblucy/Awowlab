#!/usr/bin/env python3
"""
Write a scene's descriptions again, after a change to how they are worked out. Nothing else
in it changes, so write_recipe.py can follow at once.

  python retext.py SCENE_DIR JOURNAL_ENCOUNTER --build 12.2.0.71601
"""
import argparse
import json
from collections import Counter
from pathlib import Path

import boss_guide
import game_files
from build_preview import Text, all_amounts


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("encounter", type=int)
    game_files.add_arguments(ap)
    args = ap.parse_args()
    game = game_files.from_arguments(args)
    row = game.by_id("JournalEncounter", {args.encounter})[args.encounter]
    tuning = boss_guide.Tuning(game, int(row["DungeonEncounterID"]))
    boss, abilities = (json.loads((args.scene / f).read_bytes()) for f in ("boss.json", "summary.json"))
    on = Counter()
    for e in (e for f in boss["phases"] for e in f["entries"]):
        on[e["spell"]] |= e["difficulties"]
    texts = [Text(game, d, tuning) for d in boss_guide.DIFFICULTIES]
    for a in abilities:
        used_on = on[a["spell"]] or 15
        text, estimated = all_amounts([t.resolve(a["spell"]) if used_on >> i & 1 else None for i, t in enumerate(texts)])
        if text != a["description"]:
            print(f"{a['spell']} {a['name']}\n  - {a['description']}\n  + {text}")
        a["description"], a["estimated"] = text, estimated
    (args.scene / "summary.json").write_text(json.dumps(abilities), encoding="utf-8")


if __name__ == "__main__":
    main()
