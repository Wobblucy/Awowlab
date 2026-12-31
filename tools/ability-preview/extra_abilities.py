#!/usr/bin/env python3
"""
Abilities the boss's guide has no entry of its own for, made from the pieces of those it has: one colour of a crystal, a pool
as big as it is in the fight, something that stays where it landed. A plan casts them by a number the game has for that spell.

  python extra_abilities.py SCENE_DIR ROOMS.json      puts them into the scene's summary.json, for write_recipe.py

write_addon_fight.py takes them from ROOMS.json by itself. "made" there is a list of
  { "spell", "name", "cast": ms, "stays": true for what lies there and is no cast, "map": [ yards, red, green, blue ],
    "items": [ { "of": ability to take them from, "model": only this one, "not": [ models ], "on_was": only those on it,
                 and anything else takes the place of what the item had } ] }
They aren't among the boss's abilities, so the Encounter Preview doesn't list them.
"""
import argparse
import copy
import json
from pathlib import Path

PICKS = ("of", "model", "not", "on_was")


def add(abilities, rooms):
    """The abilities with those of `rooms` among them. Doing it again changes nothing."""
    made = rooms.get("made", [])
    ours = {one["spell"] for one in made}
    abilities = [a for a in abilities if a["spell"] not in ours]
    by_spell = {a["spell"]: a for a in abilities}
    for one in made:
        items = []
        for wish in one["items"]:
            source = [i for i in by_spell[wish["of"]]["items"]
                      if wish.get("model", i["model"]) == i["model"] and i["model"] not in wish.get("not", []) and wish.get("on_was", i["on"]) == i["on"]]
            if not source:
                raise SystemExit(f"{one['spell']}: {wish['of']} has nothing like that")
            items += [copy.deepcopy(i) | {k: v for k, v in wish.items() if k not in PICKS} | {"spell": one["spell"]} for i in source]
        like = by_spell[one["items"][0]["of"]]
        abilities.append(like | {"spell": one["spell"], "name": one["name"], "description": "", "adds": [], "facts": [], "notes": {}, "moves": 0, "items": items,
                                 "castMs": one.get("cast", 0), "lengthMs": max(i["end"] for i in items) + 800})
    return abilities


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("rooms", type=Path)
    args = ap.parse_args()
    file = args.scene / "summary.json"
    abilities = add(json.loads(file.read_bytes()), json.loads(args.rooms.read_text(encoding="utf-8")))
    file.write_text(json.dumps(abilities, ensure_ascii=False), encoding="utf-8")
    print(f"{file}: {len(abilities)} abilities")


if __name__ == "__main__":
    main()
