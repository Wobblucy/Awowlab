#!/usr/bin/env python3
"""
What the game's own tables say about each enemy spell, for the replay's Advanced details.

    python build_spell_facts.py --build 12.2.0.71601

Writes AwowLab/data/enemy_spell_facts.json: every spell of every
boss_spell_hints_<version>.json, the spells those set off, and the ids in
enemy_spells.txt. Numbers and flags only, no game text or art.

The rules for interrupts, dispels, dodging, reflecting, immunities, areas and
pets were checked against 16 GB of combat logs (774,659 hits by 1,387 enemy
spells), and these against 39 GB:
  block          only hits on players who can block count. 37 of 69 melee and ranged
                 spells were blocked; none of 2,700 hits with a flag against it, and
                 no tick of any spell
  recastsAtOnce  half the interrupted casts came again within 0.5 s, all within 2.5
                 (578); other spells take 6 s (6,322)
  reflectProtects  logged as DEFLECT, never as REFLECT
What holds for every spell, such as that absorbs work, is left out. The rest are
flags a log can't show; their meaning was checked against the names Wowhead and
SpellWork give them, on spells that carry them. A difficulty is listed where its
rows give something else.

"aims" says who an ability of the Encounter Preview is for, see spell_facts.aims. It was
compared with 14 raid pulls of 12.2, which have a third of the abilities it knows: 113 of 115
hits it calls the tank's were on a tank, what it calls everyone hit the raid, and limits
on players held for each cast.

spell_flags.csv names every flag of SpellMisc.Attributes known so far and says
which are used here. A flag on these spells that isn't in it is printed.
"""
import argparse
import csv
import json
from pathlib import Path

import game_files
import spell_facts
from spell_facts import CONTROL, DISPELS, ON_UNIT, SELF
from build_preview import encounter_links, encounter_spells
from trace_spell_visual import for_difficulty, related_spells

HERE = Path(__file__).resolve().parent
DATA = HERE.parent.parent / "AwowLab/data"
TABLES = ("SpellMisc", "SpellCategories", "SpellInterrupts", "SpellAuraOptions", "SpellTargetRestrictions",
          "SpellEffect", "SpellCastTimes", "SpellRange", "SpellRadius", "SpellDuration", "Spell", "JournalEncounter",
          "JournalEncounterSection")
OWN_ROWS = TABLES[:6]                                  # those with rows per difficulty
DIFFICULTIES = (17, 14, 15, 16, 1, 2, 23, 8)           # by the ids the combat log uses; 0 is every other
DUNGEON_FALLBACK = {8: 23, 23: 2, 2: 1, 1: 0}

DISPEL = {**DISPELS, 9: "enrage", 11: "bleed"}
# SpellEffect.ImplicitTarget: everybody in a place, not one unit. The log calls these hits "AOE"
AREA = {7, 8, 15, 16, 18, 20, 22, 24, 28, 30, 31, 33, 34, 53, 54, 56, 59, 60, 104, 110, 129, 130, 133, 134, 135}
# On whoever it hits; the preview's own list first
AURAS = {**spell_facts.AURAS, 5: "disorients", 25: "pacifies", 60: "pacifies", 67: "disarms", 254: "disarms",
         278: "disarms", 300: "shares damage"}
EFFECTS = {**spell_facts.EFFECTS, 68: "interrupts"}
CASTER_EFFECTS = {28: "summons", 96: "charges", 149: "charges"}
FRIENDS = spell_facts.FRIENDS | {5, 20, 57, 59}         # its pet, party, raid, and allies in a cone
# Percent more or less, by SpellEffect.EffectAura, for players and for enemies
PERCENT = {87: ("playerTakenPct", "enemyTakenPct"), 79: ("playerDealtPct", "enemyDealtPct"), 118: ("playerHealedPct", None),
           136: ("playerHealingPct", None), 193: ("playerHastePct", "enemyHastePct"), 133: ("playerHealthPct", None),
           33: ("slowPct", None)}
UNINTERRUPTIBLE = 26                                    # SpellMechanic: interrupted
DAMAGE = {2, 165, 9, 17, 31, 58, 121}                       # with the weapon ones, and what leeches
DAMAGE_AURAS = {3, 53, 89, 226}                         # over time
TRIGGERS = {64, 142, 151, 32, 101, 148}                 # effects that cast another spell
TRIGGER_AURAS = {23, 42, 227, 231}
# SpellMisc.Attributes: word, bit. Said of whatever hurts or marks a player
ON_PLAYERS = (("ignoresImmunity", 0, 0x20000000), ("playersOnly", 3, 0x100), ("ignoresSight", 2, 0x4),
              ("ignoresFeign", 10, 0x4000000), ("ignoresCasterDebuffs", 6, 0x20000000),
              ("ignoresReductions", 4, 0x100), ("ignoresAbsorbs", 11, 0x80000))
# Said of the debuff or buff itself
ON_AURAS = (("staysThroughDeath", 3, 0x100000), ("private", 14, 0x100000), ("cannotSteal", 4, 0x40),
            ("immunityRemoves", 1, 0x8000), ("immunityRemoves", 12, 0x1000), ("separateStacks", 15, 0x400))
# Said of a debuff on players
ON_DEBUFFS = (("noIcon", 1, 0x10000000), ("noIcon", 0, 0x80), ("bossAura", 8, 0x40000000))


def bit(misc, word, mask):
    return bool(int(misc[f"Attributes_{word}"]) & mask)


def rows(game, table, spell, difficulty):
    found = game.rows(table, "SpellID", {spell})
    if difficulty in DUNGEON_FALLBACK:                  # the raid's order is for_difficulty's own
        chain, d = [], difficulty
        while d:
            chain.append(d)
            d = DUNGEON_FALLBACK[d]
        chain.append(0)
        best = {}
        for r in found:
            d, k = int(r["DifficultyID"]), r.get("EffectIndex")
            if d in chain and (k not in best or chain.index(d) < chain.index(int(best[k][0]["DifficultyID"]))):
                best[k] = [r]
            elif d in chain and d == int(best[k][0]["DifficultyID"]):
                best[k].append(r)
        return [r for rs in best.values() for r in rs]
    return for_difficulty(found, difficulty)


def number(x):
    x = round(float(x), 1)
    return int(x) if x == int(x) else x


def looked_up(game, table, key, column):
    row = game.by_id(table, {int(key)}).get(int(key)) if int(key) else None
    return float(row[column]) if row else 0


def facts(game, spell, difficulty):
    """What the tables say, by the names the app reads; nothing where they say nothing."""
    misc = rows(game, "SpellMisc", spell, difficulty)
    if not misc:
        return {}
    misc = misc[0]
    effects = rows(game, "SpellEffect", spell, difficulty)
    category = next(iter(rows(game, "SpellCategories", spell, difficulty)), None)
    stops = next(iter(rows(game, "SpellInterrupts", spell, difficulty)), None)
    aura = next(iter(rows(game, "SpellAuraOptions", spell, difficulty)), None)
    limits = next(iter(rows(game, "SpellTargetRestrictions", spell, difficulty)), None)
    defense = int(category["DefenseType"]) if category else 0
    out, flags, does = {}, [], set()

    targets_of = [{int(e["ImplicitTarget_0"]), int(e["ImplicitTarget_1"])} - {0} for e in effects]
    on_self = [bool(t & SELF) for t in targets_of]
    # The "allies" of some casts are the players it hits: a harmful aura says so
    harmful = bit(misc, 0, 0x4000000)
    on_friends = [bool(t & FRIENDS) and not harmful for t in targets_of]
    damages = any((int(e["Effect"]) in DAMAGE or (int(e["Effect"]) in ON_UNIT and int(e["EffectAura"]) in DAMAGE_AURAS))
                  and not me and not friend for e, me, friend in zip(effects, on_self, on_friends))
    puts_aura = [int(e["Effect"]) in ON_UNIT for e in effects]
    aura_on_players = any(a and not me and not friend for a, me, friend in zip(puts_aura, on_self, on_friends))
    direct = damages and any(int(e["Effect"]) in DAMAGE and not me and not friend
                             for e, me, friend in zip(effects, on_self, on_friends))
    aura_on_enemies = any(a and (me or friend) for a, me, friend in zip(puts_aura, on_self, on_friends))

    out["school"] = int(misc["SchoolMask"])
    cast = looked_up(game, "SpellCastTimes", misc["CastingTimeIndex"], "Base")
    if 0 < cast < 60000:
        out["castMs"] = int(cast)
    channel = bit(misc, 1, 0x4) or bit(misc, 1, 0x40)
    if channel:
        flags.append("channel")
    if category and int(category["PreventionType"]) & 1 and \
            (not stops or int(stops["InterruptFlags"]) & 8 or (channel and int(stops["ChannelInterruptFlags_0"]) & 0x8)):
        flags.append("interruptible")
        if bit(misc, 9, 0x40000):
            flags.append("recastsAtOnce")
    elif channel and bit(misc, 11, 0x40):
        flags.append("unbreakableChannel")
    if (cast or channel) and bit(misc, 11, 0x1):
        flags.append("casterLocked")
    dispel = DISPEL.get(int(category["DispelType"])) if category else None
    if dispel and any(puts_aura):
        out["dispel"] = dispel
        # On an enemy it is purged or soothed, on a player dispelled
        if aura_on_enemies and not aura_on_players:
            flags.append("onEnemies")
    if damages or aura_on_players:
        if defense == 1 and not bit(misc, 1, 0x80):
            flags.append("reflectProtects" if bit(misc, 7, 0x20000000) else "reflectable")
        if defense in (2, 3) and not bit(misc, 0, 0x200000):
            if not bit(misc, 7, 0x800000):
                flags.append("dodge")
            if defense == 2 and not bit(misc, 7, 0x1000000):
                flags.append("parry")
            if direct and not bit(misc, 8, 0x1):
                flags.append("block")
        if direct and bit(misc, 3, 0x2000000):
            flags.append("countsAsTick")
        # Some carry this and "ignores line of sight" as well: then neither is sure
        if bit(misc, 5, 0x2000000 | 0x4000000) and not bit(misc, 2, 0x4):
            flags.append("needsSight")
        if aura_on_players:
            flags += [name for name, word, mask in ON_DEBUFFS if bit(misc, word, mask)]
        flags += [name for name, word, mask in ON_PLAYERS if bit(misc, word, mask)]
    if damages and (bit(misc, 5, 0x8000) or any(t & AREA for t in targets_of)):
        flags.append("area")
    if any(puts_aura):
        flags += [name for name, word, mask in ON_AURAS if bit(misc, word, mask)]
        if dispel and bit(misc, 1, 0x40000000):
            flags.append("dispelsAllStacks")
    if bit(misc, 0, 0x100):
        flags.append("notLogged")

    for e, me, friend, targets in zip(effects, on_self, on_friends, targets_of):
        effect, what, value = int(e["Effect"]), int(e["EffectAura"]), float(e["EffectBasePointsF"])
        puts = effect in ON_UNIT
        period = int(e["EffectAuraPeriod"])
        if puts and period > 0 and not me and not friend and what in DAMAGE_AURAS | TRIGGER_AURAS | {4}:
            out["tickMs"] = min(out.get("tickMs", period), period)
            if bit(misc, 5, 0x200) and "ticksAtOnce" not in flags:
                flags.append("ticksAtOnce")
        if puts and what in PERCENT and value and abs(value) < 1000:
            name = PERCENT[what][1 if me or friend else 0]
            if name:
                # A slow is stored as 50 or -50; the game describes both the same way
                out[name] = number(-abs(value) if what == 33 else value)
        if effect in CASTER_EFFECTS:
            does.add(CASTER_EFFECTS[effect])
        if effect == 165 and value > 0 and not me and not friend:
            out["maxHealthPct"] = number(value)
        if puts and what == 89 and value > 0 and not me and not friend:
            out["maxHealthTickPct"] = number(value)
        if (me or friend) and puts:
            if what in (39, 40) and int(e["EffectMiscValue_0"]) & 127 == 127 and value >= 0:
                flags.append("casterImmune")
            if what == 77 and int(e["EffectMiscValue_0"]) == UNINTERRUPTIBLE:
                flags.append("casterUninterruptible")
        if me and effect == 136 and value > 0:
            out["selfHealPct"] = number(value)
        if me:
            if puts and what == 69 and value > 0:
                does.add("shields caster")
            continue
        if friend or not targets:
            continue
        if effect in EFFECTS:
            does.add(EFFECTS[effect])
        elif puts and what in AURAS:
            does.add(AURAS[what])
    if "mind control" in does:
        does -= CONTROL
    if does:
        out["does"] = sorted(does)

    reach = max((looked_up(game, "SpellRadius", e[k], "Radius") for e in effects
                 for k in ("EffectRadiusIndex_0", "EffectRadiusIndex_1")), default=0)
    if 0 < reach < 100:                                 # more is "the whole room"
        out["radius"] = number(reach)
    if limits:
        for name, column, most in (("cone", "ConeDegrees", 360), ("width", "Width", 100), ("targets", "MaxTargets", 40)):
            if 0 < float(limits[column]) < most:
                out[name] = number(limits[column])
    far = looked_up(game, "SpellRange", misc["RangeIndex"], "RangeMax_0")
    if 0 < far <= 100:
        out["range"] = number(far)
    speed = float(misc["Speed"])
    if speed > 0 and bit(misc, 9, 0x10):                # the "speed" is how long it takes, in seconds
        if speed < 60:
            out["delayMs"] = int(round(speed * 1000))
    elif 1 <= speed < 200:
        out["speed"] = number(speed)
    lasts = looked_up(game, "SpellDuration", misc["DurationIndex"], "Duration")
    if 0 < lasts < 3600000 and (any(puts_aura) or channel):
        out["durationMs"] = int(lasts)
    jumps = max((int(e["EffectChainTargets"]) for e in effects), default=0)
    if 1 < jumps <= 40:
        out["jumps"] = jumps
    if aura and any(puts_aura) and 1 < int(aura["CumulativeAura"]) < 1000:
        out["stacks"] = int(aura["CumulativeAura"])
    if flags:
        out["flags"] = list(dict.fromkeys(flags))
    return out


def sets_off(game, spell):
    found = []
    for e in game.rows("SpellEffect", "SpellID", {spell}):
        child = int(e["EffectTriggerSpell"])
        if child and child != spell and child not in found and \
                (int(e["Effect"]) in TRIGGERS or int(e["EffectAura"]) in TRIGGER_AURAS):
            found.append(child)
    return found


def previewed(game):
    """{ability: who it is for} for the encounters that have a preview."""
    logged = {int(p.stem) for p in (DATA / "encounter_previews").glob("*.awrc")}
    found = {}
    for row in game.rows("JournalEncounter"):
        if int(row["DungeonEncounterID"]) not in logged:
            continue
        encounter = int(row["ID"])
        hints = next(p for p in sorted(DATA.glob("boss_spell_hints_*.json"), reverse=True)
                     if row["DungeonEncounterID"] in json.loads(p.read_text(encoding="utf-8"))["abilities"])
        said = json.loads(hints.read_text(encoding="utf-8"))["spells"]
        links, _ = encounter_links(game, encounter, hints)
        abilities = encounter_spells(game, encounter)
        for spell in abilities:
            text = (game.by_id("Spell", {spell}).get(spell) or {}).get("Description_lang", "")
            # An ability of its own has its own line
            tied = {i: via for i, (_, via) in related_spells(game, spell, links.get(spell, {})).items()
                    if i == spell or i not in abilities}
            found[spell] = spell_facts.aims(game, tied, for_difficulty, DIFFICULTIES[:4],
                                            "tank" in said.get(str(spell), {}).get("flags", []), text)
    return found


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    game_files.add_arguments(ap)
    ap.add_argument("--out", type=Path, default=DATA / "enemy_spell_facts.json")
    args = ap.parse_args()
    game = game_files.from_arguments(args)
    game.fetch_tables(TABLES)

    marks, leads, wanted = {}, {}, set()
    for path in sorted(DATA.glob("boss_spell_hints_*.json")):
        hints = json.loads(path.read_text(encoding="utf-8"))
        for spell, hint in hints["spells"].items():
            wanted.add(int(spell))
            marks[int(spell)] = [m for m in hint["flags"] if m in
                                 ("deadly", "important", "tank", "healer", "damage", "heroic", "mythic", "interruptible")]
        for abilities in hints["abilities"].values():
            for a in abilities:
                wanted.add(a["spell"])
                if a.get("of") and a["of"] != a["spell"]:
                    leads.setdefault(a["of"], []).append(a["spell"])
    guide = set(wanted)
    wanted |= {int(x) for x in (HERE / "enemy_spells.txt").read_text().split("\n") if x.strip().isdigit()}
    front = set(wanted)
    for _ in range(2):                                  # a cast sets off a spell that puts on the debuff
        front = {c for s in front for c in sets_off(game, s)} - wanted
        wanted |= front

    spells, gone, who = {}, 0, previewed(game)
    for spell in sorted(wanted):
        base = facts(game, spell, 0)
        if not base:
            gone += 1
            continue
        entry = dict(base)
        said = [m for m in marks.get(spell, []) if m != "interruptible" or "interruptible" not in base.get("flags", [])]
        if said:
            entry["marks"] = said
        if who.get(spell):
            entry["aims"] = who[spell]
        then = list(dict.fromkeys(leads.get(spell, []) + sets_off(game, spell)))
        if then:
            entry["then"] = then
        own = {int(r["DifficultyID"]) for t in OWN_ROWS for r in game.rows(t, "SpellID", {spell})} - {0}
        if own:
            at = {}
            for d in DIFFICULTIES:
                other = facts(game, spell, d)
                if other != base:
                    at[str(d)] = other
            if at:
                entry["at"] = at
        spells[str(spell)] = entry
    lines = ",\n".join(f'  "{k}": {json.dumps(v, separators=(",", ":"))}' for k, v in spells.items())
    known = {row["flag"] for row in csv.DictReader((HERE / "spell_flags.csv").open(encoding="utf-8"))}
    unseen = {}
    for r in game.rows("SpellMisc", "SpellID", {int(s) for s in spells}):
        for word in range(sum(k.startswith("Attributes_") for k in r)):
            value = int(r[f"Attributes_{word}"])
            for flag in (f"{word}:{1 << b:x}" for b in range(32) if value >> b & 1):
                if flag not in known:
                    unseen.setdefault(flag, set()).add(int(r["SpellID"]))
    for flag, on in sorted(unseen.items()):
        print(f"flag {flag} isn't in spell_flags.csv: {len(on)} spells, such as {sorted(on)[:4]}")
    args.out.write_text(f'{{\n "build": "{args.build}",\n "spells": {{\n{lines}\n }}\n}}\n', encoding="utf-8", newline="\n")
    print(f"who it is for is known of {sum('aims' in s for s in spells.values())} of {len(who)} previewed abilities")
    print(f"{len(spells)} spells ({len(guide)} from the guide, {gone} not in this build), "
          f"{args.out.stat().st_size / 1024:.0f} KB -> {args.out}")


if __name__ == "__main__":
    main()
