"""What the boss guide says around the spells: which phase and creature an ability
belongs to, who has to deal with it, on which difficulties, and how hard it hits.

Damage follows the game's own scaling and was checked against a logged 12.2 Vixilath
kill on Normal, where Heat Vent, Destabilize and Realmbreaker Round match to the point:

  hit = ExpectedStat.CreatureSpellDamage (level, expansion)
        * ExpectedStatMod.CreatureSpellDamageMod of every mod on the difficulty's tuning
        * SpellEffect.EffectBasePointsF / 100

It is the hit before armour, defensives and other reductions, and before a shared
hit is split. The other raid difficulties use the same tables but were not checked.

Absorbs, of healing and of damage, grow with the players' health instead of the difficulty's
own damage: PlayerHealthMod in place of CreatureSpellDamageMod. That matches logged pulls to
the point: Wrack and Dreadmarch on normal, heroic and mythic, Veil of Twilight on mythic.
"""
DIFFICULTIES = (17, 14, 15, 16)    # raid finder, normal, heroic, mythic: the pack's bit order
GROUP_SIZE = 3                     # a spell heading its own section has at least this many below it


class Tuning:
    """What a 100% creature spell hits for and absorbs, per difficulty, in one encounter."""

    def __init__(self, game, dungeon_encounter):
        self.full_hit, self.full_absorb = {}, {}
        row = game.by_id("DungeonEncounter", {dungeon_encounter}).get(dungeon_encounter)
        for d in game.rows("MapDifficulty", "MapID", {int(row["MapID"])}) if row else []:
            tuning = int(d["ContentTuningID"])
            content = game.by_id("ContentTuning", {tuning}).get(tuning)
            if not content:
                continue
            stats = {int(r["ExpansionID"]): r for r in game.rows("ExpectedStat", "Lvl", {int(content["MaxLevelSquish"])})}
            stat = stats.get(int(content["ExpansionID"])) or stats.get(-2)   # -2: any expansion
            if not stat:
                continue
            hit = absorb = float(stat["CreatureSpellDamage"])
            mods = {int(r["ExpectedStatModID"]) for r in game.rows("ContentTuningXExpected", "ContentTuningID", {tuning})}
            for m in game.by_id("ExpectedStatMod", mods).values():
                hit *= float(m["CreatureSpellDamageMod"])
                absorb *= float(m["PlayerHealthMod"])
            self.full_hit[int(d["DifficultyID"])] = hit
            self.full_absorb[int(d["DifficultyID"])] = absorb

    def amount(self, effect, difficulty):
        """An amount, or None for an effect this scaling doesn't cover."""
        on_unit = int(effect["Effect"]) in (6, 35, 27, 65, 119, 128, 129, 143, 202)
        direct = int(effect["Effect"]) in (2, 9)
        periodic = on_unit and int(effect["EffectAura"]) in (3, 53)
        absorbs = on_unit and int(effect["EffectAura"]) in (69, 301)
        percent = float(effect["EffectBasePointsF"])
        if not (direct or periodic or absorbs) or percent <= 0 or float(effect["Coefficient"]) or difficulty not in self.full_hit:
            return None
        return (self.full_absorb if absorbs else self.full_hit)[difficulty] * percent / 100


def phases(game, encounter, boss, boss_in_phase, name_of, done_by={}):
    """([{name, entries}], [(caster name, creature display)]) in the guide's order.

    An entry is one line of the ability list: spell, caster (index), group (a heading
    or ""), depth below it, difficulties (bits, see DIFFICULTIES) and the guide's flags.
    The guide repeats a spell for each difficulty it varies on; those become one entry.
    done_by, {spell: (name, display)}: another creature does what the guide lists under that spell.
    """
    rows = sorted(game.rows("JournalEncounterSection", "JournalEncounterID", {encounter}), key=lambda r: int(r["OrderIndex"]))
    below = {}
    for r in rows:
        if r["Type"] != "3":                      # the overview only repeats what follows
            below.setdefault(int(r["ParentSectionID"]), []).append(r)
    limited = {}
    for r in game.rows("JournalSectionXDifficulty", "JournalEncounterSectionID", {int(r["ID"]) for r in rows}):
        limited.setdefault(int(r["JournalEncounterSectionID"]), set()).add(int(r["DifficultyID"]))
    everywhere = (1 << len(DIFFICULTIES)) - 1

    def tree(parents, inherited):
        nodes = {}
        for r in (r for p in parents for r in below.get(p, [])):
            only = limited.get(int(r["ID"]))
            bits = inherited & (sum(1 << i for i, d in enumerate(DIFFICULTIES) if d in only) if only else everywhere)
            spell = int(r["SpellID"])
            key = spell or int(r["ID"])
            n = nodes.setdefault(key, {"row": r, "spell": spell, "bits": 0, "flags": 0, "sections": []})
            n["bits"] |= bits
            n["flags"] |= int(r["IconFlags"])
            n["sections"].append((int(r["ID"]), bits))
        for n in nodes.values():
            merged = {}
            for section, bits in n["sections"]:
                for child in tree([section], bits):
                    key = child["spell"] or int(child["row"]["ID"])
                    if key in merged:
                        merge(merged[key], child)
                    else:
                        merged[key] = child
            n["below"] = list(merged.values())
        return list(nodes.values())

    def merge(a, b):
        a["bits"] |= b["bits"]
        a["flags"] |= b["flags"]
        for child in b["below"]:
            same = next((c for c in a["below"] if c["spell"] and c["spell"] == child["spell"]), None)
            if same:
                merge(same, child)
            else:
                a["below"].append(child)

    size = lambda n: sum(1 + size(c) for c in n["below"])
    casters, out = [], []

    def caster(name, display):
        if (name, display) not in casters:
            casters.append((name, display))
        return casters.index((name, display))

    def walk(nodes, entries, who, group, depth, under_creature=False):
        # Creatures last: a spell after one would seem to be under its heading
        for n in sorted(nodes, key=lambda n: n["row"]["Type"] == "1"):
            title, spell = n["row"]["Title_lang"], n["spell"]
            if n["row"]["Type"] == "1":
                display = int(n["row"]["IconCreatureDisplayInfoID"])
                walk(n["below"], entries, caster(title, display) if display else who, title, 0, True)
            elif not spell:
                walk(n["below"], entries, who, group, depth)
            else:
                heads = under_creature and size(n) >= GROUP_SIZE
                here = name_of(spell) if heads else group
                entries.append({"spell": spell, "caster": who, "group": here, "depth": 0 if heads else depth,
                                "difficulties": n["bits"], "flags": n["flags"]})
                walk(n["below"], entries, caster(*done_by[spell]) if spell in done_by else who, here, depth + (not heads))

    roots = tree([0], everywhere)
    boss_name = game.by_id("JournalEncounter", {encounter})[encounter]["Name_lang"]
    for number, n in enumerate(roots, 1):
        entries = []
        who = caster(boss_name, boss_in_phase.get(number, boss))
        if n["spell"] or n["row"]["Type"] == "1":   # a boss without phases lists its abilities straight away
            if not out or out[-1]["name"]:
                out.append({"name": "", "entries": []})
            walk([n], out[-1]["entries"], who, "", 0)
            continue
        walk(n["below"], entries, who, "", 0)
        if entries:
            out.append({"name": n["row"]["Title_lang"], "entries": entries})
    return out, casters


def adds(game, encounter):
    """{ability: {creature display: name}} for creatures the guide lists directly under an
    ability. Summon spells name a creature too, but new ones have no model in the files."""
    rows = list(game.rows("JournalEncounterSection", "JournalEncounterID", {encounter}))
    spell_of = {int(r["ID"]): int(r["SpellID"]) for r in rows if r["Type"] != "3"}
    out = {}
    for r in sorted(rows, key=lambda r: int(r["OrderIndex"])):
        spell, display = spell_of.get(int(r["ParentSectionID"]), 0), int(r["IconCreatureDisplayInfoID"])
        if spell and display:
            out.setdefault(spell, {})[display] = r["Title_lang"]
    return out
