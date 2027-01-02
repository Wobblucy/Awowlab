#!/usr/bin/env python3
"""
Spells enemies used in combat logs, added to enemy_spells.txt for build_spell_facts.py.

  python collect_enemy_spells.py LOG [LOG ...]            add what these logs have
  python collect_enemy_spells.py LOG ... --new-season     and drop what was there

Only spell ids are kept: no names, no players.
"""
import argparse
import re
from pathlib import Path

LIST = Path(__file__).resolve().parent / "enemy_spells.txt"
HOSTILE = 0x40     # in the source's flags
# ...  EVENT,source guid,"name",flags,raid flags,target guid,"name",flags,raid flags,spell id,
LINE = re.compile(rb'  (?:SPELL|RANGE)_[A-Z_]+,(?:Creature|Vehicle)-[^,]*,"[^"]*",(0x[0-9a-f]+),[^,]*,'
                  rb'[^,]*,(?:"[^"]*"|nil),[^,]*,[^,]*,(\d+),')


def spells_in(log):
    found = set()
    with open(log, "rb") as f:
        for line in f:
            row = LINE.search(line)
            if row and int(row[1], 16) & HOSTILE:
                found.add(int(row[2]))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--new-season", action="store_true", help="start the list again")
    args = parser.parse_args()

    old = LIST.read_text(encoding="utf-8").splitlines()
    head = [line for line in old if line.startswith("#")]
    had = {int(line) for line in old if line.strip().isdigit()}
    spells = set() if args.new_season else set(had)
    for log in args.logs:
        found = spells_in(log)
        print(f"{log.name}: {len(found)} spells, {len(found - spells)} new")
        spells |= found
    if not spells:
        raise SystemExit("no enemy used a spell in those logs; the list is as it was")
    LIST.write_text("\n".join(head + [str(s) for s in sorted(spells)]) + "\n", encoding="utf-8")
    print(f"{LIST.name}: {len(had)} -> {len(spells)}")


if __name__ == "__main__":
    main()
