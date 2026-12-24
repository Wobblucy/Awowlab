#!/usr/bin/env python3
"""
Check generated boss rules against a real combat log.

For each pull of the boss in the log, and each rule in its rule file: does the
rule's spell show up, how often as each kind of event, and does the event the
rule waits for happen at all. A rule drawn on its cast's target also needs the
cast to name a target, so those casts are counted apart. A rule that goes
when something is touched (untilSpellId) also gets how many of its marks the
touches took away.

Then the other way round: every spell an enemy npc used on a player in the pull that
no rule covers, with how often it hit and why the generator left it out (its
journal ability and the reason from skipped.md, or "not in the journal").

--measure-out writes what the generator needs from the log into a file it
reads back with --measured (adding to the file when it is there already):
  stands  per spell an enemy hit players with, each stand as a share of the
          player's health: the hits one player took from it with under 1.5 s
          between them, added up (one hit is a stand of its own)
  drops   per drop-then-touch pair the game data suggests: how many marks
          were dropped, how many touches there were, and how many touches
          had someone within reach of a mark
  seen    per spell, how often each event a rule can wait for showed: casts
          by enemies (and those naming a player), cast starts, auras put on
          and taken off players, auras on enemies (as a buff or a debuff),
          and hits on players
  marks   per marked-then-hit pair the game data suggests: how many marks
          went, how many hits there were, how many marks had a hit within a
          second, and how many of those within MARK_HIT_MS
  leads   per soak drawn from its cast: from each cast's start to the first
          hit after it, in ms
Only kills are measured unless --wipes is given.

A pull on another difficulty than the rules are for (a Normal kill, before
anyone has a Mythic one) still says what the log shows of each spell, so it is
measured too, except for stands: its damage says nothing of theirs. The file
notes the difficulties, and build_boss_rules.py leaves alone the abilities the
measured one doesn't have.

<combat log> can also be a report the app has saved from WarcraftLogs: its
folder in wcl_cache, with report_meta.json in it.

The log is only read.

Usage:
  python check_boss_rules_log.py <rule file> <combat log> [db2_folder] [--version 12.1]
         [--difficulty 16] [--kills] [--out report.md] [--measure-out measured.json] [--wipes]

--kills reports only the pulls that ended in a kill.
"""

import argparse
import bisect
import csv
import json
import math
import statistics
import sys
from collections import Counter, defaultdict, namedtuple
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from build_boss_rules import DROP_CLEAR_YARDS, MARK_HIT_MS, MARK_NEAR_MS, build, drop_candidates, follow
from db2_layouts import DEFAULT_VERSION, resolve_db2_dir

# The log event each rule timing is drawn from
NEEDS = {
    "OnCastSuccess": ("SPELL_CAST_SUCCESS",),
    "OnCastStart": ("SPELL_CAST_START",),
    "DuringCast": ("SPELL_CAST_START",),
    "OnDamage": ("SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE"),
    "OnDamageTaken": ("SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE"),
    "OnDebuffApplied": ("SPELL_AURA_APPLIED",),
    "DuringDebuff": ("SPELL_AURA_APPLIED",),
    "OnDebuffEnd": ("SPELL_AURA_REMOVED",),
    "Fixate": ("SPELL_AURA_APPLIED",),
    "Tether": ("SPELL_AURA_APPLIED",),
    "OnBuffApplied": ("SPELL_AURA_APPLIED",),
    "DuringBuff": ("SPELL_AURA_APPLIED",),
    "OnBuffEnd": ("SPELL_AURA_REMOVED",),
}
SHOWN = ("SPELL_CAST_START", "SPELL_CAST_SUCCESS", "SPELL_AURA_APPLIED", "SPELL_AURA_REMOVED",
         "SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE", "SPELL_MISSED")
HITS = ("SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE", "SPELL_MISSED", "SPELL_AURA_APPLIED")
DAMAGE = ("SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE")
# Events whose advanced fields (health, position) are about the unit named here
ADVANCED = {"SPELL_DAMAGE", "SPELL_PERIODIC_DAMAGE", "SPELL_HEAL", "SPELL_PERIODIC_HEAL", "SPELL_CAST_SUCCESS",
            "SPELL_ENERGIZE", "SPELL_PERIODIC_ENERGIZE"}
READ = set(SHOWN) | ADVANCED | {"SPELL_AURA_APPLIED_DOSE", "SPELL_ABSORBED"}

HOSTILE = 0x40   # unit flag: hostile reaction; pets and totems carry 0x10 (friendly)
STAND_GAP_MS = 1500
# Touches on the same moment: a debuff that lands on the whole raid at once
SAME_MOMENT_MS = 1000
POSITION_AGE_MS = 3000

# One event: time from the pull's start, kind, source, its flags, target,
# spell, its name, damage, the advanced unit's max health and position, and
# for an aura BUFF or DEBUFF
Event = namedtuple("Event", "t kind source flags dest spell name amount max_health position aura",
                   defaults=("",))


def seconds(head):
    clock = head.split(" ")[1].split("-")[0]
    h, m, s = clock.split(":")
    return int(h) * 3600 + int(m) * 60 + float(s)


def event_from_fields(t, f):
    """An Event from a log line's fields, or None for one that carries no spell"""
    kind = f[0]
    try:
        spell = int(f[9])
        flags = int(f[3], 16)
    except (ValueError, IndexError):
        return None
    amount = max_health = 0
    position = None
    if kind in ADVANCED and len(f) > 30:
        try:
            position = (f[12], float(f[26]), float(f[27]))
            max_health = int(f[15])
            if kind in DAMAGE:
                amount = int(f[31])
        except (ValueError, IndexError):
            position = None
    aura = f[12] if kind.startswith("SPELL_AURA") and len(f) > 12 else ""
    return Event(t, kind, f[1], flags, f[5], spell, f[10], amount, max_health, position, aura)


def pulls(log_path, encounter_name):
    """Each pull of the encounter: (ENCOUNTER_END fields, events)"""
    inside = False
    events = []
    start = 0.0
    with open(log_path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            head, sep, rest = line.partition("  ")
            if not sep:
                continue
            kind = rest[:rest.find(",")]
            if kind == "ENCOUNTER_START":
                fields = next(csv.reader([rest.rstrip("\n")]))
                if len(fields) > 2 and fields[2] == encounter_name:
                    inside, events, start = True, [], seconds(head)
                continue
            if not inside:
                continue
            if kind == "ENCOUNTER_END":
                inside = False
                yield next(csv.reader([rest.rstrip("\n")])), events
                continue
            if kind not in READ:
                continue
            event = event_from_fields(int((seconds(head) - start) * 1000), next(csv.reader([rest.rstrip("\n")])))
            if event is not None:
                events.append(event)


# WarcraftLogs' event types and difficulties, as the combat log has them
SAVED_KINDS = {"begincast": "SPELL_CAST_START", "cast": "SPELL_CAST_SUCCESS",
               "applydebuff": "SPELL_AURA_APPLIED", "applybuff": "SPELL_AURA_APPLIED",
               "removedebuff": "SPELL_AURA_REMOVED", "removebuff": "SPELL_AURA_REMOVED",
               "applydebuffstack": "SPELL_AURA_APPLIED_DOSE", "applybuffstack": "SPELL_AURA_APPLIED_DOSE",
               "damage": "SPELL_DAMAGE", "heal": "SPELL_HEAL", "absorbed": "SPELL_ABSORBED"}
SAVED_DIFFICULTIES = {1: 17, 3: 14, 4: 15, 5: 16, 10: 8}
SAVED_GUIDS = {"Player": "Player", "NPC": "Creature", "Pet": "Pet"}


def saved_event(e, start, guid_of, name_of):
    """An Event from one of WarcraftLogs', or None for a kind not read. An npc
    counts as hostile: the report doesn't say."""
    kind = SAVED_KINDS.get(e.get("type"))
    if kind is None:
        return None
    source, spell = e.get("sourceID", -1), e.get("abilityGameID", 0)
    if kind == "SPELL_ABSORBED":
        # Listed under the shield; the hit it took is the extra ability
        source, spell = e.get("attackerID", -1), e.get("extraAbilityGameID", 0)
    if spell <= 1:
        return None
    dest = guid_of(e.get("targetID", -1), e.get("targetInstance", 1))
    source = guid_of(source, e.get("sourceInstance", 1))
    amount = e.get("amount", 0) if kind == "SPELL_DAMAGE" else 0
    if kind == "SPELL_DAMAGE":
        if amount <= 0:
            kind = "SPELL_MISSED"
        elif e.get("tick"):
            kind = "SPELL_PERIODIC_DAMAGE"
    position, max_health = None, 0
    if "x" in e and "y" in e:
        unit = source if e.get("resourceActor") == 1 else dest
        position = (unit, e["x"] / 100.0, e["y"] / 100.0)
        if unit == dest:
            max_health = e.get("maxHitPoints", 0)
    aura = {"applydebuff": "DEBUFF", "removedebuff": "DEBUFF", "applybuff": "BUFF", "removebuff": "BUFF"}
    return Event(e["timestamp"] - start, kind, source, HOSTILE if source.startswith("Creature-") else 0, dest, spell,
                 name_of(spell), amount, max_health, position, aura.get(e["type"], ""))


def saved_pulls(folder, encounter_name, name_of=str):
    """The same as pulls(), from a report the app saved. Only the pulls whose
    events were downloaded are in it."""
    meta = json.loads((folder / "report_meta.json").read_text(encoding="utf-8"))
    kinds = {a["id"]: SAVED_GUIDS.get(a["type"], "") for a in meta["actors"]}

    def guid_of(actor, instance):
        kind = kinds.get(actor, "")
        return f"{kind}-{actor}-{instance}" if kind else ""

    for fight in meta["fights"]:
        pages = sorted((folder / f"fight{fight['id']}").glob("page*.json"))
        if fight["name"] != encounter_name or not pages or "difficulty" not in fight:
            continue
        found = []

        def collect(node):
            if isinstance(node, list):
                for item in node:
                    collect(item)
            elif isinstance(node, dict):
                if "timestamp" in node and "type" in node:
                    event = saved_event(node, fight["startTime"], guid_of, name_of)
                    if event is not None:
                        found.append(event)
                else:
                    for item in node.values():
                        collect(item)

        for page in pages:
            collect(json.loads(page.read_text(encoding="utf-8")))
        found.sort(key=lambda event: event.t)
        difficulty = SAVED_DIFFICULTIES.get(fight["difficulty"], 0)
        yield ["ENCOUNTER_END", str(fight["encounterID"]), encounter_name, str(difficulty), "",
               "1" if fight.get("kill") else "0", str(fight["endTime"] - fight["startTime"])], found


def is_enemy(guid, flags):
    return (guid.startswith("Creature-") or guid.startswith("Vehicle-")) and bool(flags & HOSTILE)


# --- Positions and drops ---------------------------------------------------------

class Positions:
    def __init__(self, events):
        self.samples = defaultdict(list)
        for e in events:
            if e.position:
                guid, x, y = e.position
                self.samples[guid].append((e.t, x, y))

    def at(self, guid, t):
        samples = self.samples.get(guid, [])
        i = bisect.bisect_right(samples, (t, math.inf, math.inf))
        near = [samples[j] for j in (i - 1, i) if 0 <= j < len(samples)]
        if not near:
            return None
        best = min(near, key=lambda s: abs(s[0] - t))
        return best if abs(best[0] - t) <= POSITION_AGE_MS else None


def drop_matches(events, positions, debuff, burst, lasts_ms, radius=DROP_CLEAR_YARDS):
    """Marks dropped where debuff ended, against the moments burst landed on
    players, as the app's rule takes them away: at each moment, the nearest
    mark within radius of anyone it landed on"""
    marks = []
    for e in events:
        if e.kind == "SPELL_AURA_REMOVED" and e.spell == debuff and e.dest.startswith("Player-"):
            at = positions.at(e.dest, e.t)
            if at:
                marks.append({"t": e.t, "x": at[1], "y": at[2], "gone": None})
    moments = []
    for e in events:
        if e.kind == "SPELL_AURA_APPLIED" and e.spell == burst and e.dest.startswith("Player-"):
            if moments and e.t - moments[-1][0] < SAME_MOMENT_MS:
                moments[-1][1].append(e.dest)
            else:
                moments.append((e.t, [e.dest]))
    result = {"drops": len(marks), "touches": len(moments), "matched": 0, "nearest": [], "next": []}
    for t, units in moments:
        showing = [m for m in marks if m["t"] < t < m["t"] + lasts_ms and m["gone"] is None]
        reach = []
        for mark in showing:
            distances = [math.hypot(p[1] - mark["x"], p[2] - mark["y"]) for u in units
                         if (p := positions.at(u, t)) is not None]
            if distances:
                reach.append((min(distances), mark["t"], mark))
        reach.sort(key=lambda r: (r[0], r[1]))
        if reach:
            result["nearest"].append(round(reach[0][0], 1))
            if len(reach) > 1:
                result["next"].append(round(reach[1][0], 1))
            if reach[0][0] <= radius:
                reach[0][2]["gone"] = t
                result["matched"] += 1
    return result


# --- Marks and soaks ---------------------------------------------------------------

# A hit a shield took whole shows only as absorbed
HIT_KINDS = DAMAGE + ("SPELL_MISSED", "SPELL_ABSORBED")
# Hits of one soak land on everyone in it within a few ms
HIT_MOMENT_MS = 100


def hit_moments(events, hit):
    moments = []
    for e in events:
        if e.kind in HIT_KINDS and e.spell == hit and e.dest.startswith("Player-"):
            if not moments or e.t - moments[-1] >= HIT_MOMENT_MS:
                moments.append(e.t)
    return moments


def mark_matches(events, mark, hit):
    """Marks going against the hit landing: how many went with a hit of the
    spell on anyone within MARK_NEAR_MS (a mark cut short by a death or a
    wipe has none), and how many of those within MARK_HIT_MS"""
    moments = hit_moments(events, hit)
    gone = [e.t for e in events
            if e.kind == "SPELL_AURA_REMOVED" and e.spell == mark and e.dest.startswith("Player-")]
    near = matched = 0
    for t in gone:
        i = bisect.bisect_left(moments, t - MARK_NEAR_MS)
        close = [m - t for m in moments[i:i + 4] if abs(m - t) <= MARK_NEAR_MS]
        if close:
            near += 1
            matched += int(min(abs(d) for d in close) <= MARK_HIT_MS)
    return {"marks": len(gone), "hits": len(moments), "near": near, "matched": matched}


def lead_delays(events, cast, hit, longest_ms):
    """From each enemy start of the cast to the first hit after it"""
    starts = [e.t for e in events if e.kind == "SPELL_CAST_START" and e.spell == cast and is_enemy(e.source, e.flags)]
    moments = hit_moments(events, hit)
    delays = []
    for t in starts:
        i = bisect.bisect_right(moments, t)
        if i < len(moments) and moments[i] - t <= longest_ms:
            delays.append(moments[i] - t)
    return delays


# --- Damage ------------------------------------------------------------------------

def stands(events):
    """spell -> each stand's share of the player's health"""
    open_stands = {}
    out = defaultdict(list)
    for e in events:
        if e.kind not in DAMAGE or not is_enemy(e.source, e.flags) or not e.dest.startswith("Player-"):
            continue
        if e.max_health <= 0:
            continue
        key = (e.dest, e.spell)
        share = e.amount / e.max_health
        current = open_stands.get(key)
        if current and e.t - current[0] <= STAND_GAP_MS:
            current[0] = e.t
            current[1] += share
        else:
            if current:
                out[e.spell].append(current[1])
            open_stands[key] = [e.t, share]
    for (_, spell), (_, share) in open_stands.items():
        out[spell].append(share)
    return out


def sightings(events):
    """spell -> event kind -> count, in the terms build_boss_rules.LogSight reads"""
    seen = defaultdict(Counter)
    for e in events:
        on_player = e.dest.startswith("Player-")
        on_npc = e.dest.startswith("Creature-") or e.dest.startswith("Vehicle-")
        by_enemy = is_enemy(e.source, e.flags)
        if e.kind == "SPELL_CAST_SUCCESS" and by_enemy:
            seen[e.spell]["cast"] += 1
            if on_player:
                seen[e.spell]["cast_target"] += 1
        elif e.kind == "SPELL_CAST_START" and by_enemy:
            seen[e.spell]["start"] += 1
        elif e.kind == "SPELL_AURA_APPLIED":
            if on_player and by_enemy:
                seen[e.spell]["buff_player" if e.aura == "BUFF" else "aura_player"] += 1
            elif on_npc:
                seen[e.spell]["debuff_npc" if e.aura == "DEBUFF" else "buff"] += 1
        elif e.kind == "SPELL_AURA_REMOVED":
            if on_player:
                seen[e.spell]["removed_player"] += 1
            elif on_npc:
                seen[e.spell]["removed_npc"] += 1
        elif e.kind in DAMAGE and by_enemy and on_player:
            seen[e.spell]["damage"] += 1
    return seen


def measure(events, data, abilities):
    positions = Positions(events)
    measured = {"stands": {str(k): [round(v, 4) for v in vs] for k, vs in stands(events).items()}, "drops": {},
                "seen": {str(k): dict(v) for k, v in sightings(events).items()}}
    for _, debuff, glob, burst, lasts in drop_candidates(data, abilities):
        measured["drops"][f"{debuff}:{burst}"] = drop_matches(events, positions, debuff, burst, lasts)
    measured["marks"] = {f"{mark}:{hit}": mark_matches(events, mark, hit)
                         for mark, hit in (a.marked for a in abilities if a.marked)}
    measured["leads"] = {f"{cast}:{hit}": lead_delays(events, cast, hit, 2 * data.cast_ms(cast) + 5000)
                         for cast, hit in (a.soak_cast for a in abilities if a.soak_cast)}
    return measured


def add_measured(into, name, measured, kill, difficulty=0):
    """Adds one pull's measurement to a file's worth (encounter name -> ...)"""
    entry = into.setdefault(name, {"pulls": 0, "kills": 0, "stands": {}, "drops": {}, "seen": {}})
    if difficulty and (entry["pulls"] == 0 or "difficulties" in entry):
        # Left out of an entry begun before they were noted: its pulls' aren't known
        noted = entry.setdefault("difficulties", {})
        noted[str(difficulty)] = noted.get(str(difficulty), 0) + 1
    entry["pulls"] += 1
    entry["kills"] += int(kill)
    for spell, shares in measured["stands"].items():
        entry["stands"].setdefault(spell, []).extend(shares)
    for spell, kinds in measured.get("seen", {}).items():
        mine = entry.setdefault("seen", {}).setdefault(spell, {})
        for kind, count in kinds.items():
            mine[kind] = mine.get(kind, 0) + count
    for pair, stats in measured["drops"].items():
        total = entry["drops"].setdefault(pair, {"drops": 0, "touches": 0, "matched": 0, "nearest": [], "next": []})
        for key in ("drops", "touches", "matched"):
            total[key] += stats[key]
        total["nearest"] += stats["nearest"]
        total["next"] += stats["next"]
    for pair, stats in measured.get("marks", {}).items():
        total = entry.setdefault("marks", {}).setdefault(pair, {"marks": 0, "hits": 0, "near": 0, "matched": 0})
        for key in ("marks", "hits", "near", "matched"):
            total[key] += stats[key]
    for pair, delays in measured.get("leads", {}).items():
        entry.setdefault("leads", {}).setdefault(pair, []).extend(delays)


def stand_summary(shares):
    return {"stands": len(shares), "stand_median": statistics.median(shares) if shares else 0.0,
            "stand_p90": sorted(shares)[int(len(shares) * 0.9)] if shares else 0.0}


# --- The check ---------------------------------------------------------------------

def check(rules, events, data, abilities):
    by_spell = defaultdict(Counter)       # spell -> event kind -> count
    with_target = Counter()               # spell -> casts naming a player
    npc_hits = defaultdict(Counter)       # spell -> hits on players from npcs
    names = {}
    for e in events:
        names[e.spell] = e.name
        by_spell[e.spell][e.kind] += 1
        if e.kind == "SPELL_CAST_SUCCESS" and e.dest.startswith("Player-"):
            with_target[e.spell] += 1
        if e.kind in HITS and is_enemy(e.source, e.flags) and e.dest.startswith("Player-"):
            npc_hits[e.spell][e.kind] += 1

    positions = None
    rows = []
    covered = set()
    for rule in rules:
        spell = rule["spell_id"]
        covered.add(spell)
        if rule.get("untilSpellId"):
            covered.add(rule["untilSpellId"])
        seen = by_spell.get(spell, Counter())
        needs = NEEDS.get(rule["timing"], ())
        fired = sum(seen[k] for k in needs)
        if fired and rule["timing"] == "OnCastSuccess" and rule["anchor"] == "Target":
            verdict = "yes" if with_target[spell] else "cast has no target"
            fired = with_target[spell]
        else:
            verdict = "yes" if fired else ("spell seen, other events" if seen else "not in the log")
        if rule.get("untilSpellId") and fired:
            positions = positions or Positions(events)
            touched = drop_matches(events, positions, spell, rule["untilSpellId"], rule["durationMs"],
                                   rule.get("untilRadius", DROP_CLEAR_YARDS))
            verdict += f"; {touched['matched']} of {touched['drops']} marks taken away by " \
                       f"{touched['touches']} touches"
        rows.append((rule, seen, fired, verdict))

    # Abilities each spell belongs to, through the spells the ability triggers
    owner = {}
    for ability in abilities:
        for spell in follow(data, ability.spell):
            owner.setdefault(spell, ability)
    uncovered = []
    for spell, hits in sorted(npc_hits.items(), key=lambda kv: -sum(kv[1].values())):
        if spell in covered:
            continue
        ability = owner.get(spell)
        if ability is None:
            for candidate in abilities:
                if data.name(candidate.spell) == names.get(spell):
                    ability = candidate
                    break
        if ability is None:
            why = "not in the journal"
        elif ability.rule is None:
            why = f"journal {ability.spell} {data.name(ability.spell)}: skipped, {ability.skip_reason}"
        else:
            why = f"journal {ability.spell} {data.name(ability.spell)}: has a rule on {ability.rule['spell']}, " \
                  f"this spell id is another part of it"
        uncovered.append((spell, names.get(spell, ""), hits, why))
    return rows, uncovered, names


def describe(rule):
    d = rule["dimensions"]
    shape = rule["shape"]
    if shape == "cone":
        size = f"{d[0]:g} yd, {d[1]:g} deg"
    elif shape == "line":
        size = f"{d[0]:g} yd long, {d[1]:g} yd wide"
    else:
        size = f"{d[0]:g} yd"
    return shape, size


def report_pull(lines, title, rules, events, data, abilities):
    rows, uncovered, names = check(rules, events, data, abilities)
    lines += [f"## {title}", "",
              "| Rule | Spell | Event it waits for | Shape | Size | In the log | Fired | Matches |",
              "|---|---|---|---|---|---|---|---|"]
    for rule, seen, fired, verdict in rows:
        shape, size = describe(rule)
        shown = ", ".join(f"{k.replace('SPELL_', '').lower()} {seen[k]}" for k in SHOWN if seen[k]) or "-"
        lines.append(f"| {rule['id']} | {rule['spell_id']} {names.get(rule['spell_id'], data.name(rule['spell_id']))} | "
                     f"{rule['timing']} on {rule['anchor']} | {shape} | {size} | {shown} | {fired} | {verdict} |")
    lines += ["", "Spells enemies used on players that no rule covers:", "",
              "| Spell | Name | Hits on players | Why no rule |", "|---|---|---|---|"]
    for spell, spell_name, hits, why in uncovered:
        shown = ", ".join(f"{k.replace('SPELL_', '').lower()} {v}" for k, v in hits.items())
        lines.append(f"| {spell} | {spell_name} | {shown} | {why} |")
    lines.append("")
    return rows, uncovered


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("rules")
    parser.add_argument("log")
    parser.add_argument("db2_dir", nargs="?")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    parser.add_argument("--difficulty", type=int, default=None)
    parser.add_argument("--kills", action="store_true", help="only the pulls that ended in a kill")
    parser.add_argument("--out")
    parser.add_argument("--measure-out", help="add what the log measured to this file, for build_boss_rules.py --measured")
    parser.add_argument("--wipes", action="store_true", help="measure wipes as well as kills")
    args = parser.parse_args()

    doc = json.loads(Path(args.rules).read_text(encoding="utf-8"))
    name = doc["encounterName"]
    rules = [r for r in doc["triggers"] if r["category"] == "Spell"]
    data, built = build(resolve_db2_dir(args.db2_dir, args.version), set(), [name], True, args.difficulty)
    abilities = next(iter(built.values()))

    measured = {}
    if args.measure_out and Path(args.measure_out).exists():
        measured = json.loads(Path(args.measure_out).read_text(encoding="utf-8"))
    lines = [f"# {name}: generated rules against {Path(args.log).name}", ""]
    count = 0
    number = 0
    wanted = data.encounter_difficulties(next(iter(built)))
    saved = Path(args.log).is_dir()
    for end, events in saved_pulls(Path(args.log), name, data.name) if saved else pulls(args.log, name):
        number += 1
        kill = end[5] == "1"
        if args.measure_out and (kill or args.wipes):
            found = measure(events, data, abilities)
            if int(end[3]) not in wanted:
                found["stands"] = {}
            add_measured(measured, name, found, kill, int(end[3]))
        if args.kills and not kill:
            continue
        count += 1
        report_pull(lines, f"Pull {number} (difficulty {end[3]}, {'kill' if kill else 'wipe'}, "
                           f"{int(end[6]) / 1000:.0f} s)", rules, events, data, abilities)
    if count == 0:
        lines.append(f"No pull of {name} in this log.")
    text = "\n".join(lines) + "\n"
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8", newline="\n")
        print(f"Wrote {args.out} ({count} pulls)")
    else:
        print(text)
    if args.measure_out:
        Path(args.measure_out).write_text(json.dumps(measured, indent=1), encoding="utf-8", newline="\n")
        print(f"Measured into {args.measure_out}")


if __name__ == "__main__":
    main()
