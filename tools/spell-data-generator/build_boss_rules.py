#!/usr/bin/env python3
"""
Build the shipped boss map rules for a season from the game's own tables.

Each boss's abilities come from its Adventure Guide entry: the journal
sections that carry a spell. Each ability's spell is then followed through
the spells it triggers until one is found that hits an area, and that area
decides the rule: its shape, its size, where it sits and what draws it.

  journalencounter         the bosses of the season's instances
  journalencountersection  each boss's abilities, the spell behind each, and
                           the journal's own icons (tank, healer, deadly...)
  journalencountercreature the boss and add names, for who casts what
  dungeonencounter         the encounter name the combat log uses, which is
                           also the rule file's name
  spell                    descriptions: their $<spell>a<n> tokens say which
                           spell and effect carry the radius, and their words
                           say "cone", "beam", "all players"
  spellmisc                cast time and duration of each spell
  spelleffect              what each effect does, whom it picks, its radius
                           and the spell it triggers
  spellradius              radius index -> yards
  spellduration            duration index -> milliseconds
  spellcasttimes           cast time index -> milliseconds
  spelltargetrestrictions  cone angle and line width

What a spell's targets mean is read from the implicit target ids. Those are
not named anywhere in the data; the cone and line ids below were found by
counting, over every spell, which target ids come with a cone angle or a
line width in spelltargetrestrictions (95-100% for each id listed, under 10%
for any other).

The rule a found area becomes:
  - a cone or line from the caster: drawn from the caster's facing when the
    cast finishes, shown early by the cast time
  - a circle round the caster: drawn on the caster when the cast finishes
  - a circle round a player the boss puts a debuff on, where the area comes
    from that debuff: drawn on the player while the debuff lasts (spread)
  - a circle on the cast's target: drawn on the target (soak)
  - a circle on a spot on the ground: drawn where it hits players, since
    the combat log gives no position for a ground spot itself (pool)
  - something left on the ground when a debuff ends, which a player then
    has to touch (a glob whose text says "upon contact"): a mark where the
    debuff ended, kept until the touch puts its own debuff on players near
    the mark (drop)
  - a hit round a player who was marked for it first: drawn on the marked
    player while the mark lasts, at the hit's size (soak, or spread when the
    damage is not shared)
  - a soak with no mark: drawn where it hits players, shown from as long
    before the hit as its cast takes
  - an instant spell that does the damage itself: the log shows the hit and
    no cast (37 of the 40 such spells in six Worldcore kills), so it is drawn
    on the players its text says are marked for it, else when it hits

Skipped, with the reason written to skipped.md: buffs on the boss, hits on
one player with no area (tank hits among them), damage to the whole raid
(an area of 100 yards or more, or "all players" with no area), and spells
whose effects are left to a server script with no area in the data.

Every table is read by column positions recorded per layout hash below. A
dump whose shape is not listed stops the build.

With --measured, what Mythic kills showed (check_boss_rules_log.py
--measure-out), two things are decided from the log as well:
  - a pool is kept only when its damage matters: one whose median stand
    costs less than SIGNIFICANT_SHARE of a player's health is left out
  - a drop-then-touch pair is kept only when the touches line up with the
    marks (DROP_CONFIRMED_SHARE of them had someone at a mark)
  - a marked-then-hit rule is kept only when the marks go with the hit
    (MARK_CONFIRMED_SHARE of them within MARK_HIT_MS), and a soak with no
    mark is shown as long before the hit as the kills took from its cast
skipped.md says what was measured.

Output (into --out, one folder):
  <encounter name>.json        the rule file the app loads from data/triggers
  boss_spell_hints_<ver>.json  per journal spell: role, shape, size, duration;
                               and per boss, every journal spell and the spells
                               it leads to, for the app to list
  skipped.md                   what was left out of the rules and why

Usage:
  python build_boss_rules.py [db2_folder] [--version 12.1] --out <folder>
         [--instances 1304,1309,...] [--encounters 2734,Vorasius,...]
         [--difficulty 16] [--damage damage.json]

--instances defaults to the season pool in tools/icon-culler/config.py; pass
"none" to build only the --encounters bosses.
--encounters adds single bosses by journal encounter id or name.
--difficulty defaults to Mythic: 16 for a raid boss, and for a dungeon boss
the journal's Mythic (23) and Mythic Keystone (8), which is what keys log.
"""

import argparse
import json
import re
import statistics
import sys
from collections import defaultdict, namedtuple
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from db2_layouts import DEFAULT_VERSION, LayoutMismatch, find_export, read_layout_hash, record_build, resolve_db2_dir

REPO = Path(__file__).resolve().parent.parent.parent

# --- Column positions ---------------------------------------------------------
#
# Counted after the "ID:" prefix. Tables with text are read from the end of the
# row, because the text holds commas. How each was identified is noted beside it.

JOURNALENCOUNTER_COLUMNS = {
    # Name, Description, [map x, y], then ID, instance, dungeon encounter, order,
    # first section, uimap, display condition, flags, difficulty mask. The row's
    # own id repeats at -9; the uimap (291 for Deadmines' first boss) and the
    # instance (63 Deadmines) confirm the run.
    "b88d11cc": {"instance": -8, "dungeon_encounter": -7, "order": -6},
}
JOURNALENCOUNTERSECTION_COLUMNS = {
    # Title, body, then encounter, order, parent, first child, next sibling, type,
    # creature display, model scene, spell, icon file, flags, icon flags,
    # difficulty mask. Grim Batol's Mighty Stomp (816) names 817 as its next
    # sibling and 817 names 818; Vorasius's "Tanks" overview has icon flag 1,
    # "Damage Dealers" 2 and "Healers" 4, which are the journal's role icons.
    "cb88312b": {"encounter": -13, "order": -12, "parent": -11, "next": -9, "type": -8,
                 "spell": -5, "icon_flags": -2, "difficulty_mask": -1},
}
JOURNALENCOUNTERCREATURE_COLUMNS = {
    # Name, description, then ID, encounter, display, model file, order, model
    # scene, encounter again. The boss is order 0 with a model file.
    "81a3c769": {"encounter": -6, "order": -3},
}
DUNGEONENCOUNTER_COLUMNS = {
    # Name, ID, map, difficulty, order, ... The name is what ENCOUNTER_START
    # carries ("Belo'ren, Child of Al'ar"); the journal calls him "Belo'ren".
    "35863dc4": {"name": 0},
}
JOURNALSECTIONXDIFFICULTY_COLUMNS = {
    # Difficulty, section. A section whose difficulty mask is 0 is shown on the
    # difficulties listed here: Sszorak's Serpent's Fury (36008) lists 16 alone,
    # the two copies of Apex Predator list 14,17 and 15,16 (Normal and LFR,
    # Heroic and Mythic).
    "9a12141a": {"difficulty": 0, "section": 1},
}
SPELLMISC_COLUMNS = {
    # After the attributes array: difficulty, cast time index, duration index,
    # pvp duration index, range index, school mask, ... and the spell last.
    # The same positions as extract_spell_gcd.py and the icon table generator.
    # The attributes array's first word is read for two flags (see ATTR_ below).
    "434b3607": {"difficulty": 0, "cast": 1, "duration": 2, "spell": 15},
}
SPELLEFFECT_COLUMNS = {
    # Aura, difficulty, effect index, effect, ..., triggered spell (15), ...,
    # misc value [2] (25-26), radius index [2] (27-28), class mask [4],
    # implicit target [2] (33-34), spell last. Aura, effect, trigger and spell
    # match build_class_spells.py. Radius and target: Thunder Clap (6343) reads
    # targets 22,15 with radius index 14 = 8 yd, Cone of Cold (120) target 104
    # with 12 yd, Final Reckoning (343721) 8 yd.
    # Base points (22) are build_class_spells.py's amount; a description that says
    # "within $s1 yards" means that value is the radius (Aura of Devotion, 1246162:
    # 40, the size the journal gives).
    "5362e3d4": {"aura": 0, "difficulty": 1, "index": 2, "effect": 3, "trigger": 15, "points": 22,
                 "misc": 25, "radius": (27, 28), "target": (33, 34), "spell": -1},
}
SPELLRADIUS_COLUMNS = {
    # Radius, per level, min, max. Index 7 is 2 yd and 8 is 5 yd, as on every
    # list of radius indexes.
    "f9a913ee": {"radius": 0, "max": 3},
}
SPELLDURATION_COLUMNS = {
    # Duration, max duration, per level. -1 is "until removed".
    "a931bd2b": {"duration": 0},
    # 12.2: a column added after the duration, 0 in all but one row
    "4fdf0951": {"duration": 0},
}
SPELLCASTTIMES_COLUMNS = {
    # Base, minimum. The same as extract_spell_gcd.py reads.
    "75b6bd3a": {"base": 0},
    # 12.2: a column added between base and minimum, 0 in every row
    "a8faab20": {"base": 0},
}
SPELLTARGETRESTRICTIONS_COLUMNS = {
    # Difficulty, cone degrees, max targets, max target level, creature type,
    # target flags, width, spell. Cone of Cold (120) has 90 here.
    "1eab753e": {"difficulty": 0, "cone": 1, "width": 6, "spell": 7},
}
SPELL_COLUMNS = {
    # Name subtext, description, aura description: all text
    "e3d134fb": {"name_first": False},
    # 12.2: the spell's name leads the row
    "af96561f": {"name_first": True},
}
SPELLNAME_COLUMNS = {
    "782ee721": {},
    # 12.2: the table is gone; export_batch.php writes this export from spell
    "af96561f": {},
}

# --- What the ids mean --------------------------------------------------------

SECTION_SPELL = 2         # journal section type of an ability; 1 is a creature

# Difficulty ids (difficulty.db2): 14 Normal, 15 Heroic, 16 Mythic, 17 Looking For Raid
# for raids; 1 Normal, 2 Heroic, 23 Mythic and 8 Mythic Keystone for dungeons.
# Keys log ENCOUNTER_START with 8; the journal lists dungeon sections under 23
# and 8, never 16.
MYTHIC = 16
HEROIC = 15
HEROIC_DUNGEON = 2
MYTHIC_DUNGEON = 23
MYTHIC_KEYSTONE = 8
RAID_DIFFICULTIES = {14, 15, 16, 17}
# Spell rows are read for the first of these a spell has, then its base row
MYTHIC_ROWS = (MYTHIC, MYTHIC_KEYSTONE, MYTHIC_DUNGEON)
# A section's difficulty mask: -1 is "as its parent", 0 is "the difficulties
# journalsectionxdifficulty lists". Other values come from older expansions and
# are not read; such sections are kept.
MASK_AS_PARENT = -1
MASK_LISTED = 0

# Journal icon flags (bit -> name), as the Adventure Guide draws them
ICON_FLAGS = ["tank", "damage", "healer", "heroic", "deadly", "important", "interruptible",
              "magic", "curse", "poison", "disease", "enrage", "mythic", "bleed"]

EFFECT_DAMAGE = 2
EFFECT_DUMMY = 3
EFFECT_AURA = 6
EFFECT_LEECH = 9
EFFECT_PERSISTENT_AREA = 27
EFFECT_KNOCK_BACK = 98
EFFECT_PULL = 124
EFFECT_KNOCK_BACK_DEST = 144
EFFECT_PULL_DEST = 145
EFFECT_AREATRIGGER = 179
# Effects that act on whoever stands in the area
HITS = {EFFECT_DAMAGE, EFFECT_AURA, EFFECT_LEECH, EFFECT_PERSISTENT_AREA, EFFECT_KNOCK_BACK,
        EFFECT_PULL, EFFECT_KNOCK_BACK_DEST, EFFECT_PULL_DEST, EFFECT_DUMMY}

AURA_PERIODIC_DAMAGE = 3
AURA_DUMMY = 4
AURA_PERIODIC_TRIGGER = 23
AURA_MOD_SCALE = 61
AURA_PERIODIC_DUMMY = 226
AURA_PROC_TRIGGER = 42
EFFECT_SEND_EVENT = 61
# Effects that only hand the spell to a server script
SCRIPT_EFFECTS = {0, EFFECT_DUMMY, EFFECT_SEND_EVENT}

# Implicit targets
AT_CASTER = {1, 18, 22}                 # the caster, a spot on the caster
AT_CASTER_FRONT = {47}                  # a spot in front of the caster
AT_TARGET = {6, 21, 25, 53, 63}         # the cast's target, a spot on it
# A spot by the target rather than the target: none of the 12.1 Mythic casts
# whose area sits on one (Tempest Winds, Burn Corruption, Hungering Pyre)
# named a player in the log
AT_TARGET_SPOT = {53, 63}
AT_GROUND = {17, 28, 46, 72, 73, 86, 87, 89, 148}   # a spot on the ground or a marker npc
AREA_AT_CASTER = {7, 15, 20, 30, 56}    # everyone within a radius of the caster
AREA_AT_DEST = {8, 16, 31}              # everyone within a radius of the cast's destination
AREA = AREA_AT_CASTER | AREA_AT_DEST
CONE = {24, 54, 59, 60, 104, 110}
LINE = {129, 130, 133, 134, 135}
# An npc of a given entry: Ula'tek's Dominance (1290193) guards the other
# Sentinel through it, never a player
AT_NEARBY_ENTRY = {38}

# Spell attributes, first word. 0x100 keeps a spell out of the combat log: of
# the 12.1 pool's ability spells (their triggers, same-named spells and
# description sharers), 4 of the 531 with it showed in a local Mythic pull,
# against 713 of 1471 without it. 0x4000000 makes an aura a debuff: the log
# names an npc's aura on itself DEBUFF with it and BUFF without it (171 of
# the 175 self-auras in those pulls).
ATTR_DO_NOT_LOG = 0x100
ATTR_AURA_IS_DEBUFF = 0x4000000

# An area this big is the whole room: raid damage, not something to dodge
ROOM_WIDE_YARDS = 100.0
# Round each player it hits or debuffs, a smaller size is enough to cover the
# room. Axe Toss reaches 60 yd from where the axe lands, not from each player.
SPREAD_ROOM_WIDE_YARDS = 30.0
# Round the caster, this reaches everyone in the fight: raid damage (Geovolley)
# or how far the spell looks for someone to strike (Grounding Brand). Not when
# the text says distance matters.
CASTER_ROOM_WIDE_YARDS = 60.0
# The app's own sizes for a new frontal and beam (AnnotationLooks.h), used when
# the data has none
DEFAULT_CONE_LENGTH = 30.0
DEFAULT_CONE_ANGLE = 90.0
DEFAULT_LINE_LENGTH = 30.0
DEFAULT_LINE_WIDTH = 2.0
DEFAULT_DURATION_MS = 3000
# A pool the data gives no size for (AnnotationLooks.h's pool)
DEFAULT_POOL_YARDS = 10.0
# Same-named spells this close in id belong to one encounter
TWIN_ID_RANGE = 40000
LONGEST_TIMED_MS = 30000
MAX_TRIGGER_DEPTH = 3

# Drop then touch: a debuff that leaves a glob behind when it ends, which a
# player then sets off. Mythic Sszorak (three kills, 25 touches): whoever set
# off a Venomous Surge glob stood 0.4-6.6 yd from where the debuff ended, and
# no other glob was nearer than 11.9 yd to anyone the burst hit.
DROP_CLEAR_YARDS = 8.0
DROP_MARK_YARDS = 3.0       # the glob's own size is a server area trigger, not in the data
DROP_LONGEST_MS = 300000
DROP_DEPTH = 4              # how far back from the glob to look for the debuff that left it
# A pair is real when this share of its touches had someone at a mark
DROP_CONFIRMED_SHARE = 0.75
DROP_CONFIRMED_TOUCHES = 3
CONTACT_WORDS = re.compile(r"upon contact|on contact|comes? into contact|\btouch(?:es|ed)?\b|collides?", re.I)

# Marked then hit: a short debuff on a player that does nothing but mark them
# (a dummy aura, or one that only makes them bigger), and the hit lands round
# them when it goes. Zul'jan's Guillotine: the cast 1283489 (3.5 s) and the
# mark 1283485 (5 s, "Targeted for Guillotine!") start on the same ms, and
# 1283594 hits within 9 yd of the player 2 ms after the mark goes (39 casts,
# 39 marks in a Mythic kill night).
MARK_AURAS = {AURA_DUMMY, AURA_MOD_SCALE}
MARK_LONGEST_MS = 10000
# With a log: the mark is right when at least this share of the marks went
# with a hit of the spell within MARK_HIT_MS. Over five Mythic nights most
# hits landed 0-35 ms after the mark went, and the axe of Guillotine and Grim
# Guillotine now and then 100-235 ms after; Barrel Through's charge 33-51 ms.
# The next nearest hit was a pull away.
MARK_HIT_MS = 250
# Marks with no hit this close were cut short by a death or a wipe, and are
# not counted
MARK_NEAR_MS = 1000
MARK_CONFIRMED_SHARE = 0.75
MARK_CONFIRMED_MARKS = 3
# The damage is shared by whoever stands in it: a soak
SPLIT_WORDS = re.compile(r"\b(?:split|divided)\b", re.I)

# A pool is kept when its median stand (every tick of one stay, or one hit
# when it hits once) costs at least this share of the player's health in
# Mythic kills. Over the 12.1 pool the ground damage split in two: Caustic
# Residue 4% and The Lost Explorers' Frostfire Volley 9% (its twin 6%), then
# 11% and up, most of it 25-60%, where each boss's hardest hits cost 40-110%.
SIGNIFICANT_SHARE = 0.10
# With no log, a pool is weighed by its damage points against the median of
# the boss's other abilities: Caustic Residue has 5 against Sszorak's 90
# (0.06), and every pool the 12.1 Mythic kills kept has 0.3 or more (Plague
# Froth 6 against 20, 23% a stand). Frostfire Volley and the Lost Explorers'
# patches are also 0.3 but cost 6-9% a stand: only a log leaves them out.
MINOR_POINTS_SHARE = 0.2

# The looks the app names (AnnotationLooks.h) and their colours there
LOOK_COLOURS = {
    "soak": (70, 150, 255),
    "spread": (180, 110, 255),
    "frontal": (235, 80, 70),
    "pool": (235, 130, 50),
    "beam": (255, 205, 80),
    "tether": (255, 205, 80),
}
LOOK_ALPHA = 0.45

# Description tokens. $<spell>a1 is the radius of that spell's first effect,
# $<spell>s1 its value, $@spelldesc<spell> another spell's whole description.
RADIUS_TOKEN = re.compile(r"\$(\d*)[aA](\d)")
YARDS_TOKEN = re.compile(r"\$(\d*)s(\d)\s*(?:yards?|yd)\b")
SPELL_TOKEN = re.compile(r"\$(\d{4,})[a-zA-Z]")
SPELL_NAME_TOKEN = re.compile(r"\$@spellname(\d+)")
CHARGE_TOWARD = re.compile(r"charges toward the player marked by \$@spellname(\d+)")
CASTS_TOKEN = re.compile(r"casts \$@spellname(\d+) and \$@spellname\d+ simultaneously")
# After a "$s3 yards" token: the area sits round a player, not the caster
CHARGE_WORDS = re.compile(r"\bcharges?\b", re.I)
AROUND_PLAYER_WORDS =re.compile(r"\s+of (?:the marked player|the target|their target|each player|afflicted players|them)", re.I)
DESC_LINK = re.compile(r"\$@spell(?:desc|aura)(\d+)")
# Not "The Devouring Phantasm's tether to existence snaps" (1318040), a burst
TETHER_WORDS = re.compile(r"(?<!'s )\btether", re.I)
# "Tendrils of Void energy link players": the beams run between the players,
# so none of them comes from the boss, who is the source the log gives
LINKS_WORDS = re.compile(r"\blinks? (?:all )?players\b", re.I)
# One of them holds on to a player: "tethers the nearest player", "fixates on",
# "channels on a player", "ensnares a player"
HOLDS_WORDS = re.compile(r"\btethers? (?:the |a )?(?:nearest |random )?player|\bfixates? on|"
                         r"\bchannels? (?:[\w']+ ){0,4}(?:on|at) (?:a |random )?player|\bensnares? a player|"
                         r"\blinks? with a (?:random )?player", re.I)
FRONT_WORDS = re.compile(r"\bfrontal\b|\bin front of\b|\bto the front\b", re.I)
# Aimed at one player, and it hits or is stopped by whoever is in the way:
# "sends out a surge towards a player ... players it strikes"
AIMED_WORDS = re.compile(r"\b(?:towards?|at) (?:an? |its |their )?(?:random )?(?:players?|targets?)\b(?!')|"
                         r"\bstanding in between\b", re.I)
IN_THE_WAY_WORDS = re.compile(r"\bplayers? (?:it )?str(?:uck|ikes)\b|\bstanding in between\b|\bthe first player\b|"
                              r"\bin (?:its|their) path\b|\bupon contact\b", re.I)
TARGETED_WORDS = re.compile(r"\btargeted by\b", re.I)
RANDOM_PLAYER_WORDS = re.compile(r"\brandom players?\b", re.I)
# "a scream that inflicts damage to all players, reduced based on distance"
DISTANCE_WORDS = re.compile(r"\bdistance\b|\b(?:further|farther|away) from\b|\byards?\b|\byds?\b", re.I)
FALLOFF_WORDS = re.compile(r"\bbased on (?:their )?distance\b", re.I)
# "Upon expiration, this triggers a Void Eruption"
ENDS_IN_WORDS = re.compile(r"\bupon (?:expiration|removal),?(?: this)? triggers an? \$@spellname(\d+)", re.I)
LEAP_WORDS = re.compile(r"\bleaps? (?:at|to|onto|towards?) ", re.I)
# After a radius: how wide it lands, whatever it then hands out (Eclipsed
# Verdict's 6 yd give a debuff, as Latent Hex's 60 yd search for a victim does)
IMPACT_WORDS = re.compile(r"\s+(?:yards?|yds?) of (?:the )?impact\b", re.I)
# "marks several players", "Marked with"; not "brands a player with a painful mark"
MARKED_WORDS = re.compile(r"\bmark(?:s|ing) (?:[\w']+ ){0,3}players?\b|\bmarked (?:with|for|by)\b", re.I)
# Something in one place, that hurts whoever is there
THERE_WORDS = re.compile(r"\bplayers? (?:who|within|in|standing|caught|struck|that)\b|\bto (?:any )?players? |"
                         r"\btouch(?:es|ed|ing)?\b|\bcontact\b|\bcross(?:es)?\b|\benters?\b", re.I)
BARRIER_WORDS = re.compile(r"\bbarriers?\b.*\benters?\b", re.I)
DAMAGE_WORDS = re.compile(r"\$(\d*)s\d+\S* (?:\w+ )?damage", re.I)
AFTER_WORDS = re.compile(r"upon removal|upon expiration|expires|when this aura|is removed|then dives", re.I)

Effect = namedtuple("Effect", "kind aura trigger radii targets misc points")


# --- Reading ------------------------------------------------------------------

ROW_START = re.compile(r"^(\d+): ?(.*)$")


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


def records(path):
    """(id, text after "ID: ") for each row. Text fields can hold line breaks,
    so a line that does not start a higher id belongs to the row before it."""
    last = -1
    row_id, text = None, None
    with open(path, "r", encoding="utf-8-sig", errors="replace") as f:
        for line in f:
            line = line.rstrip("\r\n")
            if line.startswith("Layout:"):
                continue
            match = ROW_START.match(line)
            if match and int(match.group(1)) > last:
                if row_id is not None:
                    yield row_id, text
                row_id, text = int(match.group(1)), match.group(2)
                last = row_id
            elif row_id is not None:
                text += "\n" + line
    if row_id is not None:
        yield row_id, text


def to_int(text):
    text = text.strip().strip("[]")
    return int(float(text)) if text else 0


def to_float(text):
    text = text.strip().strip("[]")
    return float(text) if text else 0.0


def from_end(text, count):
    """The last count fields of a row whose leading fields are text"""
    return text.rsplit(",", count)[1:]


class GameData:
    def __init__(self, db2_dir, restrictions=True, difficulty=None):
        """difficulty None is Mythic: 16 for raids, 23 and 8 for dungeons"""
        self.db2_dir = db2_dir
        self.use_restrictions = restrictions
        self.difficulty = difficulty
        self.row_order = MYTHIC_ROWS if difficulty is None else (difficulty,)
        self.layouts = {}
        self._by_name = None
        self._borrowers = None
        self._read_journal()
        self._read_spells()
        self._read_telegraphs()

    def _rank(self, difficulty):
        """Which row of a spell to keep: the chosen difficulty's own, else the
        base row, else any"""
        if difficulty in self.row_order:
            return self.row_order.index(difficulty)
        return len(self.row_order) if difficulty == 0 else len(self.row_order) + 1

    def encounter_difficulties(self, encounter):
        """The difficulty ids a boss's sections are read for"""
        if self.difficulty is not None:
            return {self.difficulty}
        listed = set()
        for i, s in self.sections.items():
            if s["encounter"] == encounter:
                listed |= self.section_difficulties.get(i, set())
        return {MYTHIC} if listed & RAID_DIFFICULTIES else {MYTHIC_DUNGEON, MYTHIC_KEYSTONE}

    def _open(self, name, columns):
        path, col = open_export(self.db2_dir, name, columns)
        self.layouts[name] = read_layout_hash(path)
        return path, col

    def _read_telegraphs(self):
        """spell -> the radius of the circle the game draws on the ground for
        it. Its own number, not the spell's: of 26 spells that have both, 22
        agree. Often the only size there is, since the area of an area trigger
        stays on the server. Empty for an export without these tables (before
        12.2 the game had no such decals)."""
        self.telegraphs = {}
        if any(find_export(self.db2_dir, name) is None for name in TELEGRAPH_COLUMNS):
            return
        path, col = self._open("spellvisualkitdecalattach", TELEGRAPH_COLUMNS["spellvisualkitdecalattach"])
        kits = {}
        for _, t in records(path):
            f = t.split(",")
            radius = to_float(f[col["radius"]])
            if radius > 0:
                kit = to_int(f[col["kit"]])
                kits[kit] = max(radius, kits.get(kit, 0.0))
        path, col = self._open("spellvisualevent", TELEGRAPH_COLUMNS["spellvisualevent"])
        visuals = {}
        for _, t in records(path):
            f = t.split(",")
            radius = kits.get(to_int(f[col["kit"]]))
            if radius:
                visual = to_int(f[col["visual"]])
                visuals[visual] = max(radius, visuals.get(visual, 0.0))
        path, col = self._open("spellxspellvisual", TELEGRAPH_COLUMNS["spellxspellvisual"])
        for _, t in records(path):
            f = t.split(",")
            radius = visuals.get(to_int(f[col["visual"]]))
            if radius:
                spell = to_int(f[col["spell"]])
                self.telegraphs[spell] = max(radius, self.telegraphs.get(spell, 0.0))

    # Journal
    def _read_journal(self):
        path, col = self._open("journalinstance", {"6c5ed7f2": {}})
        self.instance_names = {i: t.split(",", 1)[0] for i, t in records(path)}

        path, col = self._open("dungeonencounter", DUNGEONENCOUNTER_COLUMNS)
        # The name can hold a comma ("Belo'ren, Child of Al'ar"); the id follows
        # it and equals the row id, which marks where the name ends
        self.log_names = {}
        for i, t in records(path):
            marker = f",{i},"
            cut = t.find(marker)
            self.log_names[i] = t[:cut] if cut >= 0 else t.split(",", 1)[0]

        path, col = self._open("journalencounter", JOURNALENCOUNTER_COLUMNS)
        self.encounters = {}
        for i, t in records(path):
            f = from_end(t, 9)
            self.encounters[i] = {
                "name": t.split(",", 1)[0], "instance": to_int(f[9 + col["instance"]]),
                "dungeon_encounter": to_int(f[9 + col["dungeon_encounter"]]),
                "order": to_int(f[9 + col["order"]]),
            }

        path, col = self._open("journalencountersection", JOURNALENCOUNTERSECTION_COLUMNS)
        self.sections = {}
        for i, t in records(path):
            parts = t.rsplit(",", 13)
            f = parts[1:]
            title, _, body = parts[0].partition(",")
            self.sections[i] = {
                "title": title, "body": body,
                **{key: to_int(f[13 + pos]) for key, pos in col.items()},
            }

        path, col = self._open("journalsectionxdifficulty", JOURNALSECTIONXDIFFICULTY_COLUMNS)
        self.section_difficulties = defaultdict(set)
        for _, t in records(path):
            f = t.split(",")
            self.section_difficulties[to_int(f[col["section"]])].add(to_int(f[col["difficulty"]]))

        path, col = self._open("journalencountercreature", JOURNALENCOUNTERCREATURE_COLUMNS)
        self.creatures = defaultdict(list)    # encounter -> [(order, name)]
        for i, t in records(path):
            f = from_end(t, 7)
            self.creatures[to_int(f[7 + col["encounter"]])].append((to_int(f[7 + col["order"]]), t.split(",", 1)[0]))

    # Spells
    def _read_spells(self):
        path, _ = self._open("spellname", SPELLNAME_COLUMNS)
        self.names = {i: t for i, t in records(path)}

        path, col = self._open("spell", SPELL_COLUMNS)
        self.descriptions = {i: t for i, t in records(path)}
        if col["name_first"]:
            # Names hold commas, so the name is taken off by matching it
            for i, t in self.descriptions.items():
                name = self.names.get(i)
                self.descriptions[i] = t[len(name) + 1:] if name is not None and t.startswith(name + ",") else ""

        path, col = self._open("spellradius", SPELLRADIUS_COLUMNS)
        self.radii = {}
        for i, t in records(path):
            f = t.split(",")
            self.radii[i] = to_float(f[col["radius"]]) or to_float(f[col["max"]])

        path, col = self._open("spellduration", SPELLDURATION_COLUMNS)
        self.durations = {i: to_int(t.split(",")[col["duration"]]) for i, t in records(path)}

        path, col = self._open("spellcasttimes", SPELLCASTTIMES_COLUMNS)
        self.cast_times = {i: to_int(t.split(",")[col["base"]]) for i, t in records(path)}

        path, col = self._open("spellmisc", SPELLMISC_COLUMNS)
        self.misc = {}     # spell -> (cast ms, duration ms)
        self.attributes = {}   # spell -> first attribute word
        misc_rank = {}
        for _, t in records(path):
            f = t[t.index("]") + 1:].lstrip(",").split(",")
            spell = to_int(f[col["spell"]])
            rank = self._rank(to_int(f[col["difficulty"]]))
            if misc_rank.get(spell, 9) <= rank:
                continue
            misc_rank[spell] = rank
            self.misc[spell] = (self.cast_times.get(to_int(f[col["cast"]]), 0),
                                self.durations.get(to_int(f[col["duration"]]), 0))
            self.attributes[spell] = to_int(t[t.index("[") + 1:t.index("]")].split(",")[0])

        path, col = self._open("spelleffect", SPELLEFFECT_COLUMNS)
        by_spell = defaultdict(dict)   # spell -> effect index -> (rank, effect)
        for _, t in records(path):
            f = t.split(",")
            try:
                spell = to_int(f[col["spell"]])
                difficulty = to_int(f[col["difficulty"]])
                index = to_int(f[col["index"]])
                effect = Effect(to_int(f[col["effect"]]), to_int(f[col["aura"]]), to_int(f[col["trigger"]]),
                                tuple(self.radii.get(to_int(f[c]), 0.0) for c in col["radius"]),
                                tuple(to_int(f[c]) for c in col["target"]), to_int(f[col["misc"]]),
                                to_float(f[col["points"]]))
            except (ValueError, IndexError):
                continue
            kept = by_spell[spell].get(index)
            rank = self._rank(difficulty)
            if kept is None or rank < kept[0]:
                by_spell[spell][index] = (rank, effect)
        self.effects = {spell: {i: e for i, (_, e) in found.items()} for spell, found in by_spell.items()}

        self.restrictions = {}   # spell -> (cone degrees, width)
        if not self.use_restrictions:
            return
        path, col = self._open("spelltargetrestrictions", SPELLTARGETRESTRICTIONS_COLUMNS)
        restriction_rank = {}
        for _, t in records(path):
            f = t.split(",")
            spell = to_int(f[col["spell"]])
            rank = self._rank(to_int(f[col["difficulty"]]))
            if restriction_rank.get(spell, 9) <= rank:
                continue
            restriction_rank[spell] = rank
            self.restrictions[spell] = (to_float(f[col["cone"]]), to_float(f[col["width"]]))

    def name(self, spell):
        return self.names.get(spell, "")

    def borrowers(self, spell):
        """Spells whose description is $@spelldesc<spell>"""
        if self._borrowers is None:
            self._borrowers = defaultdict(list)
            for other, text in self.descriptions.items():
                match = DESC_LINK.match(text.partition(",")[2].strip())
                if match:
                    self._borrowers[int(match.group(1))].append(other)
        return self._borrowers.get(spell, [])

    def spells_named(self, name):
        if self._by_name is None:
            self._by_name = defaultdict(list)
            for spell, spell_name in self.names.items():
                self._by_name[spell_name].append(spell)
        return self._by_name.get(name, [])

    def description(self, spell):
        text = self.descriptions.get(spell, "")
        return text.partition(",")[2]

    def cast_ms(self, spell):
        return self.misc.get(spell, (0, 0))[0]

    def duration_ms(self, spell):
        return self.misc.get(spell, (0, 0))[1]

    def logged(self, spell):
        """The combat log can show the spell"""
        return not self.attributes.get(spell, 0) & ATTR_DO_NOT_LOG

    def aura_is_debuff(self, spell):
        return bool(self.attributes.get(spell, 0) & ATTR_AURA_IS_DEBUFF)


# --- Geometry -----------------------------------------------------------------

class Area:
    """One effect's area: where it sits and how big it is"""

    def __init__(self, spell, index, shape, radius, centre, effect=0, aura=0):
        self.spell = spell
        self.index = index
        self.shape = shape        # circle, cone, line
        self.radius = radius
        self.centre = centre      # caster, front, target, ground
        self.angle = 0.0
        self.width = 0.0
        self.effect = effect
        self.aura = aura
        self.path = []            # spells from the ability down to this one
        self.found_by = "effect"  # effect, radius token, yards token, words
        self.after = False        # the words put it at the end of a debuff
        self.sized = True         # False: the data has no size, a default is used
        self.restricted = False   # the cone angle or line width came from spelltargetrestrictions
        self.facing = 0.0         # degrees from the caster's facing; 180 for a cone behind
        self.charge = False       # the caster runs along the line to its target

    def room_wide(self):
        return self.radius >= ROOM_WIDE_YARDS


def centre_of(target):
    if target in AT_CASTER or target in AREA_AT_CASTER or target == 0:
        return "caster"
    if target in AT_CASTER_FRONT:
        return "front"
    if target in AT_TARGET:
        return "target"
    return "ground"


def shape_of(target):
    if target in CONE:
        return "cone"
    if target in LINE:
        return "line"
    return "circle"


def picks_targets(data, e):
    """A dummy effect that hands a debuff to those it finds: its radius is how
    far it looks for victims, not an area that hits. Latent Hex's 1311982
    looks 60 yd round the caster for the player to hex (1311981)."""
    return e.kind == EFFECT_DUMMY and e.trigger > 0 and is_debuff_on_players(data, e.trigger)


def effect_areas(data, spell):
    """The areas a spell's own effects hit"""
    found = []
    for index, e in sorted(data.effects.get(spell, {}).items()):
        if e.kind not in HITS or picks_targets(data, e):
            continue
        for slot in (0, 1):
            target, radius = e.targets[slot], e.radii[slot]
            if radius <= 0 or not (target in AREA or target in CONE or target in LINE):
                continue
            if slot == 1:
                centre = centre_of(e.targets[0])
            else:
                centre = "ground" if target in AREA_AT_DEST else "caster"
            found.append(Area(spell, index, shape_of(target), radius, centre, e.kind, e.aura))
            break
    return found


def follow(data, root, depth=MAX_TRIGGER_DEPTH):
    """Every spell reachable from root through triggered spells: spell -> path"""
    paths = {root: [root]}
    queue = [root]
    while queue:
        current = queue.pop(0)
        if len(paths[current]) > depth:
            continue
        for e in data.effects.get(current, {}).values():
            if e.trigger > 0 and e.trigger not in paths:
                paths[e.trigger] = paths[current] + [e.trigger]
                queue.append(e.trigger)
    return paths


def ability_text(data, root, body, siblings=()):
    """The spell's description and the journal's own text, with descriptions
    borrowed from other spells ($@spelldesc<id>) filled in. A spell that only
    borrows the description of another ability of the same boss is a part of
    that ability (Dark Energy is Void Breath's), and gets the journal text only."""
    own = data.description(root)
    borrowed = DESC_LINK.match(own.strip())
    if borrowed and int(borrowed.group(1)) in siblings:
        return body
    text = own + "\n" + body
    for _ in range(3):
        borrowed = DESC_LINK.findall(text)
        if not borrowed:
            break
        # "$a1" in a borrowed text is a number of the spell it is borrowed from
        # (Rupturing Pounce 1327317 is a script; the 12 yd are 1327320's)
        text = DESC_LINK.sub(lambda m: own_tokens(data.description(int(m.group(1))), m.group(1)), text)
    return text


def full_text(data, spell):
    """A spell's own description, with what it borrows filled in"""
    return ability_text(data, spell, "")


def linked_spells(text):
    return [int(x) for x in SPELL_TOKEN.findall(text)]


def after_debuff(text, position):
    """The sentence holding position says it happens when the debuff ends"""
    sentence_start = max(text.rfind(".", 0, position), text.rfind("\n", 0, position)) + 1
    return bool(AFTER_WORDS.search(text[sentence_start:position]))


def pointed_areas(data, root, text):
    """Areas the description names: $<spell>a<n> is the radius of effect n,
    and "$<spell>s<n> yards" gives the yards as that effect's value"""
    found = []
    for match in RADIUS_TOKEN.finditer(text):
        spell = int(match.group(1)) if match.group(1) else root
        e = data.effects.get(spell, {}).get(int(match.group(2)) - 1)
        if e is None or max(e.radii) <= 0 or \
                picks_targets(data, e) and not IMPACT_WORDS.match(text, match.end()):
            continue
        # The radius of the slot that picks the victims, else the larger one
        shaped = [k for k in (0, 1) if e.targets[k] in AREA | CONE | LINE and e.radii[k] > 0]
        slot = shaped[0] if shaped else (0 if e.radii[0] >= e.radii[1] else 1)
        target = e.targets[slot]
        if slot == 1:
            centre = centre_of(e.targets[0])
        elif target in AREA_AT_DEST:
            centre = "ground"
        else:
            centre = "caster" if target in AREA | CONE | LINE else centre_of(target)
        area = Area(spell, int(match.group(2)) - 1, shape_of(target), e.radii[slot], centre, e.kind, e.aura)
        area.found_by = "radius token"
        area.after = after_debuff(text, match.start())
        found.append(area)
    for match in YARDS_TOKEN.finditer(text):
        spell = int(match.group(1)) if match.group(1) else root
        e = data.effects.get(spell, {}).get(int(match.group(2)) - 1)
        if e is None or e.points <= 0 or e.targets[0] in AT_NEARBY_ENTRY:
            # A distance between npcs of the encounter, not an area on players
            continue
        centre = centre_of(e.targets[0])
        if AROUND_PLAYER_WORDS.match(text, match.end()):
            centre = "target"
        area = Area(spell, int(match.group(2)) - 1, "circle", e.points, centre, e.kind, e.aura)
        area.found_by = "yards token"
        area.after = after_debuff(text, match.start())
        found.append(area)
    return found


def text_shape(text, names=()):
    """cone or line when the words say so. The encounter's own creature names
    are left out first: "Breath of Ula'tek" is a Sentinel, not a breath."""
    words = text.lower()
    for name in names:
        words = words.replace(name.lower(), " ")
    if "cone" in words or "in front of" in words or "frontal" in words or "breath" in words:
        return "cone"
    if re.search(r"\b(beam|line|path|charges)\b", words):
        return "line"
    return None


def own_words(text):
    """The text without the lines that only say what follows: "Upon
    expiration, ... forms a network of Dark Tethers" (Umbral Grasp 1335603)"""
    return " ".join(s for s in re.split(r"(?<=[.,])", text) if not AFTER_WORDS.search(s) and "forms a" not in s)


def whole_raid_text(text):
    return "all players" in text.lower()


# --- Rules --------------------------------------------------------------------

class Ability:
    def __init__(self, encounter, section, spell, caster):
        self.encounter = encounter
        self.section = section
        self.section_id = 0
        self.spell = spell
        self.caster = caster
        self.flags = []
        self.role = ""
        self.area = None
        self.rule = None
        self.twins = []
        self.copied_from = 0
        self.hit = 0              # the hit the words name, when that debuff is another boss's
        self.placed = False       # place_by_text gave the rule
        self.mark = 0             # the same-named debuff players get, when the spell itself is a script
        self.drawn_on = ""        # why the rule is on another spell than the journal's
        self.skip_reason = ""
        self.drop = None          # (debuff, glob, burst) for a drop-then-touch rule
        self.drop_note = ""       # what the logs said of it
        self.weighed = ""         # what the pool check measured
        self.pool_spell = 0
        self.fitted = ""          # the rule moved to a spell the log shows, and why
        self.unseen = ""          # what the measured pulls never showed
        self.hit_rule = None      # the rule on the hit, before it moved ahead of it
        self.marked = None        # (mark, hit) for a marked-then-hit rule
        self.soak_cast = None     # (cast, hit) for a soak drawn from its cast
        self.ahead_note = ""      # how the rule was moved ahead of the hit, or why not


def is_debuff_on_players(data, spell):
    """The spell puts an aura on someone other than its caster, for a while"""
    if data.duration_ms(spell) == 0:
        return False
    for e in data.effects.get(spell, {}).values():
        if e.kind == EFFECT_AURA and (e.targets[0] in AT_TARGET or e.targets[0] in AREA or e.targets[1] in AREA):
            return True
    return False


def is_aura_on_caster(data, spell):
    """An aura on the caster, or on the encounter's other npcs"""
    effects = data.effects.get(spell, {}).values()
    return bool(effects) and any(e.kind == EFFECT_AURA for e in effects) and \
        all((e.targets[0] in (0, 1) or e.targets[0] in AT_NEARBY_ENTRY) and e.targets[1] == 0 for e in effects)


def aura_holder(data, area):
    """The lasting aura the caster holds that makes the area: the spell on the
    way to the area that is an instant aura on its caster. Mark of Acid
    (1284494) is one, with its area quoted from the mark it hands out; Ikuzz's
    Bloodthirsty Gaze (1237092) is one, ticking Crushing Footfalls round him.
    0 when the area comes from a cast."""
    if area.centre not in ("caster", "front"):
        return 0
    path = area.path if area.path and area.path[-1] == area.spell else list(area.path) + [area.spell]
    for spell in reversed(path):
        if is_aura_on_caster(data, spell) and data.duration_ms(spell) != 0 and not data.cast_ms(spell):
            return spell
    # The area spell ticks from an aura the caster holds, which the journal
    # does not lead to (Crushing Footfalls is the journal's own spell)
    if not data.cast_ms(area.spell):
        for parent in sorted(triggered_by(data).get(area.spell, ())):
            if is_aura_on_caster(data, parent) and data.duration_ms(parent) != 0 and not data.cast_ms(parent) and \
                    any(e.aura in (AURA_PERIODIC_TRIGGER, AURA_PROC_TRIGGER) and e.trigger == area.spell
                        for e in data.effects.get(parent, {}).values()):
                return parent
    return 0


def does_damage(data, spell):
    return any(e.kind in (EFFECT_DAMAGE, EFFECT_LEECH) or (e.kind == EFFECT_AURA and e.aura == AURA_PERIODIC_DAMAGE)
               for e in data.effects.get(spell, {}).values())


def cone_and_width(data, area):
    """Cone angle and line width from spelltargetrestrictions, looked up on the
    area's spell first and then back up the spells that led to it"""
    angle = width = 0.0
    for spell in [area.spell] + list(reversed(area.path)):
        a, w = data.restrictions.get(spell, (0.0, 0.0))
        angle = angle or a
        width = width or w
    return angle, width


def choose_area(data, ability, siblings=()):
    """The area that makes the rule, or None with the reason left on the ability"""
    root = ability.spell
    text = ability_text(data, root, ability.section["body"], siblings)
    if ability.mark:
        text += "\n" + own_tokens(data.description(ability.mark), ability.mark)
    paths = follow(data, root)
    for spell in linked_spells(text):
        for reached, path in follow(data, spell, MAX_TRIGGER_DEPTH - 1).items():
            paths.setdefault(reached, [root] + path)

    pointed = pointed_areas(data, root, text)
    for area in pointed:
        area.path = paths.get(area.spell, [root, area.spell])
    pointed_small = [a for a in pointed if not a.room_wide()]

    reached = []
    for spell, path in paths.items():
        for area in effect_areas(data, spell):
            area.path = path
            reached.append(area)
    small = [a for a in reached if not a.room_wide()]
    worded = text_shape(text, [name for _, name in data.creatures.get(ability.encounter, [])])

    if TETHER_WORDS.search(own_words(text)) and not LINKS_WORDS.search(text) and is_debuff_on_players(data, root):
        # A tether has no area: a line from the source to each tethered player
        area = Area(root, 0, "line", DEFAULT_LINE_LENGTH, "target")
        area.found_by = "tether words"
        area.sized = False
        area.path = [root]
        return area

    if pointed_small:
        area = pointed_small[0]
    elif small:
        # Prefer a shaped area, then one that does damage, then the nearest
        small.sort(key=lambda a: (a.shape == "circle", a.effect != EFFECT_DAMAGE, len(a.path), -a.radius))
        area = small[0]
    elif worded and not is_debuff_on_players(data, root) and not (pointed or reached):
        # The words say cone or line and the data gives no size: the app's own size
        area = Area(root, 0, worded, DEFAULT_CONE_LENGTH if worded == "cone" else DEFAULT_LINE_LENGTH, "caster")
        area.found_by = "words"
        area.sized = False
        area.path = [root]
    else:
        if pointed or reached or whole_raid_text(text):
            ability.skip_reason = "hits the whole raid"
        elif is_aura_on_caster(data, root):
            ability.skip_reason = "a buff on the caster"
        elif not data.effects.get(root):
            ability.skip_reason = "no spell effects in the data"
        elif "tank" in ability.flags:
            ability.skip_reason = "tank hit with no area"
        else:
            ability.skip_reason = "no area in the data (one target, or left to a server script)"
        return None

    # The words can name a shape the targets don't (a scripted breath or beam)
    if area.shape == "circle" and worded and area.centre in ("caster", "front") and area.found_by == "effect":
        area.shape = worded
        area.charge = worded == "line" and bool(CHARGE_WORDS.search(text))

    if area.shape in ("cone", "line"):
        angle, width = cone_and_width(data, area)
        area.restricted = bool(angle if area.shape == "cone" else width)
        if angle < 0:
            # A negative cone opens behind the caster (Tail Lash, 1264467: -55)
            angle = -angle
            area.facing = 180.0
        area.angle = angle or DEFAULT_CONE_ANGLE
        area.width = width or DEFAULT_LINE_WIDTH
    return area


def effect_layout(data, spell):
    """What each effect does and whom it picks, and whether it triggers a spell"""
    return tuple((i, e.kind, e.aura, e.targets, e.trigger > 0)
                 for i, e in sorted(data.effects.get(spell, {}).items()))


def twin_spells(data, spell):
    """Spells with the same name, a nearby id, the same cast and duration and
    the same effects: the left and right breath, the same slam from either
    claw. A log can show any of them, so each gets the rule. A same-named spell
    that does something else is another part of the ability (its debuff, its
    damage), not a second way to cast it: Ravage 1296215 is a lone dummy
    beside the real cast 1277002 and never shows in a log."""
    name = data.name(spell)
    if not name:
        return []
    timing = data.misc.get(spell)
    if not timing or timing == (0, 0):
        # Instant, with no duration: too common a shape to call two spells one
        return []
    layout = effect_layout(data, spell)
    twins = []
    for other in data.spells_named(name):
        if other != spell and abs(other - spell) <= TWIN_ID_RANGE and data.misc.get(other) == timing \
                and data.effects.get(other) and effect_layout(data, other) == layout:
            twins.append(other)
    return twins


def colour(look):
    r, g, b = LOOK_COLOURS[look]
    return [r / 255.0, g / 255.0, b / 255.0, LOOK_ALPHA]


def make_rule(data, ability, area):
    root = ability.spell
    cast = data.cast_ms(root)
    lasts = data.duration_ms(area.spell) if area.spell != root else 0
    timed = min(lasts, LONGEST_TIMED_MS) if lasts > 0 else DEFAULT_DURATION_MS

    rule = {"spell": root, "timing": "OnCastSuccess", "anchor": "Caster", "shape": area.shape,
            "durationType": "timed", "durationMs": timed, "leadTimeMs": 0, "look": "",
            "ignoreEarlyPullCasts": True, "dimensions": [area.radius, 0.5, 0.0, 0.0],
            "facing": area.facing}

    on_players = is_debuff_on_players(data, root)
    debuff = root
    if area.after and not on_players:
        # "Upon expiration" of a debuff the ability hands out through a spell it
        # triggers (Raging Crosswinds, 1285419 -> 1285425)
        for spell in follow(data, root):
            if spell != root and is_debuff_on_players(data, spell):
                debuff, on_players = spell, True
                break

    holder = aura_holder(data, area) if area.found_by != "tether words" else 0
    if area.found_by == "tether words":
        rule.update(timing="Tether", anchor="SourceToTarget", look="tether", durationType="encounter",
                    durationMs=LONGEST_TIMED_MS, ignoreEarlyPullCasts=False)
        rule["dimensions"] = [area.radius, DEFAULT_LINE_WIDTH, 0.3, 0.0]
    elif holder:
        # No cast to draw from: the area lasts as long as the aura on the
        # caster, and the log shows the aura as a buff or a debuff on the npc
        shaped = area.shape in ("cone", "line")
        rule.update(spell=holder, timing="DuringDebuff" if data.aura_is_debuff(holder) else "DuringBuff",
                    anchor="TargetFacing" if shaped else "Target", durationType="encounter",
                    durationMs=LONGEST_TIMED_MS, leadTimeMs=0, ignoreEarlyPullCasts=False,
                    look={"cone": "frontal", "line": "beam"}.get(area.shape, ""))
        if area.shape == "cone":
            rule["dimensions"] = [area.radius, area.angle, 0.5, 0.0]
        elif area.shape == "line":
            rule["dimensions"] = [area.radius, area.width, 0.3, 0.0]
        ability.drawn_on = f"while the caster holds {data.name(holder)} {holder}"
    elif area.shape == "cone":
        rule.update(anchor="CasterFacing", look="frontal", leadTimeMs=cast)
        rule["dimensions"] = [area.radius, area.angle, 0.5, 0.0]
    elif area.shape == "line" and area.found_by == "effect" and area.charge:
        # A charge: whoever is within the radius of its path is hit, so the
        # line runs from the caster to its target and is twice the radius wide
        rule.update(anchor="SourceToTarget", look="beam", leadTimeMs=cast)
        rule["dimensions"] = [DEFAULT_LINE_LENGTH, area.radius * 2.0, 0.3, 0.0]
    elif area.shape == "line":
        rule.update(anchor="CasterFacing", look="beam", leadTimeMs=cast)
        rule["dimensions"] = [area.radius, area.width, 0.3, 0.0]
    elif on_players and area.after:
        # Lands where the player stands when the debuff ends
        rule.update(spell=debuff, timing="OnDebuffEnd", anchor="Target", durationMs=timed,
                    ignoreEarlyPullCasts=False)
    elif on_players and (area.spell != root or area.found_by != "effect"):
        rule.update(timing="DuringDebuff", anchor="Target", look="spread", durationType="encounter",
                    durationMs=LONGEST_TIMED_MS, ignoreEarlyPullCasts=False)
    elif area.centre == "caster" and area.spell != root and LEAP_WORDS.search(full_text(data, root)) and \
            data.logged(area.spell) and does_damage(data, area.spell):
        # The cast is where it leaps from; it hits round itself where it lands
        # (Oshir's Rupturing Pounce 1327317, landing with 1327320)
        rule.update(spell=area.spell, ignoreEarlyPullCasts=False,
                    timing="OnDebuffApplied" if burns_on(data, area.spell) else "OnDamage")
    elif area.centre in ("caster", "front"):
        aura = data.duration_ms(root) if is_aura_on_caster(data, root) else 0
        rule.update(anchor="Caster", leadTimeMs=cast,
                    durationMs=min(aura, LONGEST_TIMED_MS) if aura > 0 else timed)
    elif area.centre == "target":
        rule.update(anchor="Target", look="soak", leadTimeMs=cast)
    else:
        # A spot on the ground: the log only says where it hit people
        rule.update(spell=area.spell, timing="OnDamageTaken", anchor="Target", look="pool",
                    ignoreEarlyPullCasts=False)
    return rule


def role_of(ability, area):
    if area is None:
        reason = ability.skip_reason
        if reason == "hits the whole raid":
            return "raid"
        if reason == "a buff on the caster":
            return "buff"
        if "tank" in ability.flags:
            return "tank"
        return "unknown"
    look = ability.rule["look"]
    if look:
        return look
    if ability.drop:
        return "touch"
    if ability.rule["timing"] == "OnDebuffEnd":
        return "drop"
    return "dodge"


def section_difficulties(data, section_id):
    """The difficulties a section is shown on, or None for all of them"""
    seen = set()
    while section_id and section_id not in seen:
        seen.add(section_id)
        s = data.sections.get(section_id)
        if s is None:
            return None
        if s["difficulty_mask"] == MASK_LISTED:
            return data.section_difficulties.get(section_id, set())
        if s["difficulty_mask"] != MASK_AS_PARENT:
            return None
        section_id = s["parent"]
    return None


def surely_on(data, section_id):
    """The difficulties a section is sure to be on, or None for all: its own
    list, else what the heroic and mythic icons on it or above it say. Those
    icons can also mark an ability that only gains something there: Lens
    Flare 1319070 and Whirlwind 1322317 carry the mythic one and are in Normal
    kills. So a pull on another difficulty that lacks the ability proves nothing."""
    listed = section_difficulties(data, section_id)
    if listed is not None:
        return listed
    seen = set()
    while section_id and section_id not in seen:
        seen.add(section_id)
        s = data.sections.get(section_id)
        if s is None:
            break
        if s["icon_flags"] & (1 << ICON_FLAGS.index("mythic")):
            return {MYTHIC, MYTHIC_DUNGEON, MYTHIC_KEYSTONE}
        if s["icon_flags"] & (1 << ICON_FLAGS.index("heroic")):
            return {HEROIC, HEROIC_DUNGEON, MYTHIC, MYTHIC_DUNGEON, MYTHIC_KEYSTONE}
        section_id = s["parent"]
    return None


def measured_difficulties(measured):
    """The difficulty ids of the pulls a measurement is from; empty for one
    made before they were noted"""
    return {int(d) for d in (measured or {}).get("difficulties", {})}


def walk_sections(data, encounter):
    """Ability sections of an encounter on the chosen difficulty, in journal
    order, each with the creature section it sits under"""
    sections = {i: s for i, s in data.sections.items() if s["encounter"] == encounter}
    wanted = data.encounter_difficulties(encounter)
    out = []
    for i, s in sorted(sections.items(), key=lambda kv: kv[1]["order"]):
        if s["type"] != SECTION_SPELL or s["spell"] <= 0:
            continue
        shown = section_difficulties(data, i)
        if shown is not None and not shown & wanted:
            continue
        caster = ""
        parent = s["parent"]
        seen = set()
        while parent and parent not in seen:
            seen.add(parent)
            p = data.sections.get(parent)
            if p is None:
                break
            if p["type"] == 1:
                caster = p["title"]
                break
            parent = p["parent"]
        out.append((i, s, caster))
    return out


def boss_name(data, encounter):
    found = sorted(data.creatures.get(encounter, []))
    return found[0][1] if found else data.encounters[encounter]["name"]


def burns_on(data, spell):
    """It leaves damage over time on the players it hits"""
    return is_debuff_on_players(data, spell) and \
        any(e.kind == EFFECT_AURA and e.aura == AURA_PERIODIC_DAMAGE for e in data.effects.get(spell, {}).values())


def is_scripted(data, spell):
    """Instant, and every effect only hands the spell to a server script: the
    journal's spell for an ability that reaches players through other spells"""
    if data.cast_ms(spell):
        return False
    return all(e.kind in SCRIPT_EFFECTS for e in data.effects.get(spell, {}).values())


def same_named_debuff(data, spell, hits=None):
    """The debuff on players that carries the same name: Serpent's Fury
    (1297367) is a script and players get 1305621, which is what the log shows.
    With the ability's hits, only one that belongs to it."""
    name = data.name(spell)
    found = [other for other in data.spells_named(name)
             if other != spell and abs(other - spell) <= TWIN_ID_RANGE and is_debuff_on_players(data, other) and
             (hits is None or belongs(data, other, spell, hits))]
    return min(found, key=lambda other: abs(other - spell)) if found else 0


def belongs(data, spell, root, hits=()):
    """The spell is part of the ability: it borrows its description, or is
    quoted in it, or the ability or one of its hits triggers or ends it (Echo
    Assault's hit 1294410 takes off the debuff 1294406 that warned of it)"""
    return description_root(data, spell) == root or spell in linked_spells(data.description(root)) or \
        any(spell in follow(data, s) for s in (root, *hits))


def quoted_hits(data, root):
    """The logged spells an ability's text takes its damage from:
    "inflicting $1308081s1 Shadow damage". """
    found = [int(m.group(1) or root) for m in DAMAGE_WORDS.finditer(full_text(data, root))]
    return [s for s in dict.fromkeys(found) if data.logged(s) and does_damage(data, s)]


def own_tokens(text, spell):
    """$s3 in a spell's text means that spell's own effect: name the spell, so
    the text can be read beside another spell's"""
    return re.sub(r"\$([sSaAdDtT]\d)", lambda m: f"${spell}{m.group(1)}", text)


def is_field_aura(data, spell):
    """A damage-over-time aura on players that lasts while they stand in
    something: no duration of its own and only aura effects"""
    effects = data.effects.get(spell, {}).values()
    return data.duration_ms(spell) < 0 and is_debuff_on_players(data, spell) and \
        all(e.kind == EFFECT_AURA for e in effects) and any(e.aura == AURA_PERIODIC_DAMAGE for e in effects)


def pool_auras(data, spell):
    """The aura a pool puts on players standing in it: a spell that borrows the
    pool's description and deals damage over time (Caustic Residue: the pool
    is 1296602, players get 1296667)"""
    return [other for other in data.borrowers(spell)
            if any(e.kind == EFFECT_AURA and e.aura == AURA_PERIODIC_DAMAGE
                   for e in data.effects.get(other, {}).values())]


def log_name(data, encounter):
    return data.log_names.get(data.encounters[encounter]["dungeon_encounter"]) or data.encounters[encounter]["name"]


def build_encounter(data, encounter, measured=None):
    """measured: what check_boss_rules_log.py measured of this boss, or None"""
    boss = boss_name(data, encounter)
    abilities = []
    seen_spells = set()
    sections = walk_sections(data, encounter)
    siblings = {section["spell"] for _, section, _ in sections}
    by_section = {}
    for section_id, section, caster in sections:
        spell = section["spell"]
        if spell in seen_spells:
            continue
        seen_spells.add(spell)
        ability = Ability(encounter, section, spell, caster or boss)
        ability.section_id = section_id
        ability.flags = [name for bit, name in enumerate(ICON_FLAGS) if section["icon_flags"] & (1 << bit)]
        if is_scripted(data, spell):
            ability.mark = same_named_debuff(data, spell)
            hits = quoted_hits(data, spell)
            if ability.mark and hits and not belongs(data, ability.mark, spell, hits):
                # Another boss's: Void Eruption 1307630 takes its damage from
                # 1308081, and 1290937 only has the same name
                ability.mark = same_named_debuff(data, spell, hits)
                ability.hit = 0 if ability.mark else hits[0]
        area = choose_area(data, ability, siblings - {spell})
        ability.area = area
        if area is not None:
            ability.rule = make_rule(data, ability, area)
            text = data.description(spell)
            circle_at = ability.rule["anchor"] if ability.rule["shape"] == "circle" else None
            timing = ability.rule["timing"]
            if area.radius >= SPREAD_ROOM_WIDE_YARDS and (
                    timing in ("DuringDebuff", "OnDebuffEnd") or
                    (circle_at == "Target" and timing in ("OnDebuffApplied", "OnDamageTaken"))):
                # Round every player that big, it covers the room
                ability.rule = None
                ability.area = area = None
                ability.skip_reason = "hits the whole raid"
            elif circle_at == "Caster" and not DISTANCE_WORDS.search(text) and (
                    area.radius >= CASTER_ROOM_WIDE_YARDS or
                    (area.effect == EFFECT_DUMMY and RANDOM_PLAYER_WORDS.search(text))):
                # Grasping Fangs looks 45 yd round for random players to bite
                ability.rule = None
                ability.area = area = None
                ability.skip_reason = ("hits the whole raid" if whole_raid_text(text) else
                                       "reaches the whole room to pick who it hits")
        abilities.append(ability)
        by_section[section_id] = ability
    by_spell = {a.spell: a for a in abilities}

    for ability in abilities:
        text = data.description(ability.spell)

        # "Casts Light Edict and Void Edict simultaneously": the same rule as
        # the first ability it names
        named = CASTS_TOKEN.search(text)
        source = by_spell.get(int(named.group(1))) if named else None
        if source is not None and source.rule is not None and source is not ability and \
                (ability.rule is None or ability.area.shape != source.area.shape):
            ability.area = source.area
            ability.rule = dict(source.rule, spell=ability.spell)
            ability.copied_from = source.spell
            continue

        # "Charges toward the player marked by X": a line from the caster to the
        # marked player while the mark lasts, as wide as the charge hits. A mark
        # with no end of its own stays until the charge takes it off (Serpent's
        # Fury 1305621, all six charges of a Mythic kill), up to 70 s later, so
        # there the line is drawn ahead of that moment only.
        toward = CHARGE_TOWARD.search(text)
        if toward and ability.area is not None:
            marked = int(toward.group(1))
            mark = marked if is_debuff_on_players(data, marked) else same_named_debuff(data, marked)
            if mark:
                ability.rule = dict(ability.rule, spell=mark, timing="Fixate", anchor="SourceToTarget",
                                    shape="line", look="tether", durationType="encounter",
                                    durationMs=LONGEST_TIMED_MS, leadTimeMs=0, ignoreEarlyPullCasts=False,
                                    dimensions=[DEFAULT_LINE_LENGTH, ability.area.radius * 2.0, 0.3, 0.0])
                if data.duration_ms(mark) < 0:
                    ability.rule.update(timing="OnDebuffEnd", look="beam", durationType="timed",
                                        durationMs=DEFAULT_DURATION_MS + 1000, leadTimeMs=DEFAULT_DURATION_MS)
                ability.drawn_on = "charge toward a mark"
                continue

        # The ability's own spell is never cast; players get a debuff of the
        # same name, and the area sits round them while it lasts
        if ability.hit and ability.rule is not None and ability.rule["spell"] == ability.spell and \
                ability.rule["shape"] == "circle":
            ability.rule = dict(ability.rule, spell=ability.hit, timing="OnDamageTaken", anchor="Target", look="",
                                durationType="timed", durationMs=DEFAULT_DURATION_MS, leadTimeMs=0,
                                ignoreEarlyPullCasts=False)
            ability.drawn_on = "the hit its words name"
            continue
        if ability.mark and ability.rule is not None and ability.rule["spell"] == ability.spell and \
                ability.rule["shape"] == "cone":
            # A cone has to come from someone: the same-named aura is the
            # caster's own while it fires (The Oracle holds Desolation Beam
            # 1319588 for its 8 s)
            ability.rule = dict(ability.rule, spell=ability.mark, timing="DuringBuff", anchor="TargetFacing",
                                durationType="encounter", durationMs=LONGEST_TIMED_MS, leadTimeMs=0,
                                ignoreEarlyPullCasts=False)
            ability.drawn_on = f"while the caster holds {data.name(ability.mark)} {ability.mark}"
            continue
        if ability.mark and ability.rule is not None and ability.rule["spell"] == ability.spell and \
                ability.rule["shape"] == "line":
            # A charge or leap with no cast: only where it lands is known, and
            # the radius is how far off it picks a player (Ardent Leap 1317555,
            # 50 yd), not how wide it hits
            ability.rule = dict(ability.rule, spell=ability.mark, timing="OnDebuffApplied", anchor="Target",
                                shape="circle", dimensions=[DROP_MARK_YARDS, 0.5, 0.0, 0.0], durationType="timed",
                                durationMs=DEFAULT_DURATION_MS, leadTimeMs=0, ignoreEarlyPullCasts=False,
                                look="", facing=0.0)
            ability.area.sized = False
            ability.drawn_on = "where the charge lands"
            continue
        if ability.mark and ability.rule is not None and ability.rule["spell"] == ability.spell:
            ability.rule = dict(ability.rule, spell=ability.mark, timing="DuringDebuff", anchor="Target",
                                durationType="encounter", durationMs=LONGEST_TIMED_MS, leadTimeMs=0,
                                ignoreEarlyPullCasts=False, look="", colour="soak")
            ability.drawn_on = "same-named debuff"
            continue

        # A pool made by an area trigger: the client has no size for it, so it
        # takes the size of the hit that forms it (the parent ability), drawn
        # where a player steps in
        if ability.rule is None and any(e.kind == EFFECT_AREATRIGGER
                                        for e in data.effects.get(ability.spell, {}).values()):
            auras = pool_auras(data, ability.spell)
            parent = by_section.get(ability.section["parent"])
            if auras and parent is not None and parent.area is not None and parent.area.shape == "circle":
                area = Area(auras[0], 0, "circle", parent.area.radius, "target")
                area.found_by = "pool of"
                area.sized = False
                area.path = [ability.spell, auras[0]]
                ability.area = area
                ability.rule = {"spell": auras[0], "timing": "OnDebuffApplied", "anchor": "Target",
                                "shape": "circle", "durationType": "timed", "durationMs": DEFAULT_DURATION_MS,
                                "leadTimeMs": 0, "look": "", "colour": "pool", "ignoreEarlyPullCasts": False,
                                "dimensions": [parent.area.radius, 0.5, 0.0, 0.0], "facing": 0.0}
                ability.drawn_on = "pool sized by the hit that forms it"
                ability.skip_reason = ""
                continue

        # The journal lists the pool's own aura under the ability that lays
        # it: Galvazzt's Induction (1290531) forms an area trigger, and the
        # Induction Field under it (1291815) hurts whoever stands in it. Drawn
        # where a player gets the aura, as big as the hit that forms it when
        # that is not the whole room, else the app's own pool size. A beam's
        # length says nothing about the pool it leaves (Lightsap): no rule.
        parent = by_section.get(ability.section["parent"])
        if ability.rule is None and parent is not None and is_field_aura(data, ability.spell) and \
                (parent.area is None or parent.area.shape == "circle") and \
                any(e.kind == EFFECT_AREATRIGGER for spell in follow(data, parent.spell)
                    for e in data.effects.get(spell, {}).values()):
            sized = parent.area is not None and not parent.area.room_wide()
            radius = parent.area.radius if sized else DEFAULT_POOL_YARDS
            area = Area(ability.spell, 0, "circle", radius, "target")
            area.found_by = "field under the ability that lays it"
            area.sized = False
            area.path = [parent.spell, ability.spell]
            ability.area = area
            ability.rule = {"spell": ability.spell, "timing": "OnDebuffApplied", "anchor": "Target",
                            "shape": "circle", "durationType": "timed", "durationMs": DEFAULT_DURATION_MS,
                            "leadTimeMs": 0, "look": "", "colour": "pool", "ignoreEarlyPullCasts": False,
                            "dimensions": [radius, 0.5, 0.0, 0.0], "facing": 0.0}
            ability.drawn_on = f"field laid by {data.name(parent.spell)} {parent.spell}" + \
                               ("" if sized else f", sized {DEFAULT_POOL_YARDS:g} yd (the app's pool size)")
            ability.skip_reason = ""

    find_drops(data, abilities, measured)
    place_by_text(data, abilities, siblings)
    warn_of_end(data, abilities, siblings)
    fit_to_log(data, abilities, measured)
    draw_ahead(data, abilities, siblings, measured)

    for ability in abilities:
        if ability.rule is not None and ability.rule["spell"] == ability.spell:
            ability.twins = [t for t in twin_spells(data, ability.spell) if t not in siblings]
        ability.role = role_of(ability, ability.area)
    return abilities


# --- Placed by the words ---------------------------------------------------------
#
# Much of what adds do has no area in the spell tables: a totem that ensnares
# a player, a phantasm that channels on one, a pool whose size the server
# keeps. The words and the spell's own telegraph still place it:
#   - a cone or line the words put in front of the caster
#   - a circle the game draws for it (GameData.telegraphs): round whoever holds
#     the aura, else where it hits
#   - a hold on a player: a line from the one that holds to the player
#   - a shot at a player that hits whoever is in the way: a line to that player
#   - players marked, or linked to each other: a small circle on each
#   - a barrier an add carries: a small circle on the add
# Whatever has a place but no size and no such words is left out, not guessed.

def parts_of(data, root):
    """The spells an ability is made of, nearest first"""
    return list(dict.fromkeys([root] + list(follow(data, root)) + sorted(data.borrowers(root))))


def place_by_text(data, abilities, siblings):
    taken = {a.rule["spell"] for a in abilities if a.rule is not None}
    for ability in abilities:
        if ability.rule is not None or ability.pool_spell or "tank" in ability.flags and \
                not FRONT_WORDS.search(full_text(data, ability.spell)):
            continue
        found = placed(data, ability)
        if found is None or found[0]["spell"] in taken or \
                found[0]["spell"] in siblings and found[0]["spell"] != ability.spell:
            continue
        rule, sized, why = found
        taken.add(rule["spell"])
        area = Area(rule["spell"], 0, rule["shape"], rule["dimensions"][0], "target")
        area.found_by, area.sized, area.path = why, sized, [ability.spell, rule["spell"]]
        ability.area, ability.rule, ability.drawn_on, ability.skip_reason = area, rule, why, ""
        ability.placed = True
        if rule["timing"] in DEBUFF_TIMINGS:
            ability.twins = [t for t in twin_spells(data, rule["spell"]) if t not in siblings and t not in taken]


def placed(data, ability):
    """(rule, whether the data gives its size, how it was found), or None"""
    root = ability.spell
    text = full_text(data, root)
    named = linked_spells(text)
    parts = [s for s in parts_of(data, root) if data.logged(s)]
    debuffs = [s for s in parts if is_debuff_on_players(data, s)]
    held = [s for s in parts if is_aura_on_caster(data, s) and data.duration_ms(s) != 0]
    hits = quoted_hits(data, root)

    def lasting(spell, timing, anchor, shape, look, dimensions, **more):
        return dict({"spell": spell, "timing": timing, "anchor": anchor, "shape": shape, "look": look,
                     "durationType": "encounter", "durationMs": LONGEST_TIMED_MS, "leadTimeMs": 0,
                     "ignoreEarlyPullCasts": False, "dimensions": dimensions + [0.0] * (4 - len(dimensions)),
                     "facing": 0.0}, **more)

    def on_holder(spell, anchor, shape, look, dimensions, **more):
        if data.aura_is_debuff(spell):
            return lasting(spell, "DuringDebuff", anchor, shape, look, dimensions, onCaster=True, **more)
        return lasting(spell, "DuringBuff", anchor, shape, look, dimensions, **more)

    # An aimed line that reaches across the room is still a line
    for area in [a for s in parts_of(data, root) for a in effect_areas(data, s)]:
        if area.shape == "line" and area.room_wide() and data.cast_ms(root) and data.logged(root):
            width = cone_and_width(data, area)[1] or DEFAULT_LINE_WIDTH
            return dict(lasting(root, "OnCastSuccess", "CasterFacing", "line", "beam",
                                [min(area.radius, ROOM_WIDE_YARDS), width, 0.3]), durationType="timed",
                        durationMs=DEFAULT_DURATION_MS, leadTimeMs=data.cast_ms(root)), True, "a line across the room"

    if FRONT_WORDS.search(text) and (hits or root in held):
        if root in held and hits and re.search(r"\bbeam\b", text, re.I) and is_debuff_on_players(data, hits[0]):
            # A beam held on whoever is in it: Omega Beam 1308392 hit one
            # player at a time, a third of its hits outside a cone from the
            # boss's facing
            return lasting(hits[0], "Fixate", "SourceToTarget", "line", "beam",
                           [DEFAULT_LINE_LENGTH, DEFAULT_LINE_WIDTH, 0.3]), True, "a beam on whoever is in it"
        cone = [DEFAULT_CONE_LENGTH, DEFAULT_CONE_ANGLE, 0.5]
        if root in held:
            return on_holder(root, "TargetFacing", "cone", "frontal", cone), False, "a cone in the words"
        if data.cast_ms(root) and data.logged(root):
            return dict(lasting(root, "OnCastSuccess", "CasterFacing", "cone", "frontal", cone), durationType="timed",
                        durationMs=DEFAULT_DURATION_MS, leadTimeMs=data.cast_ms(root)), False, "a cone in the words"
        return dict(lasting(hits[0], "OnDamage", "CasterFacing", "cone", "frontal", cone), durationType="timed",
                    durationMs=DEFAULT_DURATION_MS), False, "a cone in the words"

    # What the words give players under the ability's own name is part of it
    own = debuffs + [s for s in named if s not in debuffs and data.name(s) == data.name(root) and
                     data.logged(s) and is_debuff_on_players(data, s)]
    to_player = [DEFAULT_LINE_LENGTH, DEFAULT_LINE_WIDTH, 0.3]
    if HOLDS_WORDS.search(text) and own:
        return lasting(own[0], "Fixate", "SourceToTarget", "line", "tether", to_player), True, "holds on to a player"

    if AIMED_WORDS.search(text) and IN_THE_WAY_WORDS.search(text):
        warned = [s for s in own if TARGETED_WORDS.search(data.description(s))]
        if warned:
            return lasting(warned[0], "Fixate", "SourceToTarget", "line", "beam", to_player), True, \
                "a line to the player it warns"
        shown = dict(durationType="timed", durationMs=DEFAULT_DURATION_MS)
        casts = [s for s in dict.fromkeys(parts + named + [description_root(data, root)]) if
                 data.logged(s) and data.cast_ms(s) and
                 any(e.targets[0] in AT_TARGET for e in data.effects.get(s, {}).values())]
        if casts:
            return lasting(casts[0], "OnCastSuccess", "SourceToTarget", "line", "beam", to_player,
                           **dict(shown, leadTimeMs=data.cast_ms(casts[0]))), True, "a line to the player it is cast at"
        if hits:
            return lasting(hits[0], "OnDamageTaken", "SourceToTarget", "line", "beam", to_player, **shown), True, \
                "a line to the player it hits"

    drawn = [s for s in parts_of(data, root) if data.telegraphs.get(s)]
    if drawn and THERE_WORDS.search(text):
        spell, size = drawn[0], data.telegraphs[drawn[0]]
        why = f"the {size:g} yd circle the game draws for {data.name(spell)} {spell}"
        if spell in debuffs:
            return lasting(spell, "DuringDebuff", "Target", "circle", "spread", [size, 0.5]), True, why
        if spell in held:
            return on_holder(spell, "Target", "circle", "", [size, 0.5]), True, why
        if hits:
            return dict(lasting(hits[0], "OnDamageTaken", "Target", "circle", "pool", [size, 0.5]),
                        durationType="timed", durationMs=DEFAULT_DURATION_MS), True, why

    # A hunger's own aura is put on the players it names ("marks random
    # players with Hunger: Mote"), though its target reads as its caster
    if FALLOFF_WORDS.search(text) and debuffs:
        return lasting(debuffs[0], "DuringDebuff", "Target", "circle", "spread", [DROP_MARK_YARDS, 0.5]), False, \
            "players to stand away from"

    marked = debuffs or [s for s in held if s == root and f"$@spellname{root}" in text]
    if marked and (MARKED_WORDS.search(text) or LINKS_WORDS.search(text)):
        return lasting(marked[0], "DuringDebuff", "Target", "circle", "spread", [DROP_MARK_YARDS, 0.5]), False, \
            "players marked" if MARKED_WORDS.search(text) else "players linked"

    if BARRIER_WORDS.search(text) and hits and held:
        return on_holder(held[0], "Target", "circle", "", [DROP_MARK_YARDS, 0.5]), False, "a barrier it carries"
    return None


def warn_of_end(data, abilities, siblings):
    """A debuff the words end in another ability that has a rule: that one's
    circle goes round whoever holds the debuff, so it shows before it lands.
    Unstable Energy (1307616) puts a 6 s debuff on three or four players, and
    in a Vixilath kill each Void Eruption hit on the ms the debuff went."""
    by_spell = {a.spell: a for a in abilities}
    for ability in abilities:
        ends = ENDS_IN_WORDS.search(full_text(data, ability.spell)) if ability.rule is None else None
        burst = by_spell.get(int(ends.group(1))) if ends else None
        if burst is None or burst.rule is None or burst.rule["shape"] != "circle":
            continue
        held = [s for s in data.spells_named(data.name(ability.spell))
                if abs(s - ability.spell) <= TWIN_ID_RANGE and data.logged(s) and is_debuff_on_players(data, s) and
                (s not in siblings or s == ability.spell)]
        if not held:
            continue
        # One spell a number of targets or difficulty: the same debuff, whichever shows
        held.sort(key=lambda s: abs(s - ability.spell))
        size = burst.rule["dimensions"][0]
        area = Area(held[0], 0, "circle", size, "target")
        area.found_by, area.sized, area.path = "the burst it ends in", True, [ability.spell, held[0]]
        ability.area, ability.skip_reason, ability.placed = area, "", True
        ability.rule = {"spell": held[0], "timing": "DuringDebuff", "anchor": "Target", "shape": "circle",
                        "look": "spread", "durationType": "encounter", "durationMs": LONGEST_TIMED_MS,
                        "leadTimeMs": 0, "ignoreEarlyPullCasts": False, "dimensions": [size, 0.5, 0.0, 0.0],
                        "facing": 0.0}
        ability.twins = held[1:]
        ability.drawn_on = f"until it ends in {data.name(burst.spell)}, {size:g} yd"


# --- Drop then touch ---------------------------------------------------------

def triggered_by(data):
    """spell -> the spells that trigger it"""
    if getattr(data, "_triggered_by", None) is None:
        back = defaultdict(set)
        for spell, effects in data.effects.items():
            for e in effects.values():
                if e.trigger > 0:
                    back[e.trigger].add(spell)
        data._triggered_by = back
    return data._triggered_by


def touch_burst(data, glob):
    """The debuff a glob puts on players when touched, or 0. A glob is an
    area trigger whose text says it bursts on contact; its burst is the spell
    its text quotes the damage of, when that spell puts a debuff on players
    (Viscous Cyst 1287008 -> 1287205)."""
    if not any(e.kind == EFFECT_AREATRIGGER for e in data.effects.get(glob, {}).values()):
        return 0
    text = data.description(glob)
    if not CONTACT_WORDS.search(text):
        return 0
    # The spells the text quotes or names, and what each of them triggers:
    # Caustic Globule (1289993) quotes 1290338's damage, which puts Eternal
    # Venom (1290336, also named) on whoever touched it
    named = linked_spells(text) + [int(x) for x in SPELL_NAME_TOKEN.findall(text)]
    for spell in named:
        if spell == glob:
            continue
        if is_debuff_on_players(data, spell):
            return spell
        for e in data.effects.get(spell, {}).values():
            if e.trigger > 0 and e.trigger != glob and is_debuff_on_players(data, e.trigger):
                return e.trigger
    return 0


def dropping_debuff(data, glob, reachable):
    """The debuff on players that leaves the glob behind: up the spells that
    trigger it, the nearest debuff that a journal ability reaches. Venomous
    Surge's debuff 1305963 triggers 1306120 when it ends, which forms the
    glob."""
    back = triggered_by(data)
    frontier, seen = [glob], {glob}
    for _ in range(DROP_DEPTH):
        found = []
        for spell in frontier:
            for parent in sorted(back.get(spell, ())):
                if parent in seen:
                    continue
                seen.add(parent)
                if parent in reachable and is_debuff_on_players(data, parent):
                    return parent
                found.append(parent)
        frontier = found
    return 0


def drop_candidates(data, abilities):
    """What the game data says may be drop-then-touch: (ability, debuff,
    glob, burst, how long the glob lasts). The ability is the glob's own
    journal entry when it has one, else the one whose spells reach the debuff."""
    reach = {}
    for ability in abilities:
        for spell in follow(data, ability.spell, MAX_TRIGGER_DEPTH + DROP_DEPTH):
            reach.setdefault(spell, ability)
    by_spell = {a.spell: a for a in abilities}
    found = []
    for glob in sorted(reach):
        burst = touch_burst(data, glob)
        if not burst:
            continue
        debuff = dropping_debuff(data, glob, reach)
        if not debuff:
            continue
        lasts = data.duration_ms(glob)
        lasts = min(lasts, DROP_LONGEST_MS) if lasts > 0 else DROP_LONGEST_MS
        found.append((by_spell.get(glob) or reach[debuff], debuff, glob, burst, lasts))
    return found


def drop_verdict(stats):
    """What a log says of a drop-then-touch pair: True, False, or None when
    it has too few touches (check_boss_rules_log.drop_matches made stats)"""
    if not stats or stats["touches"] < DROP_CONFIRMED_TOUCHES:
        return None
    return stats["matched"] >= DROP_CONFIRMED_SHARE * stats["touches"]


def find_drops(data, abilities, measured=None):
    """Drop-then-touch abilities: a mark where the debuff ends, gone when a
    player touches it. Some globs fall all through a debuff rather than when
    it ends (The Twin Fangs' Caustic Globule); the data does not tell them
    apart, the logs do: with a measurement, a pair the kills do not bear out
    is left out."""
    reach = {}
    for ability in abilities:
        for spell in follow(data, ability.spell, MAX_TRIGGER_DEPTH + DROP_DEPTH):
            reach.setdefault(spell, ability)
    found = []
    for owner, debuff, glob, burst, lasts in drop_candidates(data, abilities):
        stats = (measured or {}).get("drops", {}).get(f"{debuff}:{burst}")
        verdict = drop_verdict(stats)
        seen = f"{stats['matched']} of {stats['touches']} touches had someone at a mark" if stats else ""
        if verdict is False:
            owner.drop_note = f"looks like drop then touch ({data.name(debuff)} {debuff} leaves {data.name(glob)} " \
                              f"{glob}), but in the measured pulls only {seen}"
            continue
        owner.drop_note = seen or ("unconfirmed: from the data alone" if not measured
                                   else "unconfirmed: not seen in a measured pull")
        rule = {"spell": debuff, "timing": "OnDebuffEnd", "anchor": "Target", "shape": "circle",
                "durationType": "timed", "durationMs": lasts,
                "leadTimeMs": 0, "look": "", "colour": "soak", "ignoreEarlyPullCasts": False,
                "dimensions": [DROP_MARK_YARDS, 0.5, 0.0, 0.0], "facing": 0.0,
                "untilSpellId": burst, "untilEvent": "AuraApplied", "untilMatch": "Near",
                "untilRadius": DROP_CLEAR_YARDS}
        area = Area(debuff, 0, "circle", DROP_MARK_YARDS, "target")
        area.found_by = "drop then touch"
        area.sized = False
        area.path = [owner.spell, debuff, glob]
        owner.area, owner.rule, owner.skip_reason = area, rule, ""
        owner.drawn_on = f"drop then touch: {data.name(debuff)} {debuff} leaves {data.name(glob)} {glob}, " \
                         f"touched it puts {burst} on players"
        owner.drop = (debuff, glob, burst)
        # The ability that hands out the debuff is the same mechanic: no
        # second rule for it
        other = reach[debuff]
        if other is not owner and other.rule is None:
            other.skip_reason = f"drawn by the drop rule on {data.name(owner.spell)} {owner.spell}"
        found.append(owner)
    return found


# --- What the log shows ----------------------------------------------------------
#
# A rule waits for one event of one spell, and the spell the data leads to is
# not always the one the log shows: the journal's spell can be a holder for
# the description that is never logged (Shell Spin 1296061; the cast is
# 1296062), a debuff that marks the player can be kept out of the log
# (Thunder and Lightning 1288074), and a cast can reach the log with no target.
# The other spells of the same ability then stand in for it.

# "Marks several players to be struck ... with a $@spellname1321121"
# The circles the game draws on the ground (GameData._read_telegraphs)
TELEGRAPH_COLUMNS = {
    "spellvisualkitdecalattach": {"30408167": {"kit": 4, "radius": 8}},
    "spellvisualevent": {"865f512e": {"kit": 7, "visual": 10}},
    "spellxspellvisual": {"7994a890": {"visual": 2, "spell": 12}},
}

# Which dungeons a season has (check_season)
SEASON_COLUMNS = {
    "mythicplusseasontrackedmap": {"03958f0d": {"challenge": 0, "season": 1}},
    "mapchallengemode": {"aac13a73": {}},
    "journaltierxinstance": {"bfcbf1f0": {"tier": 0, "instance": 1}},
    "journalinstance": {"6c5ed7f2": {}},
}

MARKS_WORD = re.compile(r"\bmark(?:s|ed|ing)?\b", re.I)

CAST_TIMINGS = ("OnCastSuccess", "OnCastStart")
DEBUFF_TIMINGS = ("DuringDebuff", "OnDebuffApplied", "OnDebuffEnd", "Fixate", "Tether")
BUFF_TIMINGS = ("DuringBuff", "OnBuffApplied", "OnBuffEnd")


def description_root(data, spell):
    """The spell whose description this one borrows, followed to the end"""
    seen = {spell}
    while True:
        match = DESC_LINK.match(data.description(spell).strip())
        if not match or int(match.group(1)) in seen:
            return spell
        spell = int(match.group(1))
        seen.add(spell)


def kin(data, ability):
    """The other spells of an ability, nearest first: the spells its spells
    trigger, those that share its description, those its text quotes, and
    same-named spells close in id"""
    root = ability.spell
    rule_spell = ability.rule["spell"] if ability.rule else root
    area_spell = ability.area.spell if ability.area else root
    keys = {root, rule_spell, area_spell}
    roots = {description_root(data, k) for k in keys}
    found = set(follow(data, root, MAX_TRIGGER_DEPTH + 1)) | set(follow(data, rule_spell))
    for spell in keys | roots:
        found.add(spell)
        found.update(data.borrowers(spell))
        found.update(linked_spells(data.description(spell)))
    for spell in keys:
        found.update(o for o in data.spells_named(data.name(spell)) if abs(o - spell) <= TWIN_ID_RANGE)
    names = {data.name(k) for k in keys} - {""}
    found = [s for s in found if s > 0 and s in data.names]
    return sorted(found, key=lambda s: (description_root(data, s) not in roots, data.name(s) not in names,
                                        abs(s - rule_spell)))


class DataSight:
    """What the game data says the log will show of a spell"""

    def __init__(self, data):
        self.data = data

    def __call__(self, spell, kind):
        data = self.data
        if not data.logged(spell):
            return 0
        if kind in ("cast", "cast_target"):
            return int(data.cast_ms(spell) > 0)
        if kind in ("aura_player", "removed_player"):
            return int(is_debuff_on_players(data, spell))
        if kind == "buff":
            return int(is_aura_on_caster(data, spell) and not data.aura_is_debuff(spell))
        if kind == "debuff_npc":
            return int(is_aura_on_caster(data, spell) and data.aura_is_debuff(spell))
        if kind == "damage":
            return int(does_damage(data, spell))
        return 0


class LogSight:
    """What measured pulls showed of a spell (check_boss_rules_log.py --measure-out)"""

    def __init__(self, seen):
        self.seen = seen

    def __call__(self, spell, kind):
        return self.seen.get(str(spell), {}).get(kind, 0)


def named_mark(data, ability):
    """The debuff the ability's text says it marks players with, or 0:
    Alignment Blade 1334330 "marks several players ... with a Targeting
    Signature", and its blades fall where those players were"""
    text = data.description(ability.spell)
    if not MARKS_WORD.search(text):
        return 0
    for spell in (int(x) for x in SPELL_NAME_TOKEN.findall(text)):
        if spell != ability.spell and data.duration_ms(spell) > 0 and data.logged(spell) and \
                is_debuff_on_players(data, spell) and description_root(data, spell) == ability.spell:
            return spell
    return 0


def on_mark(data, rule, mark):
    """The rule, drawn on the marked player while the mark lasts. A line's
    direction isn't known there, so its width gives the size."""
    size = rule["dimensions"][1] if rule["shape"] == "line" else rule["dimensions"][0]
    return dict(rule, spell=mark, timing="DuringDebuff", anchor="Target", shape="circle", look="spread",
                dimensions=[size, 0.5, 0.0, 0.0], facing=0.0, durationType="encounter", durationMs=LONGEST_TIMED_MS,
                leadTimeMs=0, ignoreEarlyPullCasts=False)


def on_hit(rule, spell):
    """The rule, drawn when the spell hits: a circle or cone where the caster
    is, a line on whoever it hits. A line can come from anywhere and several
    at once, so the caster's facing says nothing of it (Energy Beam 1323851)."""
    if rule["anchor"] == "Caster" and rule["dimensions"][0] >= SPREAD_ROOM_WIDE_YARDS * 2:
        return None    # round the whole room at every hit
    hit = dict(rule, spell=spell, timing="OnDamage", durationType="timed", durationMs=DEFAULT_DURATION_MS, leadTimeMs=0,
               ignoreEarlyPullCasts=False)
    if rule["shape"] == "line" or rule["anchor"] == "Target":
        hit.update(timing="OnDamageTaken", anchor="Target", facing=0.0)
    if rule["shape"] == "line":
        hit.update(shape="circle", look="", colour=rule.get("colour") or rule["look"] or "beam",
                   dimensions=[max(rule["dimensions"][1], DROP_MARK_YARDS), 0.5, 0.0, 0.0])
    return hit


def rule_shows(rule, sight):
    """How often the event the rule waits for was seen"""
    spell, timing, anchor = rule["spell"], rule["timing"], rule["anchor"]
    if timing in DEBUFF_TIMINGS and rule.get("onCaster"):
        return sight(spell, "debuff_npc")
    if timing == "OnCastSuccess":
        return sight(spell, "cast_target" if anchor in ("Target", "SourceToTarget") else "cast")
    if timing == "OnCastStart":
        return sight(spell, "start") if isinstance(sight, LogSight) else sight(spell, "cast")
    if timing == "OnDebuffEnd":
        return sight(spell, "removed_player") + (sight(spell, "removed_npc") if anchor != "Target" else 0)
    if timing in DEBUFF_TIMINGS:
        return sight(spell, "aura_player") + sight(spell, "debuff_npc")
    if timing in BUFF_TIMINGS:
        return sight(spell, "buff_player" if rule.get("onPlayers") else "buff")
    if timing in ("OnDamageTaken", "OnDamage"):
        return sight(spell, "damage")
    return 0


def stand_ins(data, ability, rule):
    """Rules that draw the same thing from other spells of the ability, in the
    order to try them"""
    spells = kin(data, ability)
    named = {data.name(rule["spell"]), data.name(ability.spell)} - {""}
    same = [s for s in spells if data.name(s) in named]
    timing, anchor = rule["timing"], rule["anchor"]
    hit = dict(rule, timing="OnDamageTaken", anchor="Target", leadTimeMs=0, durationType="timed",
               durationMs=DEFAULT_DURATION_MS, ignoreEarlyPullCasts=False)
    if timing in CAST_TIMINGS and anchor in ("Caster", "CasterFacing"):
        for s in same:
            yield dict(rule, spell=s, timing="OnCastSuccess", leadTimeMs=data.cast_ms(s) or rule["leadTimeMs"])
        for s in same:
            yield dict(rule, spell=s, timing="OnCastStart", leadTimeMs=0)
        # A cast that the log shows as an aura the caster gains
        for s in same:
            yield dict(rule, spell=s, timing="DuringBuff", anchor="TargetFacing" if anchor == "CasterFacing" else "Target",
                       durationType="encounter", durationMs=LONGEST_TIMED_MS, leadTimeMs=0, ignoreEarlyPullCasts=False)
            # A debuff on players is what the area left on them, not the cast
            yield dict(rule, spell=s, timing="DuringDebuff", onCaster=True,
                       anchor="TargetFacing" if anchor == "CasterFacing" else "Target",
                       durationType="encounter", durationMs=LONGEST_TIMED_MS, leadTimeMs=0, ignoreEarlyPullCasts=False)
        mark = named_mark(data, ability)
        if mark:
            yield on_mark(data, rule, mark)
        for s in same:
            if does_damage(data, s) and (moved := on_hit(rule, s)):
                yield moved
    elif timing in CAST_TIMINGS:
        # On the cast's target: the cast naming a player, else the mark the
        # player gets, else where it landed
        for s in same:
            yield dict(rule, spell=s, timing="OnCastSuccess")
        for s in same:
            yield dict(rule, spell=s, timing="DuringDebuff", durationType="encounter", durationMs=LONGEST_TIMED_MS,
                       leadTimeMs=0, ignoreEarlyPullCasts=False)
        for s in spells:
            yield dict(hit, spell=s)
    elif timing in DEBUFF_TIMINGS:
        if rule["shape"] in ("cone", "line") and timing == "DuringDebuff":
            for s in same:
                yield dict(rule, spell=s, timing="DuringBuff", anchor="TargetFacing")
        elif timing == "DuringDebuff":
            # A few marks on players are logged as buffs (2 of 71 auras in six
            # Worldcore kills, Constellating Arrow 1321001 one); only a log tells
            yield dict(rule, timing="DuringBuff", onPlayers=True)
        for s in same + [s for s in spells if s not in same]:
            yield dict(rule, spell=s)
        if timing in ("DuringDebuff", "Fixate", "Tether") and rule["shape"] == "circle":
            for s in spells:
                yield dict(hit, spell=s)
    elif timing in BUFF_TIMINGS:
        for s in same:
            yield dict(rule, spell=s, timing="DuringDebuff" if timing == "DuringBuff" else timing)
            yield dict(rule, spell=s)
    elif timing in ("OnDamageTaken", "OnDamage"):
        for s in spells:
            yield dict(rule, spell=s)
        for s in spells:
            yield dict(rule, spell=s, timing="OnDebuffApplied")


def describe_event(rule):
    return f"{rule['timing']} on {rule['spell']}"


def fit_rule(data, ability, sight, why):
    """Moves the ability's rule to the first stand-in the sight shows, and
    says so. Returns True when the rule now has something to wait for."""
    rule = ability.rule
    if rule is None or rule.get("untilSpellId") or rule_shows(rule, sight):
        return True
    for other in stand_ins(data, ability, rule):
        if other["spell"] == rule["spell"] and other["timing"] == rule["timing"] and \
                other["anchor"] == rule["anchor"]:
            continue
        if rule_shows(other, sight):
            # A circle takes the stand-in's own size when it has one
            own = [a.radius for a in effect_areas(data, other["spell"]) if a.shape == "circle" and not a.room_wide()]
            if own and other["shape"] == "circle":
                other = dict(other, dimensions=[own[0]] + list(other["dimensions"][1:]))
            ability.rule = other
            ability.twins = []
            ability.fitted = f"{describe_event(rule)} {why}; drawn from {data.name(other['spell'])} " \
                             f"{describe_event(other)}"
            return True
    return False


def fit_to_log(data, abilities, measured=None):
    """Data first: a rule on a spell the log never shows moves to one it does.
    Then, with a measurement, a rule whose event the pulls never showed moves
    to the stand-in they did show; one with none stays, noted as unseen."""
    data_sight = DataSight(data)
    for ability in abilities:
        if ability.rule is None or ability.rule.get("untilSpellId") or ability.placed:
            continue
        rule = ability.rule
        if rule["timing"] == "OnCastSuccess" and not data.cast_ms(rule["spell"]):
            # The instant spell is the hit; the same-named spell with the cast
            # is what the boss casts (Noxious Breath: 1222721 casts for 3 s and
            # triggers 1222724)
            root = description_root(data, rule["spell"])
            casts = [s for s in kin(data, ability) if data.name(s) == data.name(rule["spell"]) and
                     data.cast_ms(s) and data.logged(s) and
                     (description_root(data, s) == root or rule["spell"] in follow(data, s))]
            if casts:
                ability.rule = dict(rule, spell=casts[0], leadTimeMs=data.cast_ms(casts[0]))
                ability.twins = []
                ability.fitted = f"{describe_event(rule)} is the hit of an instant spell; drawn from the cast " \
                                 f"{data.name(casts[0])} {casts[0]}"
        rule = ability.rule
        if rule["timing"] == "OnCastSuccess" and rule["anchor"] in ("Caster", "CasterFacing") and \
                not data.cast_ms(rule["spell"]):
            # Still an instant spell: if it, or the same-named one its text
            # takes its numbers from, does the damage, there is no cast to see
            hits = [s for s in [rule["spell"]] + linked_spells(data.description(ability.spell))
                    if does_damage(data, s) and data.logged(s) and data.name(s) == data.name(ability.spell)]
            mark = named_mark(data, ability) if hits else 0
            moved = on_mark(data, rule, mark) if mark else on_hit(rule, hits[0]) if hits else None
            if moved:
                ability.rule = moved
                ability.twins = twin_spells(data, mark) if mark else []
                ability.fitted = f"{describe_event(rule)} is an instant hit, which logs no cast; drawn from " \
                                 f"{data.name(moved['spell'])} {describe_event(moved)}"
        rule = ability.rule
        area = ability.area
        effect = data.effects.get(area.spell, {}).get(area.index) if area is not None else None
        if rule["timing"] == "OnCastSuccess" and rule["anchor"] == "Target" and effect is not None and \
                effect.targets[0] in AT_TARGET_SPOT:
            # Aimed at a spot by the player, so the cast names no one: drawn
            # where it lands (Burn Corruption 267639, Hungering Pyre 1289855)
            hits = [s for s in kin(data, ability) if data.name(s) == data.name(rule["spell"]) and
                    data.logged(s) and does_damage(data, s)]
            if hits:
                ability.rule = dict(rule, spell=hits[0], timing="OnDamageTaken", leadTimeMs=0,
                                    durationType="timed", durationMs=DEFAULT_DURATION_MS, ignoreEarlyPullCasts=False)
                ability.twins = []
                ability.fitted = f"{describe_event(rule)} is aimed at a spot, the cast names no player; drawn " \
                                 f"where {data.name(hits[0])} {hits[0]} lands"
        rule = ability.rule
        if rule["timing"] in ("OnDamageTaken", "OnDamage") and not does_damage(data, rule["spell"]):
            # Waits for a hit from a spell that hits no one: Ravenous Feast's
            # 1290654 is a dummy, the hit is 1290662
            fit_rule(data, ability, data_sight, "deals no damage")
    for ability in abilities:
        rule = ability.rule
        if rule is not None and rule["timing"] == "OnDamageTaken" and not rule["leadTimeMs"] and \
                not rule.get("untilSpellId") and data.logged(rule["spell"]) and burns_on(data, rule["spell"]):
            # Every tick is a hit too, long after the player left the spot:
            # Cosmic Rip 1318409 landed 60 times in a kill and ticked 1257
            ability.rule = dict(rule, timing="OnDebuffApplied")
    for ability in abilities:
        if ability.rule is None or data.logged(ability.rule["spell"]):
            continue
        if not fit_rule(data, ability, data_sight, "is kept out of the log"):
            ability.fitted = f"{describe_event(ability.rule)} is kept out of the log, and no other spell of " \
                             f"the ability stands in for it"
    seen = (measured or {}).get("seen")
    if not seen or not (measured or {}).get("pulls"):
        return
    log_sight = LogSight(seen)
    pulled = measured_difficulties(measured)
    for ability in abilities:
        if ability.rule is None:
            continue
        surely = surely_on(data, ability.section_id)
        if pulled and surely is not None and not surely & pulled and not ability.rule.get("untilSpellId") and \
                not rule_shows(ability.rule, log_sight):
            ability.unseen = f"{describe_event(ability.rule)}: may not be on the difficulty the measured " \
                             f"pulls were on, left as it is"
            continue
        if not fit_rule(data, ability, log_sight, f"never showed in {measured['pulls']} measured pulls"):
            ability.unseen = f"{describe_event(ability.rule)}: no spell of the ability showed the event " \
                             f"in {measured['pulls']} measured pulls"


# --- Ahead of the hit -------------------------------------------------------------
#
# A rule on the hit only draws once the damage has landed. Two kinds of hit
# can be drawn before it:
#   - marked then hit: the boss marks a player with a short debuff and the
#     hit lands round them when it goes. Drawn on the mark while it lasts,
#     at the hit's size (Guillotine).
#   - a soak with a cast and no mark: the cast picks a spot and the hit lands
#     there when the cast ends. The log gives no position for the spot, only
#     for whoever the hit lands on, so the circle is drawn there, shown from
#     as long before the hit as the cast takes (Burn Corruption, Hungering Pyre).

def is_soak(data, ability, siblings=()):
    """The ability's hit is shared by whoever stands in it"""
    rule = ability.rule
    if rule.get("look") == "soak" or rule.get("colour") == "soak":
        return True
    text = ability_text(data, ability.spell, ability.section["body"], siblings) + "\n" + \
        data.description(rule["spell"])
    return bool(SPLIT_WORDS.search(text))


def is_mark(data, spell, logged=True):
    """A short debuff on players that does nothing but mark them"""
    lasts = data.duration_ms(spell)
    if not 0 < lasts <= MARK_LONGEST_MS or (logged and not data.logged(spell)) or \
            not is_debuff_on_players(data, spell):
        return False
    auras = [e for e in data.effects.get(spell, {}).values() if e.kind == EFFECT_AURA]
    return bool(auras) and all(e.aura in MARK_AURAS for e in auras) and not does_damage(data, spell)


def ticks_from_aura(data, ability, hit):
    """The hit ticks from a debuff on the player rather than landing once:
    Plague Froth's 1281925 hits round whoever holds 1281913 every second for
    8 s, after a 2 s mark (1281910) that the hit does not wait for"""
    for spell in kin(data, ability):
        if spell == hit or not is_debuff_on_players(data, spell):
            continue
        if any(e.kind == EFFECT_AURA and e.aura in (AURA_PERIODIC_DAMAGE, AURA_PERIODIC_TRIGGER, AURA_PERIODIC_DUMMY)
               for e in data.effects.get(spell, {}).values()) and hit in linked_spells(data.description(spell)):
            return True
    return False


def hit_mark(data, ability, hit):
    """The mark the hit lands round, or 0. The hit has to be the ability's
    own (its name, its description, or quoted by its text: Grim Guillotine
    quotes Guillotine's 1283594), and land once. The mark has to last through
    the cast, not be handed out by another cast, and either belong to the
    ability (handed out by its spells, sharing a description with it or the
    hit, or naming one of them in its text) or carry the ability's name:
    Barrel Through's mark 267494 borrows an old unrelated description and
    only says "Targeted by Barrel Through!"."""
    root = ability.spell
    text = ability_text(data, root, ability.section["body"])
    if data.name(hit) != data.name(root) and description_root(data, hit) != description_root(data, root) and \
            hit not in linked_spells(text):
        # Corrosive Spit's rule sits on the Caustic Deluge its line leaves
        return 0
    if ticks_from_aura(data, ability, hit):
        return 0
    cast = data.cast_ms(root)
    after_hit = set(follow(data, hit))
    handed_out = set(follow(data, root))
    families = {description_root(data, root), description_root(data, hit)}
    names = {data.name(root), data.name(hit)} - {""}
    best = None
    for spell in kin(data, ability):
        if spell in (root, hit) or spell in after_hit or not is_mark(data, spell) or data.duration_ms(spell) < cast:
            continue
        givers = triggered_by(data).get(spell, set())
        if givers and not givers & handed_out:
            # Tempest Winds' 1289755 comes from the other cast, 1289754
            continue
        own = data.description(spell)
        quoted = {int(x) for x in SPELL_TOKEN.findall(own) + SPELL_NAME_TOKEN.findall(own)}
        linked = spell in handed_out or description_root(data, spell) in families or bool(quoted & {root, hit})
        if not linked and data.name(spell) not in names:
            continue
        key = (not linked, abs(spell - root))
        if best is None or key < best[0]:
            best = (key, spell)
    return best[1] if best else 0


def soak_cast(data, ability, hit):
    """The cast the soak comes from, or 0: the ability's own spell or a
    same-named one, with a cast time, that is the hit or leads to it. A
    cast that only shares the description can come after the hit: Thunder
    and Lightning's 3.5 s peal 1288235 follows the dash that is the soak.
    The ability's own cast also counts when it leads to the area the rule
    was found from: Tempest Winds 1288864 lays the area trigger 1288873,
    which the server makes hit with 1311808."""
    root = ability.spell
    area = ability.area.spell if ability.area is not None else 0
    for spell in [root] + [s for s in kin(data, ability) if data.name(s) == data.name(hit)]:
        if not data.cast_ms(spell) or not data.logged(spell):
            continue
        reached = follow(data, spell)
        if spell == hit or hit in reached or (spell == root and area in reached):
            return spell
    return 0


def marks_on_the_way(data, ability, cast):
    """Marks between the cast and the area, kept out of the log, that the
    area waits for: Tempest Winds' 3 s cast hands out 1288874 for 5 s, and
    the area forms where it ends (8.0 s from the cast's start in the kills)"""
    area = ability.area
    if area is None or cast != ability.spell:
        return []
    path = area.path if area.path and area.path[-1] == area.spell else list(area.path) + [area.spell]
    return [s for s in path[1:] if s != area.spell and not data.logged(s) and is_mark(data, s, logged=False)]


def mark_verdict(stats):
    """What a log says of a marked-then-hit pair: True, False, or None when
    it saw too little (check_boss_rules_log.mark_matches made stats)"""
    if not stats:
        return None
    if stats["near"] >= MARK_CONFIRMED_MARKS:
        return stats["matched"] >= MARK_CONFIRMED_SHARE * stats["near"]
    # The hits come, but not when the marks go
    return False if stats["hits"] >= MARK_CONFIRMED_MARKS else None


def describe_rule(data, rule):
    lead = f", from {rule['leadTimeMs'] / 1000:g} s before" if rule["leadTimeMs"] else ""
    return f"{rule['timing']} on {data.name(rule['spell'])} {rule['spell']}{lead}"


def draw_ahead(data, abilities, siblings=(), measured=None):
    """Moves rules on a hit to what comes before it: the mark, else the
    soak's cast. With a measurement, a mark the kills do not bear out stays
    a rule on the hit, and a soak's lead is how long the kills took from
    the cast's start to the hit."""
    taken = {a.rule["spell"] for a in abilities if a.rule is not None}
    for ability in abilities:
        rule = ability.rule
        if rule is None or rule.get("untilSpellId") or rule["timing"] != "OnDamageTaken" or \
                rule["anchor"] != "Target" or rule["shape"] != "circle":
            continue
        hit = rule["spell"]
        soak = is_soak(data, ability, siblings)
        plain = {k: v for k, v in rule.items() if k != "colour"}
        mark = hit_mark(data, ability, hit)
        if mark and mark not in taken:
            # The mark's description can belong to the hit that really lands:
            # Grim Guillotine's mark 1299266 borrows 1299296, which is what
            # hits, while its text quotes Guillotine's 1283594 for the numbers
            own = description_root(data, mark)
            if own not in (mark, hit) and data.name(own) == data.name(mark) and data.logged(own) and \
                    does_damage(data, own):
                hit = own
                sizes = [a.radius for a in effect_areas(data, own) if a.shape == "circle" and not a.room_wide()]
                if sizes:
                    plain["dimensions"] = [sizes[0]] + list(plain["dimensions"][1:])
            stats = (measured or {}).get("marks", {}).get(f"{mark}:{hit}")
            seen = f"{stats['matched']} of {stats['near']} marks went within {MARK_HIT_MS} ms of a hit " \
                   f"({stats['marks'] - stats['near']} more had none near)" if stats else ""
            if mark_verdict(stats) is False:
                ability.ahead_note = f"{data.name(mark)} {mark} looks like a mark before {hit}, but in the " \
                                     f"measured pulls {seen or 'no mark showed'}"
            else:
                ability.hit_rule = rule
                ability.rule = dict(plain, spell=mark, timing="DuringDebuff", durationType="encounter",
                                    durationMs=LONGEST_TIMED_MS, leadTimeMs=0, ignoreEarlyPullCasts=False,
                                    look="soak" if soak else "spread")
                ability.marked = (mark, hit)
                ability.twins = []
                ability.ahead_note = "marked then hit; " + (
                    seen or ("unconfirmed: from the data alone" if not measured
                             else "unconfirmed: not seen in a measured pull"))
                taken.add(mark)
                continue
        if not soak:
            continue
        cast = soak_cast(data, ability, hit)
        lead = data.cast_ms(cast) if cast else 0
        how = "the cast time"
        waits = marks_on_the_way(data, ability, cast)
        if lead and waits:
            lead += sum(data.duration_ms(s) for s in waits)
            how = "the cast time and " + ", ".join(f"{data.name(s)} {s}'s {data.duration_ms(s) / 1000:g} s"
                                                    for s in waits)
        delays = (measured or {}).get("leads", {}).get(f"{cast}:{hit}", [])
        if cast and len(delays) >= MARK_CONFIRMED_MARKS:
            lead = int(statistics.median(delays))
            how = f"the median of {len(delays)} measured casts"
        ability.hit_rule = rule
        if lead > 0:
            ability.rule = dict(plain, look="soak", leadTimeMs=lead, durationType="timed", durationMs=lead)
            ability.soak_cast = (cast, hit)
            note = f"soak with no mark: shown from {data.name(cast)} {cast}'s start, " \
                   f"{lead / 1000:g} s before the hit ({how})"
        else:
            ability.rule = dict(plain, look="soak")
            note = "soak with no mark and no cast before the hit in the data: drawn when it lands"
        ability.ahead_note = f"{ability.ahead_note}; {note}" if ability.ahead_note else note
        ability.twins = []


# --- How much a pool costs ------------------------------------------------------

def is_pool(rule):
    return rule.get("look") == "pool" or rule.get("colour") == "pool"


def damage_points(data, spell):
    """The largest damage value of the spell or what it triggers"""
    found = [e.points for s in follow(data, spell, 1) for e in data.effects.get(s, {}).values()
             if e.points > 0 and (e.kind in (EFFECT_DAMAGE, EFFECT_LEECH) or
                                  (e.kind == EFFECT_AURA and e.aura == AURA_PERIODIC_DAMAGE))]
    return max(found) if found else 0.0


def weigh_by_data(data, abilities, ability):
    """A pool whose damage is small beside the boss's other abilities is left
    out; one with no damage of its own in the data is kept"""
    points = damage_points(data, ability.rule["spell"]) or damage_points(data, ability.spell)
    # One baseline for the boss: every ability's damage, this one's included
    others = [p for a in abilities if (p := damage_points(data, a.spell)) > 0]
    if not points or not others:
        ability.weighed = "no damage values to weigh it by, kept"
        return
    baseline = statistics.median(others)
    share = points / baseline
    ability.weighed = f"from the data: damage {points:g} against the boss's median {baseline:g} ({share:.2f})"
    ability.pool_spell = ability.rule["spell"]
    if share < MINOR_POINTS_SHARE:
        ability.skip_reason = f"pool that costs little: {ability.weighed} (under {MINOR_POINTS_SHARE:g})"
        ability.rule = None
        ability.area = None
        ability.twins = []
        ability.role = "pool"


def weigh_pools(abilities, measured, data=None):
    """Leave out pools whose damage does not matter, by what they did in the
    measured Mythic kills, else by the game data"""
    for ability in abilities:
        if ability.rule is None or not is_pool(ability.rule):
            continue
        shares = (measured or {}).get("stands", {}).get(str(ability.rule["spell"]))
        if not shares:
            if data is not None:
                weigh_by_data(data, abilities, ability)
                if measured and ability.rule is not None:
                    ability.weighed += "; not seen in the measured pulls"
            else:
                ability.weighed = "not seen in the measured pulls, kept"
            continue
        share = statistics.median(shares)
        ability.weighed = f"median stand {share * 100:.1f}% of health over {len(shares)} stands"
        ability.pool_spell = ability.rule["spell"]
        if share < SIGNIFICANT_SHARE:
            ability.skip_reason = f"pool that costs little: {ability.weighed} " \
                                  f"(under {SIGNIFICANT_SHARE * 100:.0f}%)"
            ability.rule = None
            ability.area = None
            ability.twins = []
            ability.role = "pool"


# --- Writing ------------------------------------------------------------------

def trigger_json(rule_id, ability, rule, spell_name):
    look = rule["look"]
    return {
        "id": rule_id,
        "category": "Spell",
        "spell_id": rule["spell"],
        "spell_name": spell_name,
        "creature_guid": "",
        "creature_name": ability.caster,
        "actorNameFilter": "",
        "trailIntervalMs": 1000,
        "castExtendMs": 0,
        "deathBehavior": "DisappearImmediately",
        "sourceFilter": "Any",
        "timing": rule["timing"],
        "anchor": rule["anchor"],
        "shape": rule["shape"],
        "color": colour(rule.get("colour") or look or "frontal"),
        "dimensions": [round(float(x), 3) for x in rule["dimensions"]],
        "pointCount": 6,
        "visualStyle": "solid",
        "stripeSpacing": 2.0,
        "rippleSpeed": 5.0,
        "rippleCount": 3.0,
        "enableEdgeFade": False,
        "enableGlow": False,
        "enableOutline": False,
        "enableGradient": False,
        "edgeFadeWidth": 0.15,
        "outlineWidth": 0.05,
        "glowIntensity": 1.0,
        "useSecondaryColor": False,
        "useInnerZoneColor": False,
        "secondaryColor": [0.5, 0.5, 0.5, 1.0],
        "innerZoneColor": [0.0, 1.0, 0.0, 0.5],
        "durationType": rule["durationType"],
        "durationMs": int(rule["durationMs"]),
        "leadTimeMs": int(rule["leadTimeMs"]),
        "ignoreEarlyPullCasts": rule["ignoreEarlyPullCasts"],
        "offsetX": 0.0,
        "offsetY": 0.0,
        "enabled": True,
        "motionType": "none",
        "rotationSpeed_degPerSec": 45.0,
        "motionEndOffsetX": 0.0,
        "motionEndOffsetY": 0.0,
        "motionTravelTime_ms": 3000,
        "projectileEndBehavior": "persist",
        "projectileEndMode": "manual",
        "projectileDistance": 40.0,
        "facingOffset_deg": rule.get("facing", 0.0),
        "returnToOrigin": False,
        "dropsPerSecond": 5.0,
        "dropRadius": 2.5,
        "dropLifetime_ms": 1000,
        "minStacks": 0,
        "maxStacks": 0,
        "stackColorCount": 0,
        "stackColors": [],
        "isNegation": False,
        "negatesSpellIds": [],
        **({"look": look} if look else {}),
        **({key: rule[key] for key in ("untilSpellId", "untilEvent", "untilMatch", "untilRadius")}
           if rule.get("untilSpellId") else {}),
        **rule.get("more", {}),
    }


def file_name(name):
    """AssetResolver::sanitizeFilename"""
    return "".join("_" if c in '/\\:*?"<>|' else c for c in name) + ".json"


MeasuredBy = namedtuple("MeasuredBy", "caster")

# Notes the game's data can't give, measured from logs, by the name of the fight.
# Ula'tek, 416 Mythic pulls, 3,735 hits: every set of Caustic Waves starts at two
# tails that come up at the platform's edge, and the tail's place and facing are in
# the log. A tail sends three waves about 20 degrees apart, 6 yd wide, 11.3 yd a
# second, 12 yd out when the cast ends. It turns them a few degrees each time and
# the log doesn't say how far, so this is an estimate, and marked as one: faint
# lanes a little wider than a wave while the tail winds up, then the waves.
WAVE_FAN = {"copies": 3, "copiesApart_deg": 20.0, "estimate": True}
MEASURED_NOTES = {
    "Ula'tek": [
        {"caster": "Gore Rattle", "look": "frontal", "spell": 1298570, "timing": "OnCastSuccess",
         "anchor": "CasterFacing", "shape": "cone", "dimensions": [95.0, 7.0, 0.3, 0.0], "durationType": "timed",
         "durationMs": 4900, "leadTimeMs": 2400, "ignoreEarlyPullCasts": False,
         "more": {**WAVE_FAN, "color": [*colour("frontal")[:3], 0.16]}},
        {"caster": "Gore Rattle", "look": "", "spell": 1298570, "timing": "OnCastSuccess",
         "anchor": "CasterFacing", "shape": "line", "dimensions": [2.0, 6.0, 0.5, 0.0], "durationType": "timed",
         "durationMs": 8420, "leadTimeMs": 930, "ignoreEarlyPullCasts": False,
         "more": {**WAVE_FAN, "color": [*colour("frontal")[:3], 0.6], "motionType": "projectile", "projectileEndMode": "in_facing",
                  "projectileEndBehavior": "disappear", "projectileDistance": 95.0, "motionTravelTime_ms": 8420}},
    ],
}


def write_rules(data, encounter, abilities, out_dir):
    name = log_name(data, encounter)
    triggers = []
    seen = set()
    for ability in abilities:
        if ability.rule is None:
            continue
        for spell in [ability.rule["spell"]] + ability.twins:
            rule = dict(ability.rule, spell=spell)
            # Two journal entries can lead to the same drawing: keep one
            same = (spell, rule["timing"], rule["anchor"], rule["shape"], tuple(rule["dimensions"]))
            if same in seen:
                continue
            seen.add(same)
            triggers.append(trigger_json(len(triggers) + 1, ability, rule, data.name(spell)))
    for rule in MEASURED_NOTES.get(name, []):
        ability = MeasuredBy(rule["caster"])
        triggers.append(trigger_json(len(triggers) + 1, ability, rule, data.name(rule["spell"])))
    doc = {"version": 1, "encounterName": name, "triggers": triggers}
    path = out_dir / file_name(name)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=4, ensure_ascii=False)
    return name, path, len(triggers)


def spell_kind(data, spell, tank=False):
    """What one spell does, for the app's list of abilities no rule draws:
    buff (an aura on its caster), debuff (an aura on players), script (its
    effects are left to a server script, so the log may show it as another
    spell), raid (reaches the whole room), tank, or target (hits whoever it
    is aimed at)"""
    effects = data.effects.get(spell, {}).values()
    if is_aura_on_caster(data, spell):
        return "buff"
    if is_debuff_on_players(data, spell):
        return "debuff"
    if all(e.kind in SCRIPT_EFFECTS for e in effects):
        return "script"
    if any(area.room_wide() for area in effect_areas(data, spell)):
        return "raid"
    return "tank" if tank else "target"


def linked_to(data, ability, siblings):
    """The spells an ability leads to that the log can show and that do
    something: the ones it triggers, the ones its text names, the debuff that
    carries its name, and the aura its pool puts on players. Another ability
    of the boss has a line of its own."""
    text = ability_text(data, ability.spell, ability.section["body"], siblings - {ability.spell})
    found = list(follow(data, ability.spell))
    for spell in linked_spells(text):
        found += follow(data, spell, MAX_TRIGGER_DEPTH - 1)
    found += [ability.mark or same_named_debuff(data, ability.spell)]
    found += pool_auras(data, ability.spell) + ability.twins
    if ability.rule is not None:
        found.append(ability.rule["spell"])
    kept = []
    for spell in found:
        if spell and spell != ability.spell and spell not in siblings and spell not in kept and \
                data.name(spell) and data.logged(spell) and spell_kind(data, spell) != "script":
            kept.append(spell)
    return kept


def spell_list(data, abilities):
    """Every spell of a boss's journal and what each leads to, for the app to
    list whether or not a rule draws it"""
    siblings = {a.spell for a in abilities}
    rows, seen = [], set()
    for ability in abilities:
        tank = "tank" in ability.flags
        row = {"spell": ability.spell, "caster": ability.caster, "kind": spell_kind(data, ability.spell, tank)}
        if ability.skip_reason == "hits the whole raid":
            row["raid"] = True
        if not data.logged(ability.spell):
            row["logged"] = False
        if ability.rule is not None and ability.rule["spell"] != ability.spell:
            row["drawnBy"] = ability.rule["spell"]
        rows.append(row)
        for spell in linked_to(data, ability, siblings):
            if spell in seen:
                continue
            seen.add(spell)
            rows.append({"spell": spell, "caster": ability.caster, "kind": spell_kind(data, spell, tank),
                         "of": ability.spell})
    return rows


def write_hints(data, built, version, out_dir):
    spells = {}
    for encounter, abilities in built.items():
        for ability in abilities:
            entry = {"encounter": data.encounters[encounter]["dungeon_encounter"], "role": ability.role,
                     "flags": ability.flags, "source": "journal"}
            area = ability.area
            if area is not None:
                entry.update(shape=area.shape, yards=round(area.radius, 2),
                             durationMs=int(ability.rule["durationMs"]) if ability.rule["durationType"] == "timed" else 0,
                             drawnBy=ability.rule["spell"])
                if area.shape == "cone":
                    entry["angle"] = round(area.angle, 1)
                if area.shape == "line":
                    entry["width"] = round(area.width, 2)
            spells[str(ability.spell)] = entry
    path = out_dir / f"boss_spell_hints_{version}.json"
    doc = {"version": version, "source": "journal",
           "roles": ["soak", "spread", "frontal", "pool", "beam", "tether", "drop", "touch", "dodge", "tank", "raid",
                     "buff", "unknown"],
           "spells": spells,
           "abilities": {str(data.encounters[encounter]["dungeon_encounter"]): spell_list(data, abilities)
                         for encounter, abilities in built.items()}}
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
    return path, len(spells)


def write_skipped(data, built, out_dir):
    lines = ["# Abilities left out of the rules", "",
             "Each boss's journal abilities that did not become a map rule, and why. The app",
             "lists them all, unticked, in Map notes > Automatic.", ""]
    totals = defaultdict(int)
    for encounter, abilities in built.items():
        skipped = [a for a in abilities if a.rule is None]
        if not skipped:
            continue
        e = data.encounters[encounter]
        lines += [f"## {e['name']} ({data.instance_names.get(e['instance'], e['instance'])})", "",
                  "| Spell | Name | Flags | Reason |", "|---|---|---|---|"]
        for a in skipped:
            totals[a.skip_reason] += 1
            lines.append(f"| {a.spell} | {data.name(a.spell)} | {', '.join(a.flags)} | {a.skip_reason} |")
        lines.append("")
    lines += ["## Totals", ""] + [f"- {reason}: {count}" for reason, count in sorted(totals.items())]
    # What the logs decided
    weighed = [(e, a) for e, abilities in built.items() for a in abilities if a.weighed]
    drops = [(e, a) for e, abilities in built.items() for a in abilities if a.drop_note]
    if weighed:
        lines += ["", f"## Pools weighed (kept from {SIGNIFICANT_SHARE * 100:.0f}% of health a stand)", "",
                  "| Boss | Spell | Name | Measured | Kept |", "|---|---|---|---|---|"]
        for e, a in weighed:
            spell = a.rule["spell"] if a.rule else a.pool_spell
            lines.append(f"| {data.encounters[e]['name']} | {spell} | {data.name(spell)} | {a.weighed} | "
                         f"{'yes' if a.rule else 'no'} |")
    if drops:
        lines += ["", "## Drop then touch", "", "| Boss | Ability | Rule | What the kills showed |", "|---|---|---|---|"]
        for e, a in drops:
            lines.append(f"| {data.encounters[e]['name']} | {a.spell} {data.name(a.spell)} | "
                         f"{'yes' if a.drop else 'no'} | {a.drop_note} |")
    moved = [(e, a) for e, abilities in built.items() for a in abilities if a.fitted or a.unseen]
    if moved:
        lines += ["", "## Rules moved to what the log shows", "",
                  "| Boss | Ability | Moved | Not seen |", "|---|---|---|---|"]
        for e, a in moved:
            lines.append(f"| {data.encounters[e]['name']} | {a.spell} {data.name(a.spell)} | {a.fitted or '-'} | "
                         f"{a.unseen or '-'} |")
    ahead = [(e, a) for e, abilities in built.items() for a in abilities if a.ahead_note]
    if ahead:
        lines += ["", "## Hits drawn ahead (marked then hit, soaks)", "",
                  "| Boss | Ability | Was | Now | How |", "|---|---|---|---|---|"]
        for e, a in ahead:
            was = describe_rule(data, a.hit_rule) if a.hit_rule else "-"
            now = describe_rule(data, a.rule) if a.rule else "left out"
            lines.append(f"| {data.encounters[e]['name']} | {a.spell} {data.name(a.spell)} | {was} | {now} | "
                         f"{a.ahead_note} |")
    path = out_dir / "skipped.md"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    return path


# --- Season -------------------------------------------------------------------

def season_instances():
    sys.path.insert(0, str(REPO / "tools" / "icon-culler"))
    from config import TARGET_INSTANCES
    return set(TARGET_INSTANCES)


# In the new patch's data, but fought in the season before it
EARLIER_BOSSES = {3513}  # Kith'ix


def write_season(data, db2_dir, encounters, version, out_dir):
    """The season's raid bosses and dungeons, with the names and ids logs give
    them, for the home page's "This season". WarcraftLogs lists a season only once it opens
    its zones, which can be after the patch. None for an export without the
    season tables: nothing else tells a raid from a dungeon."""
    if any(find_export(db2_dir, name) is None for name in SEASON_COLUMNS):
        return None
    maps, by_map, every_dungeon = keystone_maps(season_tables(db2_dir))
    played = {data.encounters[e]["instance"] for e in encounters}
    raids = played - every_dungeon
    doc = {"version": version,
           "dungeons": [{"name": data.instance_names[i],
                         "challengeModes": sorted(c for c, m in maps.items() if by_map.get(m) == i)}
                        for i in sorted(played - raids, key=data.instance_names.get)],
           "raidBosses": [{"id": data.encounters[e]["dungeon_encounter"], "name": log_name(data, e)}
                          for e in encounters if data.encounters[e]["instance"] in raids
                          and data.encounters[e]["dungeon_encounter"] not in EARLIER_BOSSES]}
    path = out_dir / "season_encounters.json"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=4, ensure_ascii=False)
        f.write("\n")
    return doc


def season_tables(db2_dir):
    tables = {}
    for name, columns in SEASON_COLUMNS.items():
        path, col = open_export(db2_dir, name, columns)
        tables[name] = [(i, t, col) for i, t in records(path)]
    return tables


def keystone_maps(tables):
    """(challenge mode -> map, map -> instance, the instances that ever had keys)"""
    # A challenge mode's row ends in its map, an instance's holds it 7th from the end
    maps = {i: to_int(t.rsplit(",", 1)[1]) for i, t, _ in tables["mapchallengemode"]}
    by_map = {to_int(from_end(t, 8)[0]): i for i, t, _ in tables["journalinstance"]}
    return maps, by_map, {by_map.get(m) for m in maps.values()}


def check_season(db2_dir, instances):
    """(what is wrong with the season list, the expansion's raids to look
    over). Its dungeons have to be those of the game's newest Mythic+ season;
    nothing in the tables says which raids a season has. ([], []) for an export
    without the season tables."""
    if any(find_export(db2_dir, name) is None for name in SEASON_COLUMNS):
        return [], []
    tables = season_tables(db2_dir)
    maps, by_map, every_dungeon = keystone_maps(tables)
    names = {i: t.split(",", 1)[0] for i, t, _ in tables["journalinstance"]}
    tracked = defaultdict(set)
    for _, t, col in tables["mythicplusseasontrackedmap"]:
        f = t.split(",")
        tracked[to_int(f[col["season"]])].add(by_map.get(maps.get(to_int(f[col["challenge"]]))))
    dungeons = tracked[max(tracked)] - {None}
    wrong = [f"Not in the season list: {names[i]} ({i})" for i in sorted(dungeons - instances)]
    wrong += [f"In the season list but not this season's: {names.get(i, '?')} ({i})"
              for i in sorted((instances & every_dungeon) - dungeons)]
    tiers = defaultdict(set)
    for _, t, col in tables["journaltierxinstance"]:
        f = t.split(",")
        tiers[to_int(f[col["tier"]])].add(to_int(f[col["instance"]]))
    raids = tiers[max(tiers)] - every_dungeon
    return wrong, [f"  raid {'in ' if i in instances else 'NOT in'} the list: {names[i]} ({i})"
                   for i in sorted(raids) if i in names]


def pick_encounters(data, instances, extra):
    chosen = [i for i, e in data.encounters.items() if e["instance"] in instances]
    by_name = {e["name"].lower(): i for i, e in data.encounters.items()}
    by_name.update({data.log_names.get(e["dungeon_encounter"], "").lower(): i for i, e in data.encounters.items()})
    for item in extra:
        item = item.strip()
        if not item:
            continue
        encounter = int(item) if item.isdigit() else by_name.get(item.lower())
        if encounter is None or encounter not in data.encounters:
            raise SystemExit(f"No journal encounter called {item}")
        if encounter not in chosen:
            chosen.append(encounter)
    return sorted(chosen, key=lambda i: (data.encounters[i]["instance"], data.encounters[i]["order"]))


def build(db2_dir, instances, extra=(), restrictions=True, difficulty=None, measured=None):
    """measured: encounter name -> what check_boss_rules_log.py --measure-out
    wrote of it; None builds from the game data alone"""
    data = GameData(db2_dir, restrictions, difficulty)
    encounters = pick_encounters(data, instances, extra)
    built = {}
    for encounter in encounters:
        mine = measured.get(log_name(data, encounter)) if measured is not None else None
        built[encounter] = build_encounter(data, encounter, mine)
        # Damage on another difficulty says nothing of what a pool costs on this one
        pulled = measured_difficulties(mine)
        weighed = mine if not pulled or pulled & data.encounter_difficulties(encounter) else None
        weigh_pools(built[encounter], weighed, data)
    return data, built


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("db2_dir", nargs="?", help="DB2 text exports (default: AWOWLAB_DB2_DIR, else rawdb2/<version>)")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    parser.add_argument("--out", required=True, help="folder for the rule files, hints and skipped.md")
    parser.add_argument("--instances", help="journal instance ids (default: the season pool in icon-culler/config.py); "
                                            "none for only the --encounters bosses")
    parser.add_argument("--encounters", default="", help="extra bosses, by journal encounter id or name")
    parser.add_argument("--difficulty", type=int, default=None,
                        help="difficulty id the rules are for (default Mythic: 16 for raids, 23 and 8 for "
                             "dungeons): journal sections not shown on it are left out, and its own spell rows "
                             "are read first")
    parser.add_argument("--measured", help="what Mythic kills showed, from check_boss_rules_log.py --measure-out: "
                                           "pools that cost too little and drop-then-touch pairs the kills do not "
                                           "bear out are left out")
    parser.add_argument("--no-restrictions", action="store_true",
                        help="leave out spelltargetrestrictions (cone angles and line widths fall back to defaults)")
    args = parser.parse_args()

    db2_dir = resolve_db2_dir(args.db2_dir, args.version)
    if args.instances == "none":
        instances = set()
    elif args.instances:
        instances = {int(x) for x in args.instances.split(",")}
    else:
        instances = season_instances()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    measured = json.loads(Path(args.measured).read_text(encoding="utf-8")) if args.measured else None
    data, built = build(db2_dir, instances, args.encounters.split(","), not args.no_restrictions,
                        args.difficulty, measured)
    total_rules = 0
    for encounter, abilities in built.items():
        name, path, count = write_rules(data, encounter, abilities, out_dir)
        total_rules += count
        print(f"  {name:<36} {count:>3} rules from {len(abilities)} abilities")
    hints, hint_count = write_hints(data, built, args.version, out_dir)
    record_build(hints, db2_dir)
    write_skipped(data, built, out_dir)
    season = write_season(data, db2_dir, pick_encounters(data, instances, ()), args.version, out_dir)
    print(f"Wrote {total_rules} rules for {len(built)} bosses to {out_dir}")
    print(f"  {hint_count} journal spells in {hints.name}")
    if season:
        print(f"  {len(season['raidBosses'])} raid bosses and {len(season['dungeons'])} dungeons in season_encounters.json")


if __name__ == "__main__":
    main()
