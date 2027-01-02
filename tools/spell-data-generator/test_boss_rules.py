#!/usr/bin/env python3
"""
Check the boss rule generator against abilities whose shape is known: Mythic
Sszorak's cones, spread, drop-then-touch glob and pool, a dungeon section
the journal shows on Mythic only, and what a log measurement may and may not
take out. Then the cases where the spell the data leads to is not the one the
log shows, each checked against what the 12.1 Mythic pulls showed: spells kept
out of the log, auras the caster holds, casts aimed at a spot, the instant hit
of a cast, and rules moved by a measurement. Last, hits drawn before they
land: on the mark that comes first, or from a soak's cast, and what a
measurement does to each.

Reading a report the app saved from WarcraftLogs is checked first and needs no
export. An export that has the 12.2 raid also gets that raid's checks: instant
hits, players marked for one, and what a Normal kill may and may not move.

Needs the 12.1 DB2 text export; pass its folder, or set AWOWLAB_DB2_DIR.
Without one the other checks are skipped.

Run:  python tools/spell-data-generator/test_boss_rules.py "<db2 folder>"
"""

import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from db2_layouts import find_export
from build_boss_rules import DEFAULT_POOL_YARDS, DROP_CLEAR_YARDS, SEASON_COLUMNS, SIGNIFICANT_SHARE, build, check_season, \
    drop_candidates, pick_encounters, season_instances, spell_list, write_season
from check_boss_rules_log import add_measured, saved_pulls, sightings, stands

SSZORAK = "Sszorak"
TWIN_FANGS = "The Twin Fangs"
LITHIEL = "Lithiel Cinderfury"
AVATAR = "Avatar of Sethraliss"

# (spell, timing, anchor, shape, first size) the rules must hold
SSZORAK_RULES = [
    (1277002, "OnCastSuccess", "CasterFacing", "cone", 30.0),    # Ravage
    (1277027, "OnCastSuccess", "CasterFacing", "cone", 30.0),    # Mutilate
    (1305621, "DuringDebuff", "Target", "circle", 8.0),          # Serpent's Fury
    (1305621, "OnDebuffEnd", "SourceToTarget", "line", 30.0),    # To the Slaughter, the charge that ends it
    (1285425, "OnDebuffEnd", "Target", "circle", 6.0),           # Raging Crosswinds
    (1305963, "OnDebuffEnd", "Target", "circle", 3.0),           # Venomous Surge leaves a Viscous Cyst
]
CONE_ANGLE = {1277002: 70.0, 1277027: 70.0}
VENOMOUS_SURGE = 1305963
VISCOUS_CYST_BURST = 1287205
CAUSTIC_RESIDUE = 1296667
CAUSTIC_DELUGE = 1289192
ETERNAL_VENOM = 1290336
FELFIRE_CORE = 1231262      # Lithiel's journal shows it on Mythic (23) only

# (boss, journal spell, rule spell, timing, anchor, shape, first size): what
# each general rule must make of an ability, as the Mythic pulls bear out
LOGGED_RULES = [
    # Kept out of the log: the cast that borrows the description stands in
    ("The Lost Explorers", 1296061, 1296062, "OnCastSuccess", "CasterFacing", "cone", 30.0),       # Shell Spin
    # Kept out of the log, a debuff marking the player: drawn where the hit
    # lands, at the hit's own size
    ("Adderis and Aspix", 1288049, 1288092, "OnDamageTaken", "Target", "circle", 8.0),            # Thunder and Lightning
    # An area round an aura the caster holds: while the aura lasts, as a buff
    # or a debuff the way the log names it
    ("Entombed Sentinels", 1284494, 1284494, "DuringBuff", "Target", "circle", 40.0),             # Mark of Acid
    ("King Dazar", 1303372, 1303372, "DuringBuff", "TargetFacing", "cone", 25.0),                 # Searing Gold
    ("Ikuzz the Light Hunter", 1237093, 1237092, "DuringDebuff", "Target", "circle", 7.0),        # Crushing Footfalls
    # The instant hit of a cast: the same-named spell with the cast time
    ("Atroxus", 1222724, 1222721, "OnCastSuccess", "CasterFacing", "cone", 60.0),                 # Noxious Breath
    ("The Writhing Coil", 1300083, 1299130, "OnCastSuccess", "CasterFacing", "line", 30.0),       # Burrowing Charge
    # Aimed at a spot by a player: the cast names no one, drawn where it lands
    ("Mchimba the Embalmer", 267639, 267639, "OnDamageTaken", "Target", "circle", 10.0),          # Burn Corruption
    ("Adderis and Aspix", 1288864, 1311808, "OnDamageTaken", "Target", "circle", 8.0),            # Tempest Winds
    # Waiting for a hit from a spell that hits no one: the hit it triggers
    ("The Twin Fangs", 1290516, 1290662, "OnDamageTaken", "Target", "circle", 14.0),              # Ravenous Feast
    # A field aura under the journal entry that lays it, at the app's pool size
    ("Galvazzt", 1291815, 1291815, "OnDebuffApplied", "Target", "circle", DEFAULT_POOL_YARDS),    # Induction Field
]
# Abilities that must not become a rule, and how the reason starts
NO_RULE = [
    ("Entombed Sentinels", 1290193, "a buff on the caster"),   # Ula'tek's Dominance guards the other Sentinel
    ("Entombed Sentinels", 1284207, ""),                       # Living Venom: "Breath of Ula'tek" is a name
    # Too big to draw round each player hit
    ("Xathuux the Annihilator", 1214663, "hits the whole raid"),    # Axe Toss
    ("The Coiled Altar", 1283623, "hits the whole raid"),           # Widow's Kiss
    ("The Coiled Altar", 1299396, "hits the whole raid"),           # Death's Embrace
    ("Ziekett", 1246660, ""),    # Lightsap: the beam that lays the pool is 30 yd long
    # How far it looks for random players
    ("Ula'tek", 1301117, ""),    # Grasping Fangs, 45 yd in 12.1 and 300 in 12.2
]
CONGEALED_GORE = 1306922
CONGEALED_GORE_LOGGED = 1292552

# Hits drawn before they land. (boss, journal spell, rule spell, timing, size,
# lead): a marked player gets the hit's circle while the mark lasts, a soak
# with no mark is shown from its cast's start
COILED_ALTAR = "The Coiled Altar"
GUILLOTINE, GUILLOTINE_MARK, GUILLOTINE_HIT = 1283489, 1283485, 1283594
BURN_CORRUPTION = 267639
AHEAD_RULES = [
    (COILED_ALTAR, GUILLOTINE, GUILLOTINE_MARK, "DuringDebuff", 9.0, 0),                    # Guillotine
    (COILED_ALTAR, 1299267, 1299266, "DuringDebuff", 9.0, 0),                               # Grim Guillotine
    ("Entombed Sentinels", 1288232, 1288260, "DuringDebuff", 7.5, 0),                       # Unstable Miasma
    ("Mchimba the Embalmer", BURN_CORRUPTION, BURN_CORRUPTION, "OnDamageTaken", 10.0, 4000),
    ("Nek'zali the Soulcoiler", 1289855, 1289855, "OnDamageTaken", 10.0, 7500),             # Hungering Pyre
]
# Hits that must stay on the hit: (boss, journal spell, rule spell)
HIT_RULES = [
    ("The Twin Fangs", 1291478, 1289994),           # Corrosive Spit: its mark is for the line, not the pool
    ("Vashnik the Malignant", 1281907, 1281925),    # Plague Froth ticks from 1281913, after its 2 s mark
    ("Adderis and Aspix", 1288049, 1288092),        # Thunder and Lightning: the 3.5 s cast comes after the dash
]


def check_saved_report(expect):
    """A made-up report, as the app saves one in wcl_cache"""
    unit = {"resourceActor": 2, "x": 1200, "y": -3400, "maxHitPoints": 1000}
    events = [
        {"timestamp": 5100, "type": "damage", "sourceID": 1, "targetID": 2, "abilityGameID": 70, "amount": 250, **unit},
        {"timestamp": 5000, "type": "begincast", "sourceID": 1, "targetID": -1, "abilityGameID": 70},
        {"timestamp": 5050, "type": "applybuff", "sourceID": 1, "targetID": 1, "abilityGameID": 71},
        {"timestamp": 5200, "type": "damage", "sourceID": 1, "targetID": 2, "abilityGameID": 70, "amount": 0, **unit},
        {"timestamp": 5300, "type": "applydebuff", "sourceID": 1, "targetID": 2, "abilityGameID": 72},
        {"timestamp": 5300, "type": "cast", "sourceID": 2, "targetID": 1, "abilityGameID": 73},
        {"timestamp": 5400, "type": "absorbed", "sourceID": 2, "targetID": 2, "attackerID": 1, "abilityGameID": 74,
         "extraAbilityGameID": 70},
    ]
    fight = {"name": "Boss", "encounterID": 53542, "startTime": 5000, "endTime": 9000, "difficulty": 3, "kill": True}
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        (folder / "fight4").mkdir()
        (folder / "fight4" / "page1.json").write_text(json.dumps({"data": events}), encoding="utf-8")
        (folder / "report_meta.json").write_text(json.dumps({
            "actors": [{"id": 1, "type": "NPC"}, {"id": 2, "type": "Player"}],
            # The second was never downloaded
            "fights": [dict(fight, id=4), dict(fight, id=5)]}), encoding="utf-8")
        found = list(saved_pulls(folder, "Boss"))
    expect(len(found) == 1, "only the downloaded pull of a saved report should be read")
    end, events = found[0]
    expect((end[3], end[5], end[6]) == ("14", "1", "4000"), "a saved Normal kill should read as difficulty 14")
    expect([e.t for e in events] == sorted(e.t for e in events) and events[0].t == 0,
           "a saved pull's events should be in order, from its start")
    seen = sightings(events)
    expect(dict(seen[70]) == {"start": 1, "damage": 1} and dict(seen[71]) == {"buff": 1} and
           dict(seen[72]) == {"aura_player": 1} and not seen[73], "a saved pull should show the same as a combat log")
    expect(dict(stands(events)) == {70: [0.25]}, "a saved hit should be a share of the health of who took it")
    expect([e.kind for e in events if e.spell == 70][-2:] == ["SPELL_MISSED", "SPELL_ABSORBED"],
           "a hit that did nothing, and one a shield took, should not read as damage")
    into = {}
    add_measured(into, "Boss", {"stands": {}, "drops": {}, "seen": seen}, True, 14)
    expect(into["Boss"]["difficulties"] == {"14": 1}, "a measurement should note its difficulty")
    old = {"Boss": {"pulls": 1, "kills": 1, "stands": {}, "drops": {}, "seen": {}}}
    add_measured(old, "Boss", {"stands": {}, "drops": {}, "seen": seen}, True, 14)
    expect("difficulties" not in old["Boss"], "one begun before difficulties were noted should not claim to know them")


def check_worldcore(folder, expect):
    """The 12.2 raid, each against its Normal kills"""
    eccutus, oracle, archaedas, vixilath, gemellus, oshir, skulloc, talondras, clone, noctinaxx, emberon, \
        bromach, foremen, azerite = names = [
        "Forgewatcher Eccutus", "The Oracle", "Echo of Archaedas", "Vixilath", "Gemellus Prime", "Oshir",
        "Skulloc, Son of Gruul", "Sentinel Talondras", "Gemellus", "Noctinaxx", "Emberon", "Bromach", "Deepskar Foremen",
        "Azerite Elemental"]

    def rule(built, name, spell):
        found = [a for a in by_name(data, built, name) if a.spell == spell]
        r = found[0].rule if found else None
        return (r["spell"], r["timing"], r["anchor"], r["shape"]) if r else None

    data, built = build(folder, set(), names)
    expect(rule(built, eccutus, 1334330) == (1321121, "DuringDebuff", "Target", "circle"),
           "Alignment Blade should be drawn on the players its text says are marked")
    blade = [a for a in by_name(data, built, eccutus) if a.spell == 1334330]
    expect(set(blade[0].twins) == {1326794, 1326795, 1326797}, "each of the blade's four marks should have the rule")
    expect(rule(built, eccutus, 1323851) == (1323851, "OnDamageTaken", "Target", "circle"),
           "Energy Beam, an instant line, should be drawn on whoever it hits")
    expect(rule(built, eccutus, 1319247) == (1319247, "OnCastSuccess", "CasterFacing", "cone"),
           "Hammer of Conviction has a cast and should still be drawn from it")
    expect(rule(built, oracle, 1319578) == (1319588, "DuringBuff", "TargetFacing", "cone"),
           "Desolation Beam's cone should come from the boss while it holds the aura")

    expect(rule(built, vixilath, 1307630) == (1308081, "OnDamageTaken", "Target", "circle"),
           "Void Eruption should be drawn from the hit its text names, not another boss's spell of that name")
    expect(rule(built, gemellus, 1318359) == (1318409, "OnDebuffApplied", "Target", "circle"),
           "Cosmic Rip burns on after it lands, so it should be drawn where it lands and not at every tick")

    # What adds do, placed by the words
    fixate = ("Fixate", "SourceToTarget", "line")
    expect(rule(built, oracle, 1317648) == (1317648, *fixate), "a phantasm's channel should run from it to the player")
    expect(rule(built, archaedas, 1326841) == (1326854, *fixate), "an apparatus should be tied to the player it holds")
    expect(rule(built, archaedas, 1318179) == (1318179, "DuringDebuff", "Target", "circle"),
           "a guardian's barrier should be round the guardian")
    expect(rule(built, vixilath, 1308392) == (1308394, *fixate), "Omega Beam should run to whoever is in it")
    expect(rule(built, gemellus, 1327136) == (1327136, "DuringDebuff", "Target", "circle"),
           "the players marked for a star should be marked")
    for spell in (1319895, 1335607):
        expect(rule(built, archaedas, spell) == (spell, "DuringDebuff", "Target", "circle"),
               f"{spell} links players to each other: nothing runs from the boss")
    expect(rule(built, oracle, 1318040) is None, "a burst on all players that names a tether is not one")
    expect(rule(built, oracle, 1317555) == (1317557, "OnDebuffApplied", "Target", "circle"),
           "a leap should be drawn where it lands, not as wide as it reaches")

    # What the words place, read with the texts they borrow
    def size(boss, spell):
        found = [a.rule for a in by_name(data, built, boss) if a.spell == spell]
        return tuple(found[0]["dimensions"][:2]) if found and found[0] else None

    expect(rule(built, oshir, 1327317) == (1327320, "OnDebuffApplied", "Caster", "circle") and
           size(oshir, 1327317)[0] == 12.0, "Rupturing Pounce should be 12 yd where Oshir lands")
    expect(rule(built, noctinaxx, 1323462) == (1323462, "OnCastSuccess", "CasterFacing", "line") and
           size(noctinaxx, 1323462) == (100.0, 13.5), "Sonic Blast should be a 13.5 yd wide line across the room")
    # 60 yd round the caster is everyone, or how far it looks for someone to hit
    for boss, spell in ((bromach, 1327861), (bromach, 1329322), (foremen, 1324932), (azerite, 1308609)):
        found = [a for a in by_name(data, built, boss) if a.spell == spell]
        expect(found and found[0].rule is None, f"{boss} {spell} should not circle the whole room")
    for boss, spell, shown in ((skulloc, 168348, 1322510), (talondras, 1329831, 1329831), (clone, 1253707, 1253709)):
        expect(rule(built, boss, spell) == (shown, *fixate), f"{spell} should run to the player it warns or links")
    expect(rule(built, emberon, 369052) == (369049, "OnCastSuccess", "SourceToTarget", "line"),
           "Traveling Flames should run to the player it is cast at")
    expect(rule(built, vixilath, 1312407) == (1312407, "OnDamageTaken", "SourceToTarget", "line"),
           "Dark Force stops at the first player, so its line should run to them")
    expect(rule(built, archaedas, 1318047) == (1323435, "DuringDebuff", "Target", "circle") and
           size(archaedas, 1318047)[0] == 6.0, "Eclipsed Verdict should be 6 yd round the tank it warns")
    for spell, yards in ((1336023, 6.0), (1335384, 4.0)):
        expect((size(archaedas, spell) or (0,))[0] == yards, f"{spell} should be {yards:g} yd, as its text says")
    # The debuff that ends in a burst shows the burst's size while it lasts
    expect(rule(built, vixilath, 1307616) == (1324208, "DuringDebuff", "Target", "circle") and
           size(vixilath, 1307616)[0] == 5.0, "Unstable Energy should show Void Eruption's 5 yd before it lands")
    twins = [a.twins for a in by_name(data, built, vixilath) if a.spell == 1307616][0]
    expect(set(twins) >= {1324212, 1324214, 1324218}, "every Unstable Energy debuff should be drawn")
    expect(rule(built, oracle, 1335113) == (1335119, "DuringDebuff", "Target", "circle") and
           size(oracle, 1335113)[0] == 15.0, "Umbral Collapse should show Umbral Expulsion's 15 yd before it lands")
    if data.telegraphs:
        hammer = [a for a in by_name(data, built, oracle) if a.spell == 1317592][0]
        expect(hammer.rule and hammer.rule["spell"] == 1317594 and hammer.rule["dimensions"][0] == 5.25,
               "Light's Hammer should be as big as the circle the game draws for it")
    instances = season_instances()
    expect(check_season(folder, instances)[0] == [], "the season list should match the game's Mythic+ season")

    # What the home page knows the season by (not every export has the season tables)
    if all(find_export(folder, name) for name in SEASON_COLUMNS):
        with tempfile.TemporaryDirectory() as out:
            write_season(data, folder, pick_encounters(data, instances, ()), "12.2", Path(out))
            season = json.loads((Path(out) / "season_encounters.json").read_text(encoding="utf-8"))
        expect(len(season["dungeons"]) == 8 and all(d["name"] and d["challengeModes"] for d in season["dungeons"]),
               "the season should have eight dungeons, each with the id its keys are logged with")
        bosses = {b["id"]: b["name"] for b in season["raidBosses"]}
        expect(vixilath in bosses.values() and archaedas in bosses.values(),
               "the season's raid bosses should be there under the names logs use")

    # A Normal kill moves what it proves wrong and leaves alone what it can't
    nothing = {"pulls": 1, "stands": {}, "drops": {}, "difficulties": {"14": 1}}
    data, built = build(folder, set(), names, measured={
        vixilath: dict(nothing, seen={"1308081": {"damage": 33}}),
        archaedas: dict(nothing, seen={"1322317": {"cast": 14}}),
        eccutus: dict(nothing, seen={"1323845": {"aura_player": 14, "damage": 438}, "1323851": {"damage": 20}})})
    expect(rule(built, vixilath, 1307630) == (1308081, "OnDamageTaken", "Target", "circle"),
           "a rule a Normal kill never showed should move to the same ability's hit that it did")
    expect(rule(built, eccutus, 1323851) == (1323851, "OnDamageTaken", "Target", "circle"),
           "what a beam leaves on players should not take the beam's rule")
    notes = {a.spell: a.unseen for a in by_name(data, built, archaedas)}
    expect("may not be on the difficulty" in notes[1335603], "a Normal kill should say nothing of a mythic ability")
    expect(not notes[1322317], "an ability with the mythic icon that a Normal kill shows is simply seen")


def rules_of(abilities):
    return [a.rule for a in abilities if a.rule is not None]


def by_name(data, built, name):
    for encounter, abilities in built.items():
        if data.log_names.get(data.encounters[encounter]["dungeon_encounter"]) == name:
            return abilities
    return None


def main():
    failures = []
    checks = 0

    def expect(ok, text):
        nonlocal checks
        checks += 1
        if not ok:
            failures.append(text)

    def report():
        for failure in failures:
            print("FAIL:", failure)
        print(f"{checks - len(failures)} of {checks} checks passed")
        return 1 if failures else 0

    check_saved_report(expect)
    folder = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("AWOWLAB_DB2_DIR")
    if not folder or not Path(folder).exists():
        print("SKIPPED the rest: no DB2 export folder given")
        return report()
    folder = Path(folder)
    names = sorted({SSZORAK, TWIN_FANGS, LITHIEL, AVATAR} | {b for b, *_ in LOGGED_RULES} | {b for b, *_ in NO_RULE} |
                   {b for b, *_ in AHEAD_RULES} | {b for b, *_ in HIT_RULES})

    # From the game data alone
    data, built = build(folder, set(), names)
    if any(name == "Forgewatcher Eccutus" for name in data.log_names.values()):
        check_worldcore(folder, expect)
    sszorak = by_name(data, built, SSZORAK)
    rules = rules_of(sszorak)
    for spell, timing, anchor, shape, size in SSZORAK_RULES:
        found = [r for r in rules if r["spell"] == spell and r["timing"] == timing]
        expect(found, f"Sszorak should have a {timing} rule on {spell}")
        if found:
            r = found[0]
            expect(r["anchor"] == anchor and r["shape"] == shape, f"{spell} should be a {shape} on {anchor}")
            expect(abs(r["dimensions"][0] - size) < 0.01, f"{spell} should be {size} yd, is {r['dimensions'][0]}")
            if spell in CONE_ANGLE:
                expect(abs(r["dimensions"][1] - CONE_ANGLE[spell]) < 0.01, f"{spell} should be {CONE_ANGLE[spell]} deg wide")
    charge = [r for r in rules if r["spell"] == 1305621 and r["shape"] == "line"]
    expect(len(charge) == 1 and charge[0]["durationType"] == "timed" and charge[0]["leadTimeMs"] == 3000,
           "the charge's line should show for the charge, not for as long as the mark")
    drop = [r for r in rules if r["spell"] == VENOMOUS_SURGE]
    expect(drop and drop[0].get("untilSpellId") == VISCOUS_CYST_BURST and drop[0]["untilEvent"] == "AuraApplied"
           and drop[0]["untilMatch"] == "Near" and drop[0]["untilRadius"] == DROP_CLEAR_YARDS
           and drop[0]["durationMs"] == 120000,
           "Venomous Surge should mark where it ends until Viscous Cyst lands near the mark, for at most 120 s")
    expect(not any(r["spell"] == CAUSTIC_RESIDUE for r in rules),
           "without a measurement Caustic Residue is left out by its damage against Sszorak's other abilities")
    expect(any(r["spell"] == 1305998 for r in rules), "without a measurement Caustic Claws stays")
    expect(not any(r["spell"] == 1306120 for r in rules), "Venomous Surge's raid hit draws no rule of its own")

    # The app's list holds every ability, drawn or not, and what each leads to
    rows = spell_list(data, sszorak)
    ids = [row["spell"] for row in rows]
    expect(len(ids) == len(set(ids)), "a spell should be listed once")
    expect({a.spell for a in sszorak} <= set(ids), "every journal ability should be listed")
    fury = [row for row in rows if row["spell"] == 1297367]
    expect(fury and fury[0]["kind"] == "script" and fury[0].get("drawnBy") == 1305621,
           "Serpent's Fury should be a script drawn by the debuff players get")
    linked = [row for row in rows if row["spell"] == 1305621]
    expect(linked and linked[0]["kind"] == "debuff" and linked[0].get("of") == 1297367,
           "the debuff should be listed under Serpent's Fury")

    # A dungeon section shown on Mythic and keys, never on 16
    lithiel = by_name(data, built, LITHIEL)
    expect(any(a.spell == FELFIRE_CORE for a in lithiel), "Felfire Core (Mythic only) should be read for Lithiel")

    # Twin Fangs: the data suggests a drop, the kills decide
    fangs = by_name(data, built, TWIN_FANGS)
    pairs = {(debuff, burst) for _, debuff, _, burst, _ in drop_candidates(data, fangs)}
    expect((CAUSTIC_DELUGE, ETERNAL_VENOM) in pairs, "Caustic Deluge and Eternal Venom should be a drop candidate")
    deluge = [a for a in fangs if a.drop]
    expect(deluge and deluge[0].drop_note.startswith("unconfirmed"),
           "without a measurement a drop-then-touch rule is kept and marked unconfirmed")

    # The log shows another spell than the data leads to
    for boss, journal, spell, timing, anchor, shape, size in LOGGED_RULES:
        found = [a for a in by_name(data, built, boss) if a.spell == journal]
        rule = found[0].rule if found else None
        got = rule and (rule["spell"], rule["timing"], rule["anchor"], rule["shape"], rule["dimensions"][0])
        expect(rule is not None and got[:4] == (spell, timing, anchor, shape) and abs(got[4] - size) < 0.01,
               f"{boss} {journal} should be {timing} on {spell}, a {size:g} yd {shape} on {anchor}; is {got}")
    # Latent Hex: 60 yd is where it looks for a victim. Its own 10 yd is only in
    # the circle the game draws, and in its text ("within $s2 yards")
    hex_rule = [a.rule for a in by_name(data, built, AVATAR) if a.spell == 1302153][0]
    if data.telegraphs:
        expect(hex_rule and (hex_rule["spell"], hex_rule["timing"], hex_rule["dimensions"][0]) ==
               (1311979, "DuringDebuff", 10.0), "Latent Hex should be 10 yd round its victim")
    else:
        expect(hex_rule is None, "Latent Hex should have no rule without the telegraph tables")
    for boss, journal, reason in NO_RULE:
        found = [a for a in by_name(data, built, boss) if a.spell == journal]
        expect(found and found[0].rule is None and found[0].skip_reason.startswith(reason),
               f"{boss} {journal} should have no rule ({reason or 'no area'})")

    # Drawn before the hit: on the mark while it lasts, or from the soak's cast
    for boss, journal, spell, timing, size, lead in AHEAD_RULES:
        found = [a for a in by_name(data, built, boss) if a.spell == journal]
        rule = found[0].rule if found else None
        got = rule and (rule["spell"], rule["timing"], rule["anchor"], rule["shape"], rule["dimensions"][0],
                        rule["leadTimeMs"])
        expect(rule is not None and got[:4] == (spell, timing, "Target", "circle") and abs(got[4] - size) < 0.01
               and got[5] == lead, f"{boss} {journal} should be {timing} on {spell}, {size:g} yd, "
                                   f"{lead} ms ahead; is {got}")
        if rule is not None and lead:
            expect(rule["durationType"] == "timed" and rule["durationMs"] == lead,
                   f"{boss} {journal} should show until the hit lands")
    guillotine = [a for a in by_name(data, built, COILED_ALTAR) if a.spell == GUILLOTINE]
    expect(guillotine and guillotine[0].rule["look"] == "soak" and guillotine[0].rule["durationType"] == "encounter",
           "Guillotine's mark should draw as a soak for as long as the mark lasts")
    for boss, journal, spell in HIT_RULES:
        found = [a for a in by_name(data, built, boss) if a.spell == journal]
        rule = found[0].rule if found else None
        expect(rule is not None and rule["spell"] == spell and rule["timing"] == "OnDamageTaken"
               and rule["leadTimeMs"] == 0, f"{boss} {journal} should stay on its hit {spell}")

    # What a measurement takes out, and what it leaves
    low, high = SIGNIFICANT_SHARE / 2, SIGNIFICANT_SHARE * 3
    measured = {
        SSZORAK: {"stands": {str(CAUSTIC_RESIDUE): [low] * 20, "1305998": [high] * 5},
                  "drops": {f"{VENOMOUS_SURGE}:{VISCOUS_CYST_BURST}": {"drops": 12, "touches": 8, "matched": 8}}},
        TWIN_FANGS: {"stands": {},
                     "drops": {f"{CAUSTIC_DELUGE}:{ETERNAL_VENOM}": {"drops": 6, "touches": 23, "matched": 3}}},
    }
    data, built = build(folder, set(), names, measured=measured)
    rules = rules_of(by_name(data, built, SSZORAK))
    expect(not any(r["spell"] == CAUSTIC_RESIDUE for r in rules), "a pool that costs little should be left out")
    expect(any(r["spell"] == 1305998 for r in rules), "a pool that costs a lot should stay")
    expect(any(r["spell"] == VENOMOUS_SURGE for r in rules), "a drop the kills bear out should stay")
    rules = rules_of(by_name(data, built, TWIN_FANGS))
    expect(not any(r.get("untilSpellId") for r in rules), "a drop the kills do not bear out should be left out")

    # The log outweighs the data both ways: a pool the data calls minor stays
    # when it costs a lot, and a rule whose spell the pulls never showed moves
    # to the same-named copy they did show
    measured = {
        SSZORAK: {"pulls": 1, "stands": {str(CAUSTIC_RESIDUE): [high] * 5}, "drops": {}, "seen": {}},
        TWIN_FANGS: {"pulls": 2, "stands": {}, "drops": {},
                     "seen": {str(CONGEALED_GORE_LOGGED): {"aura_player": 20, "removed_player": 20}}},
    }
    data, built = build(folder, set(), names, measured=measured)
    expect(any(r["spell"] == CAUSTIC_RESIDUE for r in rules_of(by_name(data, built, SSZORAK))),
           "a pool the data calls minor should stay when the log says it costs a lot")
    gore = [a for a in by_name(data, built, TWIN_FANGS) if a.spell == CONGEALED_GORE]
    expect(gore and gore[0].rule and gore[0].rule["spell"] == CONGEALED_GORE_LOGGED and gore[0].fitted,
           "a rule on a spell the pulls never showed should move to the same-named one they did")
    unseen = [a for a in by_name(data, built, TWIN_FANGS) if a.unseen]
    expect(unseen and all(a.rule is not None for a in unseen),
           "a rule nothing of which showed in the pulls should stay, noted as unseen")

    # A mark the kills do not bear out goes back to the hit; a soak's lead
    # is what the kills measured from the cast's start to the hit
    measured = {
        COILED_ALTAR: {"marks": {f"{GUILLOTINE_MARK}:{GUILLOTINE_HIT}": {"marks": 20, "hits": 20, "near": 20, "matched": 4}}},
        "Mchimba the Embalmer": {"leads": {f"{BURN_CORRUPTION}:{BURN_CORRUPTION}": [4300, 4250, 4400]}},
    }
    data, built = build(folder, set(), names, measured=measured)
    guillotine = [a for a in by_name(data, built, COILED_ALTAR) if a.spell == GUILLOTINE]
    expect(guillotine and guillotine[0].rule["spell"] == GUILLOTINE_HIT and
           guillotine[0].rule["timing"] == "OnDamageTaken",
           "a mark that does not end with the hit in the kills should leave the rule on the hit")
    burn = [a for a in by_name(data, built, "Mchimba the Embalmer") if a.spell == BURN_CORRUPTION]
    expect(burn and burn[0].rule["leadTimeMs"] == 4300 and burn[0].rule["durationMs"] == 4300,
           "a soak's lead should be the measured median from the cast's start to the hit")
    measured = {COILED_ALTAR: {"marks": {f"{GUILLOTINE_MARK}:{GUILLOTINE_HIT}": {"marks": 39, "hits": 38,
                                                                                 "near": 38, "matched": 38}}}}
    data, built = build(folder, set(), names, measured=measured)
    guillotine = [a for a in by_name(data, built, COILED_ALTAR) if a.spell == GUILLOTINE]
    expect(guillotine and guillotine[0].rule["spell"] == GUILLOTINE_MARK and
           guillotine[0].ahead_note.startswith("marked then hit; 38 of 38"),
           "a mark the kills bear out should stay, with what they showed")

    return report()


if __name__ == "__main__":
    sys.exit(main())
