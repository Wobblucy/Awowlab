#!/usr/bin/env python3
"""
Build the class spell table: every spell a class or spec is taught, and the
spells those replace on the button.

A spell in this table is one a player puts on their bars. A spell a player
casts that is not in it fired on its own: a proc, or an effect riding another
spell. The benchmark's role suggestions use that, and the icon pack uses the
list for class icons.

Taught comes from Blizzard's own tables:
  - skilllineability      spells of a class skill line
  - specializationspells  spec abilities (and the base spell each replaces)
  - traitdefinition       talents and hero talents
Then button overrides are followed: an aura that replaces a button (aura type
332) on a taught spell, or on a spell a taught spell triggers, puts its target
in the table too. That is how Final Verdict and Hammer of Light get in. Procs
never do: nothing overrides a button with them.

The class of every spell is its class family in spellclassoptions.

Every table is read by column positions recorded per layout hash below. A dump
whose shape is not listed stops the build: these tables move columns between
game versions, and a stale position reads the wrong field without an error.

Each spell also carries flags from Blizzard's own groupings:
  - defensive: in spell label 930, a set of 77 defensive, survival and raid
    cooldowns (Shield Wall, Ice Block, Rallying Cry, Divine Hymn, Vanish...)
  - personal defensive: in spell label 1284, 22 personal damage reductions
    (Shield Wall, Barkskin, Divine Protection, Blur...)
  - immunity: an aura making the caster immune to a school (Divine Shield)
  - essential / utility: the spec's Cooldown Manager lists (cooldownset and
    cooldownsetspell). Essential is the damage kit (Avenging Wrath, Judgment,
    Templar's Verdict); Utility is everything else a player presses (Blessing
    of Sacrifice, Divine Steed, Rebuke, the defensives). These are per spec.
  - raid: a cooldown a raid plans around, for more than the player pressing
    it. For a healer, anything on the Essential list that isn't a personal
    defensive (Spirit Link Totem, Aura Mastery, Rewind); how long its cooldown
    is, is for the reader to check. For everyone, a spell of label 930 that
    reaches the raid (Anti-Magic Zone, Rallying Cry), haste for the raid
    (Bloodlust and its like) and area damage taken by the raid (Zephyr), plus
    the few the tables don't give away (RAID_BY_HAND).
The labels are unnamed in the data; what they mean is read from what is in
them, and test_class_spells.py pins known spells so a renumbered label fails.

Output: AwowLab/data/class_spells_<version>.bin
  [count: u32] then count records of
  [spell_id: u32][class_id: u8][source: u8][spec_id: u16][flags: u8][pad: 3],
  sorted by spell_id. spec_id is 0 for a spell the whole class has. A spell
  taught to several specs has one record per spec. Source 5 marks a class
  spell nobody is taught.

Usage:
  python build_class_spells.py [db2_folder] [--version 12.1] [--out path]
"""

import argparse
import re
import struct
import sys
from collections import defaultdict, deque
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from db2_layouts import DEFAULT_VERSION, LayoutMismatch, find_export, read_layout_hash, record_build, resolve_db2_dir
from extract_spell_gcd import CLASS_SKILL_LINES, SKILLLINEABILITY_COLUMNS

REPO = Path(__file__).resolve().parent.parent.parent

# Class family (spellclassoptions) -> class id (ChrClasses)
FAMILY_TO_CLASS = {
    4: 1,     # Warrior
    10: 2,    # Paladin
    9: 3,     # Hunter
    8: 4,     # Rogue
    6: 5,     # Priest
    15: 6,    # Death Knight
    11: 7,    # Shaman
    3: 8,     # Mage
    5: 9,     # Warlock
    53: 10,   # Monk
    7: 11,    # Druid
    107: 12,  # Demon Hunter
    224: 13,  # Evoker
}

CLASS_NAME_TO_ID = {
    "Warrior": 1, "Paladin": 2, "Hunter": 3, "Rogue": 4, "Priest": 5, "DeathKnight": 6, "Shaman": 7,
    "Mage": 8, "Warlock": 9, "Monk": 10, "Druid": 11, "DemonHunter": 12, "Evoker": 13,
}

# How a spell got into the table
SOURCE_SKILL_LINE = 1
SOURCE_SPEC = 2
SOURCE_TALENT = 3
SOURCE_OVERRIDE = 4
# In a class's family but taught to nobody: it fires on its own (a proc, or an
# effect riding another spell). Kept so a reader can tell "the class's, not
# pressed" from "not a class spell at all" (racials, items, potions).
SOURCE_FAMILY_ONLY = 5

# Flags
FLAG_DEFENSIVE = 1
FLAG_PERSONAL_DEFENSIVE = 2
FLAG_IMMUNITY = 4
FLAG_ESSENTIAL = 8
FLAG_UTILITY = 16
FLAG_RAID = 32

# Cooldown Manager categories (Enum.CooldownViewerCategory)
CDM_ESSENTIAL = 0
CDM_UTILITY = 1

LABEL_DEFENSIVE = 930
LABEL_PERSONAL_DEFENSIVE = 1284
AURA_SCHOOL_IMMUNITY = 39
AURA_HASTE_ALL = 193
AURA_AREA_DAMAGE_AVOIDED = 229

# Who an effect reaches: allies around a point, and the caster's whole raid
TARGET_ALLIES_AT_POINT = 31
TARGET_CASTERS_RAID = 56
RAID_TARGETS = {TARGET_ALLIES_AT_POINT, TARGET_CASTERS_RAID}

HEALER_SPECS = {65, 105, 256, 257, 264, 270, 1468}

# Raid cooldowns nothing above finds
RAID_BY_HAND = {
    196718: "Darkness",         # its area doesn't say who it covers
    403631: "Breath of Eons",   # the raid's damage window; label 930, but on no list
    442204: "Breath of Eons",   # the same, as Scalecommander casts it
}

# Column positions per layout hash, counted after the "ID:" prefix
SPECIALIZATIONSPELLS_COLUMNS = {
    "fa4367b5": {"spec": 2, "spell": 3, "overrides": 4},
}
SPELLCLASSOPTIONS_COLUMNS = {
    "dfe6b427": {"spell": 0, "family": 2},  # 12.0
    "1f8e4fd7": {"spell": 0, "family": 2},  # 12.1, same positions
}
TRAITDEFINITION_COLUMNS = {
    "060a9f4c": {"spell": -4},
}
COOLDOWNSET_COLUMNS = {
    "833402ce": {"spec": 1},  # 12.0
    "aa6c140c": {"spec": 1},  # 12.1
}
COOLDOWNSETSPELL_COLUMNS = {
    "b5a471f2": {"set": 1, "spell": 2, "category": 3},  # 12.0
    "0ac7b8f5": {"set": 1, "spell": 2, "category": 3},  # 12.1
}
SPELLLABEL_COLUMNS = {
    "2b9f0138": {"label": 0, "spell": 1},
}
SPELLEFFECT_COLUMNS = {
    # Aura type, effect type, the spell an effect triggers, the effect's amount
    # (for an override aura, the spell it puts on the button), the two targets
    # it reaches, and the spell the effect belongs to (always last)
    "5362e3d4": {"aura": 0, "effect": 3, "trigger": 15, "amount": 22, "targets": (-3, -2), "spell": -1},
}

EFFECT_APPLY_AURA = 6
AURA_OVERRIDE_BUTTON = 332
# Overrides are followed through this many triggered spells
MAX_TRIGGER_DEPTH = 3


def open_export(db2_dir, name, columns_by_hash):
    path = find_export(db2_dir, name)
    if path is None:
        raise FileNotFoundError(f"{name}: no export in {db2_dir}")
    layout = read_layout_hash(path)
    columns = columns_by_hash.get(layout)
    if columns is None:
        raise LayoutMismatch(
            f"\n{name}: unrecognized layout hash {layout}\n"
            f"  file: {path}\n"
            f"  known: {', '.join(sorted(columns_by_hash))}\n\n"
            f"  Dump a row, find the columns this script reads, and add them to\n"
            f"  {name.upper()}_COLUMNS in {Path(__file__).name} before trusting the build.\n")
    return path, columns


def rows(path):
    """Each row's fields after the "ID:" prefix. Arrays stay split on commas,
    so only columns before the first array, or counted from the end, are safe."""
    with open(path, "r", encoding="utf-8-sig", errors="replace") as f:
        for line in f:
            if line.startswith("Layout:") or ":" not in line:
                continue
            yield line.split(":", 1)[1].strip().split(",")


def to_int(text):
    text = text.strip().strip("[]")
    return int(float(text)) if text else 0


def read_class_families(db2_dir):
    path, col = open_export(db2_dir, "spellclassoptions", SPELLCLASSOPTIONS_COLUMNS)
    families = {}
    for f in rows(path):
        try:
            families[to_int(f[col["spell"]])] = to_int(f[col["family"]])
        except (ValueError, IndexError):
            continue
    return families


def read_skill_line_spells(db2_dir):
    path = find_export(db2_dir, "skilllineability")
    if path is None:
        raise FileNotFoundError(f"skilllineability: no export in {db2_dir}")
    col = SKILLLINEABILITY_COLUMNS.get(read_layout_hash(path))
    if col is None:
        raise LayoutMismatch(f"\nskilllineability: unrecognized layout hash {read_layout_hash(path)}")
    taught = []   # (spell, class)
    for f in rows(path):
        try:
            line = to_int(f[col["skillline"]])
            spell = to_int(f[col["spell"]])
        except (ValueError, IndexError):
            continue
        if line in CLASS_SKILL_LINES and spell > 0:
            taught.append((spell, CLASS_NAME_TO_ID[CLASS_SKILL_LINES[line]]))
    return taught


def read_spec_spells(db2_dir):
    path, col = open_export(db2_dir, "specializationspells", SPECIALIZATIONSPELLS_COLUMNS)
    taught = []   # (spell, spec, the spell it replaces or 0)
    for f in rows(path):
        try:
            taught.append((to_int(f[col["spell"]]), to_int(f[col["spec"]]), to_int(f[col["overrides"]])))
        except (ValueError, IndexError):
            continue
    return [t for t in taught if t[0] > 0]


def read_talent_spells(db2_dir):
    path, col = open_export(db2_dir, "traitdefinition", TRAITDEFINITION_COLUMNS)
    spells = set()
    for f in rows(path):
        try:
            spell = to_int(f[col["spell"]])
        except (ValueError, IndexError):
            continue
        if spell > 0:
            spells.add(spell)
    return spells


def read_effects(db2_dir):
    """spell -> list of (aura, effect, trigger, amount, targets)"""
    path, col = open_export(db2_dir, "spelleffect", SPELLEFFECT_COLUMNS)
    effects = defaultdict(list)
    for f in rows(path):
        try:
            effects[to_int(f[col["spell"]])].append(
                (to_int(f[col["aura"]]), to_int(f[col["effect"]]), to_int(f[col["trigger"]]), to_int(f[col["amount"]]),
                 {to_int(f[i]) for i in col["targets"]}))
        except (ValueError, IndexError):
            continue
    return effects


def read_labels(db2_dir):
    """spell -> set of labels"""
    path, col = open_export(db2_dir, "spelllabel", SPELLLABEL_COLUMNS)
    labels = defaultdict(set)
    for f in rows(path):
        try:
            labels[to_int(f[col["spell"]])].add(to_int(f[col["label"]]))
        except (ValueError, IndexError):
            continue
    return labels


def read_cooldown_manager(db2_dir):
    """{(spell, spec): flags} from each spec's Essential and Utility lists"""
    path, col = open_export(db2_dir, "cooldownset", COOLDOWNSET_COLUMNS)
    spec_of_set = {}
    for f in rows(path):
        try:
            spec_of_set[to_int(f[0])] = to_int(f[col["spec"]])
        except (ValueError, IndexError):
            continue
    path, col = open_export(db2_dir, "cooldownsetspell", COOLDOWNSETSPELL_COLUMNS)
    found = defaultdict(int)
    for f in rows(path):
        try:
            spec = spec_of_set.get(to_int(f[col["set"]]), 0)
            spell = to_int(f[col["spell"]])
            category = to_int(f[col["category"]])
        except (ValueError, IndexError):
            continue
        if spec <= 0 or spell <= 0:
            continue
        if category == CDM_ESSENTIAL:
            found[(spell, spec)] |= FLAG_ESSENTIAL
        elif category == CDM_UTILITY:
            found[(spell, spec)] |= FLAG_UTILITY
    return found


def flags_of(spell, labels, effects):
    flags = 0
    spell_labels = labels.get(spell, ())
    if LABEL_DEFENSIVE in spell_labels:
        flags |= FLAG_DEFENSIVE
    if LABEL_PERSONAL_DEFENSIVE in spell_labels:
        flags |= FLAG_PERSONAL_DEFENSIVE
    if any(effect == EFFECT_APPLY_AURA and aura == AURA_SCHOOL_IMMUNITY
           for aura, effect, _, _, _ in effects.get(spell, ())):
        flags |= FLAG_IMMUNITY
    if spell in RAID_BY_HAND or reaches_the_raid(flags, effects.get(spell, ())):
        flags |= FLAG_RAID
    return flags


def reaches_the_raid(flags, spell_effects):
    """A shared defensive, or haste or less area damage, for the whole raid"""
    shared = flags & FLAG_DEFENSIVE and not flags & FLAG_PERSONAL_DEFENSIVE
    for aura, effect, _, _, targets in spell_effects:
        if not targets & RAID_TARGETS:
            continue
        if shared:
            return True
        if effect == EFFECT_APPLY_AURA and aura in (AURA_HASTE_ALL, AURA_AREA_DAMAGE_AVOIDED):
            return True
    return False


def button_overrides(spell, effects):
    """Spells that replace a button, reached from this spell directly or
    through the spells it triggers"""
    found = set()
    seen = {spell}
    queue = deque([(spell, 0)])
    while queue:
        current, depth = queue.popleft()
        for aura, effect, trigger, amount, _ in effects.get(current, ()):
            if effect == EFFECT_APPLY_AURA and aura == AURA_OVERRIDE_BUTTON and amount > 0:
                found.add(amount)
            if trigger > 0 and depth < MAX_TRIGGER_DEPTH and trigger not in seen:
                seen.add(trigger)
                queue.append((trigger, depth + 1))
    return found


def build(db2_dir):
    """{(spell, spec): (class, source, flags)}"""
    families = read_class_families(db2_dir)
    effects = read_effects(db2_dir)
    labels = read_labels(db2_dir)

    def class_of(spell):
        return FAMILY_TO_CLASS.get(families.get(spell, 0), 0)

    table = {}

    def add(spell, class_id, spec, source):
        if spell <= 0 or class_id == 0:
            return
        # The first way a spell is found is kept: skill line, spec, talent, override
        table.setdefault((spell, spec), (class_id, source))

    for spell, class_id in read_skill_line_spells(db2_dir):
        add(spell, class_id, 0, SOURCE_SKILL_LINE)
    for spell, spec, replaces in read_spec_spells(db2_dir):
        class_id = class_of(spell) or class_of(replaces)
        add(spell, class_id, spec, SOURCE_SPEC)
        add(replaces, class_id, spec, SOURCE_SPEC)
    for spell in read_talent_spells(db2_dir):
        # Trait definitions cover professions, mounts and the rest too; a
        # class family keeps only class talents
        add(spell, class_of(spell), 0, SOURCE_TALENT)

    for (spell, spec), (class_id, _) in list(table.items()):
        for target in button_overrides(spell, effects):
            add(target, class_id, spec, SOURCE_OVERRIDE)

    taught = {spell for spell, _ in table}
    for spell in families:
        if spell not in taught:
            add(spell, class_of(spell), 0, SOURCE_FAMILY_ONLY)
    result = {key: (class_id, source, flags_of(key[0], labels, effects))
              for key, (class_id, source) in table.items()}

    # The Cooldown Manager is per spec: a spell the whole class has gets a
    # record of its own for each spec that lists it
    for (spell, spec), cdm in read_cooldown_manager(db2_dir).items():
        if (spell, spec) in result:
            class_id, source, flags = result[(spell, spec)]
        elif (spell, 0) in result:
            class_id, source, flags = result[(spell, 0)]
        else:
            continue   # not a class spell: a racial or an item
        if spec in HEALER_SPECS and cdm & FLAG_ESSENTIAL and not flags & (FLAG_PERSONAL_DEFENSIVE | FLAG_IMMUNITY):
            cdm |= FLAG_RAID
        result[(spell, spec)] = (class_id, source, flags | cdm)
    return result


def write_binary(table, out_path):
    records = sorted((spell, spec, class_id, source, flags)
                     for (spell, spec), (class_id, source, flags) in table.items())
    with open(out_path, "wb") as f:
        f.write(struct.pack("<I", len(records)))
        for spell, spec, class_id, source, flags in records:
            f.write(struct.pack("<IBBHBxxx", spell, class_id, source, spec, flags))
    return len(records)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("db2_dir", nargs="?", help="DB2 text exports (default: AWOWLAB_DB2_DIR, else rawdb2/<version>)")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    parser.add_argument("--out", help="output file (default: AwowLab/data/class_spells_<version>.bin)")
    args = parser.parse_args()

    db2_dir = resolve_db2_dir(args.db2_dir, args.version)
    out = Path(args.out) if args.out else REPO / "AwowLab" / "data" / f"class_spells_{args.version}.bin"
    table = build(db2_dir)
    count = write_binary(table, out)
    record_build(out, db2_dir)
    by_source = defaultdict(int)
    flagged = defaultdict(int)
    for _, source, flags in table.values():
        by_source[source] += 1
        for flag in (FLAG_DEFENSIVE, FLAG_PERSONAL_DEFENSIVE, FLAG_IMMUNITY, FLAG_ESSENTIAL, FLAG_UTILITY,
                     FLAG_RAID):
            if flags & flag:
                flagged[flag] += 1
    print(f"Wrote {count} class spells to {out}")
    print(f"  skill lines {by_source[SOURCE_SKILL_LINE]}, specs {by_source[SOURCE_SPEC]}, "
          f"talents {by_source[SOURCE_TALENT]}, button overrides {by_source[SOURCE_OVERRIDE]}, "
          f"not taught {by_source[SOURCE_FAMILY_ONLY]}")
    print(f"  defensive {flagged[FLAG_DEFENSIVE]}, personal defensive {flagged[FLAG_PERSONAL_DEFENSIVE]}, "
          f"immunity {flagged[FLAG_IMMUNITY]}, essential {flagged[FLAG_ESSENTIAL]}, "
          f"utility {flagged[FLAG_UTILITY]}, raid {flagged[FLAG_RAID]}")


if __name__ == "__main__":
    main()
