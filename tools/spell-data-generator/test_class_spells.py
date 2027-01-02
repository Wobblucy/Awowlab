#!/usr/bin/env python3
"""
Check the class spell table against spells whose nature is known: the
Retribution buttons are in it, the procs that fire around them are not.

Needs a DB2 text export; pass its folder, or set AWOWLAB_DB2_DIR. Without one
the checks are skipped.

Run:  python tools/spell-data-generator/test_class_spells.py "<db2 folder>"
"""

import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from build_class_spells import (FLAG_DEFENSIVE, FLAG_ESSENTIAL, FLAG_UTILITY, FLAG_IMMUNITY, FLAG_PERSONAL_DEFENSIVE, FLAG_RAID, SOURCE_FAMILY_ONLY,
                                SOURCE_OVERRIDE, build)

PALADIN = 2
RETRIBUTION = 70

# Pressed: taught by a skill line, a spec, a talent, or put on a button
PRESSED = {
    31884: "Avenging Wrath",
    642: "Divine Shield",
    20271: "Judgment",
    24275: "Hammer of Wrath",
    184575: "Blade of Justice",
    383328: "Final Verdict",       # replaces Templar's Verdict
    53385: "Divine Storm",
    255937: "Wake of Ashes",
    343527: "Execution Sentence",
    375576: "Divine Toll",
    427453: "Hammer of Light",     # put on Wake of Ashes' button by Light's Guidance
}

# Fired, not pressed
PROCS = {
    408385: "Crusading Strikes",
    1236942: "Divine Hammer",
    198137: "Divine Hammer",
    431398: "Empyrean Hammer",
    461867: "Sacrosanct Crusade",
}


# Flags: defensives carry them, burst and rotation spells and utility don't
DEFENSIVE = {498: "Divine Protection", 633: "Lay on Hands", 871: "Shield Wall", 97462: "Rallying Cry"}
PERSONAL_DEFENSIVE = {498: "Divine Protection", 871: "Shield Wall", 22812: "Barkskin"}
IMMUNE = {642: "Divine Shield", 45438: "Ice Block"}
NO_FLAGS = {31884: "Avenging Wrath", 383328: "Final Verdict", 255937: "Wake of Ashes", 1044: "Blessing of Freedom",
            1719: "Recklessness", 190319: "Combustion"}

# The Cooldown Manager lists, per spec: (spell, spec, name)
RET, FIRE, FURY = 70, 63, 72
ESSENTIAL = [(31884, RET, "Avenging Wrath"), (255937, RET, "Wake of Ashes"), (20271, RET, "Judgment"),
             (190319, FIRE, "Combustion"), (1719, FURY, "Recklessness")]
UTILITY = [(1044, RET, "Blessing of Freedom"), (6940, RET, "Blessing of Sacrifice"), (642, RET, "Divine Shield"),
           (96231, RET, "Rebuke")]

# What a raid plans around, for the spec that brings it, and what only looks like it
BLOOD, RESTO_SHAMAN, HOLY_PRIEST, HOLY_PALADIN, FROST, HAVOC = 250, 264, 257, 65, 64, 577
RAID = [(51052, BLOOD, "Anti-Magic Zone"), (97462, FURY, "Rallying Cry"), (98008, RESTO_SHAMAN, "Spirit Link Totem"),
        (108280, RESTO_SHAMAN, "Healing Tide Totem"), (114052, RESTO_SHAMAN, "Ascendance"),
        (64843, HOLY_PRIEST, "Divine Hymn"), (31821, HOLY_PALADIN, "Aura Mastery"), (80353, FROST, "Time Warp"),
        (2825, RESTO_SHAMAN, "Bloodlust"), (196718, HAVOC, "Darkness")]
NOT_RAID = [(48792, BLOOD, "Icebound Fortitude"), (48707, BLOOD, "Anti-Magic Shell"), (45438, FROST, "Ice Block"),
            (108271, RESTO_SHAMAN, "Astral Shift"), (642, HOLY_PALADIN, "Divine Shield"), (31884, RET, "Avenging Wrath"),
            (19236, HOLY_PRIEST, "Desperate Prayer"), (6940, RET, "Blessing of Sacrifice")]
DEFENSIVE_FLAGS = FLAG_DEFENSIVE | FLAG_PERSONAL_DEFENSIVE | FLAG_IMMUNITY


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("AWOWLAB_DB2_DIR")
    if not folder or not Path(folder).exists():
        print("SKIPPED: no DB2 export folder given")
        return 77      # CTest's "skipped" (tests/CMakeLists.txt)

    table = build(Path(folder))
    classes = {}
    sources = {}
    flags = {}
    for (spell, _spec), (class_id, source, spell_flags) in table.items():
        classes.setdefault(spell, set()).add(class_id)
        sources.setdefault(spell, set()).add(source)
        flags[spell] = flags.get(spell, 0) | spell_flags

    failures = []
    checks = len(PRESSED) + len(PROCS) + 3 + len(ESSENTIAL) + len(UTILITY) + len(DEFENSIVE) + len(PERSONAL_DEFENSIVE) + len(IMMUNE) + len(NO_FLAGS) + len(RAID) + len(NOT_RAID)
    for wanted, flag, what in ((DEFENSIVE, FLAG_DEFENSIVE, "defensive"),
                               (PERSONAL_DEFENSIVE, FLAG_PERSONAL_DEFENSIVE, "personal defensive"),
                               (IMMUNE, FLAG_IMMUNITY, "immunity")):
        for spell, name in wanted.items():
            if not flags.get(spell, 0) & flag:
                failures.append(f"{name} ({spell}) should be flagged {what}")
    for spell, name in NO_FLAGS.items():
        if flags.get(spell, 0) & DEFENSIVE_FLAGS:
            failures.append(f"{name} ({spell}) should carry no defensive flags")
    for wanted, flag, what in ((ESSENTIAL, FLAG_ESSENTIAL, "essential"), (UTILITY, FLAG_UTILITY, "utility")):
        for spell, spec, name in wanted:
            spec_flags = table.get((spell, spec), (0, 0, 0))[2]
            if not spec_flags & flag:
                failures.append(f"{name} ({spell}) should be {what} for spec {spec}")
    for wanted, raid in ((RAID, True), (NOT_RAID, False)):
        for spell, spec, name in wanted:
            entry = table.get((spell, spec)) or table.get((spell, 0))
            if entry is None:
                failures.append(f"{name} ({spell}) isn't in the table")
            elif bool(entry[2] & FLAG_RAID) != raid:
                failures.append(f"{name} ({spell}) should {'' if raid else 'not '}be a raid cooldown for spec {spec}")
    if table.get((1044, RET), (0, 0, 0))[2] & FLAG_ESSENTIAL:
        failures.append("Blessing of Freedom should not be essential")
    for spell, name in PRESSED.items():
        if PALADIN not in classes.get(spell, set()):
            failures.append(f"{name} ({spell}) should be a Paladin spell")
        if not sources.get(spell, set()) - {SOURCE_FAMILY_ONLY}:
            failures.append(f"{name} ({spell}) is pressed but isn't taught")
    for spell, name in PROCS.items():
        # A proc may be listed as the class's spell, but never as taught
        if sources.get(spell, set()) - {SOURCE_FAMILY_ONLY}:
            failures.append(f"{name} ({spell}) is a proc but is taught")
    if SOURCE_OVERRIDE not in sources.get(427453, set()):
        failures.append("Hammer of Light should come in as a button override")
    if not any(spec == RETRIBUTION for (_spell, spec) in table):
        failures.append("no Retribution spec spells at all")

    for failure in failures:
        print("FAIL:", failure)
    print(f"{checks - len(failures)} of {checks} checks passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
