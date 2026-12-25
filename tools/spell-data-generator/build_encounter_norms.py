#!/usr/bin/env python3
"""Writes AwowLab/data/encounter_norms.json: how often each enemy spell hits
players in kills, which the progress report compares a raid's pulls with.

    python build_encounter_norms.py fetch WORK --encounters 3470,3445,...
    python build_encounter_norms.py build WORK

`fetch` asks WarcraftLogs, through the app's own sign-in, for up to 15 kills
of every encounter on Mythic and Heroic, each from another guild, and keeps
of each kill only who was hit by what and when: no names. It leaves out kills
it already has, so it can be stopped and run again. It needs a debug build with
the tests, signed in to WarcraftLogs, and spends about 4 points a kill.

`build` puts the kills in WORK/kills together and needs no connection.
"""

import argparse
import gzip
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
from collections import Counter, defaultdict
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
BUILD = REPO / "out" / "build" / "x64-debug"
OUTPUT = REPO / "AwowLab" / "data" / "encounter_norms.json"
HINTS = [REPO / "AwowLab" / "data" / name for name in ("boss_spell_hints_12.1.json", "boss_spell_hints_12.2.json")]

GAME_DIFFICULTY = {5: 16, 4: 15}  # WarcraftLogs' number to the combat log's
KILLS = 15
FEWEST_KILLS = 8
MOST_POINTS = 5000                # of the hour's allowance
MARKS = {"begincast": "start", "cast": "cast", "applybuff": "gained", "removebuff": "lost"}

# How a raid note for Northern Sky Raid Tools counts a boss's phases, next to the
# app's own. An entry without "ph" starts the next phase every time; an empty
# list means the note counts from the pull. Measured on the kills: each start is
# within about a second of where notes put the abilities that follow it.
NOTE_PHASES = {
    3379: [], 3420: [], 3421: [], 3455: [], 3492: [],
    3429: [{"ph": 2, "on": "cast", "spell": 1288624},
           {"ph": 2.5, "on": "cast", "spell": 1304028, "shiftMs": 3200},
           {"ph": 3, "on": "gained", "spell": 1289798, "shiftMs": 2700}],
    3445: [{"on": "gained", "spell": 1284503}],
    3470: [{"ph": 1.5, "on": "gained", "spell": 1289683},
           {"ph": 1.75, "on": "start", "spell": 1292248, "time": 2},
           {"ph": 2, "on": "gained", "spell": 1290003}],
    3497: [{"on": "cast", "spell": spell, "shiftMs": 2200} for spell in (1297022, 1296975, 1297024)],
    3513: [{"ph": 2, "on": "cast", "spell": 1301479}],
}

NOTE = ("How often each enemy spell hit players in other guilds' kills. hit: share of non-tanks hit at least once, "
        "of tanks, of kills where it hit any non-tank, and how much of the raid it hit at once. perMin: hits a minute "
        "for non-tanks by phase, middle, upper quarter, upper tenth. soak: players are meant to be hit. note: "
        "how raid notes count the phases.")


# --- WarcraftLogs ------------------------------------------------------------------

def ask(query):
    """One query through the app's own session (tests/parity, "[rawquery]")."""
    exe = BUILD / "tests" / "Debug" / "parity_tests.exe"
    with tempfile.TemporaryDirectory(prefix="awowlab_norms_") as folder:
        env = dict(os.environ, AWL_WCL_RAW_QUERY=query, TEMP=folder, TMP=folder)
        run = subprocess.run([str(exe), "[rawquery]"], cwd=BUILD / "AwowLab" / "Debug", env=env, capture_output=True,
                             timeout=120)
        reply = Path(folder) / "awowlab_point_cost" / "raw_query.json"
        if run.returncode or not reply.exists():
            raise RuntimeError(run.stdout.decode("utf-8", "replace")[-400:])
        data = json.loads(reply.read_text(encoding="utf-8"))
    if "errors" in data:
        raise RuntimeError(str(data["errors"])[:400])
    return data["data"]


def pick_kills(encounters):
    """(encounter, difficulty, report, fight): quick kills and ordinary ones, a guild once each."""
    out = []
    for difficulty in GAME_DIFFICULTY:
        world = ask("query { worldData { " + " ".join(
            f"e{e}: encounter(id: {e}) {{ a: fightRankings(difficulty: {difficulty}, page: 1) "
            f"b: fightRankings(difficulty: {difficulty}, page: 6) }}" for e in encounters) + " } }")["worldData"]
        for e in encounters:
            quick, usual = ((world[f"e{e}"][page] or {}).get("rankings") or [] for page in "ab")
            guilds = set()
            for r in usual[:14] + quick[-14:] + usual[14:]:
                guild = (r.get("guild") or {}).get("id")
                if len(guilds) < KILLS and guild and guild not in guilds:
                    guilds.add(guild)
                    out.append((e, difficulty, r["report"]["code"], r["report"]["fightID"]))
    return out


def events(kind, fight, extra="", start=0):
    return (f"events(dataType:{kind},startTime:{start},endTime:99999999999,{extra}fightIDs:[{fight}],limit:10000)"
            "{data nextPageTimestamp}")


def fetch_kill(encounter, difficulty, code, fight):
    def report(body):
        r = ask(f'query {{ rateLimitData{{pointsSpentThisHour}} reportData {{ report(code:"{code}") {{ {body} }} }} }}')
        return r["rateLimitData"]["pointsSpentThisHour"], r["reportData"]["report"]

    enemies = 'filterExpression:"source.disposition=\\"enemy\\"",'
    points, r = report(
        f"fights(fightIDs:[{fight}]){{startTime endTime friendlyPlayers phaseTransitions{{id startTime}}}} "
        "masterData{abilities{gameID name}} "
        f"playerDetails(fightIDs:[{fight}]) d:" + events("DamageTaken", fight, enemies) +
        " c:" + events("Casts", fight, "hostilityType:Enemies,") + " u:" + events("Buffs", fight, "hostilityType:Enemies,"))
    info = r["fights"][0]
    start = info["startTime"]
    damage, page = r["d"]["data"], r["d"]["nextPageTimestamp"]
    while page:
        points, more = report(events("DamageTaken", fight, enemies, page))
        damage += more["events"]["data"]
        page = more["events"]["nextPageTimestamp"]
    details = r["playerDetails"]
    details = details["data"]["playerDetails"] if "data" in details else details
    role = {p["id"]: kind for kind in ("tanks", "healers", "dps") for p in details.get(kind) or []}
    hits = defaultdict(lambda: defaultdict(list))
    for e in damage:
        if e["type"] == "damage" and e["targetID"] in role and (e.get("amount", 0) > 0 or e.get("absorbed", 0) > 0):
            hits[e["abilityGameID"]][e["targetID"]].append(e["timestamp"] - start)
    marks = defaultdict(list)
    for e in r["c"]["data"] + r["u"]["data"]:
        if e["type"] in MARKS:
            marks[e["type"], e["abilityGameID"]].append(e["timestamp"] - start)
    return points, {
        "enc": encounter, "dif": difficulty, "len": info["endTime"] - start,
        "phases": [(p["id"], p["startTime"] - start) for p in info["phaseTransitions"] or []],
        "role": {k: v for k, v in role.items() if k in info["friendlyPlayers"]},
        "hits": hits,
        "marks": [(kind, spell, 0, times[:6]) for (kind, spell), times in marks.items()],
    }


def fetch(work, encounters):
    kills = work / "kills"
    kills.mkdir(parents=True, exist_ok=True)
    chosen = pick_kills(encounters)
    # The phases' names, for how raiders count them
    first = {}
    for e, _, code, _ in chosen:
        first.setdefault(e, code)
    names = ask("query{reportData{" + " ".join(
        f'e{e}:report(code:"{code}"){{phases{{encounterID phases{{id name isIntermission}}}}}}' for e, code in first.items())
        + "} worldData{" + " ".join(f"e{e}:encounter(id:{e}){{name}}" for e in encounters) + "}}")
    about = {}
    for e in encounters:
        listed = (names["reportData"].get(f"e{e}") or {}).get("phases") or []
        about[str(e)] = {"name": names["worldData"][f"e{e}"]["name"],
                         "phases": [p for x in listed if x["encounterID"] == e for p in x["phases"]]}
    (work / "encounters.json").write_text(json.dumps(about, ensure_ascii=False, indent=1), encoding="utf-8")
    began = time.time()
    for n, (e, difficulty, code, fight) in enumerate(chosen, 1):
        file = kills / f"{e}_{difficulty}_{code}_{fight}.json.gz"
        if file.exists():
            continue
        try:
            points, kill = fetch_kill(e, difficulty, code, fight)
        except (RuntimeError, subprocess.TimeoutExpired) as error:
            print(f"{n}/{len(chosen)} {e} on {difficulty} failed: {str(error)[:200]!r}", flush=True)
            continue
        with gzip.open(file, "wt", encoding="utf-8") as out:
            json.dump(kill, out)
        print(f"{n}/{len(chosen)} {e} on {difficulty}, {points} points this hour, {time.time() - began:.0f} s", flush=True)
        if points > MOST_POINTS:
            print("Stopped to leave points for the app; run it again in an hour")
            return


# --- Putting the kills together ----------------------------------------------------

def phase_rules(kills):
    """What starts each phase: the enemy cast or effect that is there in the
    kills every time and always as far from the phase's start."""
    rules = []
    for phase in sorted({p[0] for k in kills for p in k["phases"]}):
        seen = []
        for k in kills:
            starts = [p[1] for i, p in enumerate(k["phases"]) if p[0] == phase and i > 0]
            if starts:
                seen.append((k, starts))
        if len(seen) < 0.5 * len(kills):
            continue
        returns = any(len(starts) > 1 for _, starts in seen)
        gaps = defaultdict(list)
        for k, starts in seen:
            for kind, spell, _, times in k["marks"]:
                times = sorted(times)
                if len(times) == len(starts):
                    gaps[MARKS[kind], spell, True].append([a - b for a, b in zip(times, starts)])
                if not returns:
                    gaps[MARKS[kind], spell, False].append([times[0] - starts[0]])
        best = []
        for (kind, spell, every), found in gaps.items():
            if len(found) < 0.95 * len(seen):
                continue
            each = [g for gap in found for g in gap]
            usual = statistics.median(each)
            if abs(usual) > 12000:
                continue
            worst = max(abs(g - usual) for g in each)
            order = ["start", "cast", "gained", "lost"].index(kind)
            best.append((round(worst / 250), not every, round(abs(usual) / 250), 1 if order else 0, order, spell,
                         round(usual), worst, kind, every))
        best.sort()
        if best and best[0][7] < 2500:
            _, _, _, _, _, spell, usual, _, kind, every = best[0]
            rules.append({"phase": phase, "on": kind, "spell": spell, "shiftMs": -usual, **({} if every else {"first": True})})
    return rules


def phases_of(kill, rules):
    """The kill's phases by the rules, as the app finds them."""
    starts = set()
    for rule in rules:
        for kind, spell, _, times in kill["marks"]:
            if MARKS[kind] == rule["on"] and spell == rule["spell"]:
                times = sorted(times)[:1] if rule.get("first") else times
                starts.update((max(0, t + rule["shiftMs"]), rule["phase"]) for t in times)
    out = [(1, 0)]
    for at, phase in sorted(starts):
        if phase != out[-1][0]:
            out.append((phase, at))
    ends = [at for _, at in out[1:]] + [kill["len"]]
    return [(phase, at, end) for (phase, at), end in zip(out, ends)]


def usual_width(hits, players):
    """How much of the raid one wave of a spell hit, usually."""
    landed = sorted((t, p) for p, times in hits.items() for t in times)
    shares = []
    i = 0
    while i < len(landed):
        start, struck = landed[i][0], set()
        while i < len(landed) and landed[i][0] - start <= 1500:
            struck.add(landed[i][1])
            i += 1
        shares.append(len(struck) / players)
    return statistics.median(shares)


def upper(values, share):
    return sorted(values)[min(len(values) - 1, int(len(values) * share))]


def soaks():
    """Spells whose journal text or name says players are to be hit."""
    out = set()
    for file in HINTS:
        hints = json.loads(file.read_text(encoding="utf-8"))
        role = {int(k): v["role"] for k, v in hints["spells"].items()}
        for abilities in hints.get("abilities", {}).values():
            for a in abilities:
                if a.get("of") in role:
                    role.setdefault(a["spell"], role[a["of"]])
        out |= {spell for spell, r in role.items() if r == "soak"}
    return out


def difficulty_norm(kills, soak):
    rules = phase_rules(kills)
    non_tanks = sum(r != "tanks" for k in kills for r in k["role"].values())
    tanks = sum(r == "tanks" for k in kills for r in k["role"].values())
    spells = {}
    spans = [phases_of(k, rules) for k in kills]
    for spell in sorted({s for k in kills for s in k["hits"]}, key=int):
        hit_others = hit_tanks = seen = 0
        wide, rate = [], defaultdict(list)
        for k, phases in zip(kills, spans):
            minutes = defaultdict(float)
            for phase, start, end in phases:
                minutes[phase] += (end - start) / 60000
            hits = {p: t for p, t in k["hits"].get(spell, {}).items() if p in k["role"]}
            seen += any(k["role"][p] != "tanks" for p in hits)
            if hits:
                wide.append(usual_width(hits, len(k["role"])))
            for p, role in k["role"].items():
                if role == "tanks":
                    hit_tanks += p in hits
                    continue
                hit_others += p in hits
                for phase, long in minutes.items():
                    if long > 0.4:
                        count = sum(any(a <= t < z for q, a, z in phases if q == phase) for t in hits.get(p, []))
                        rate[phase].append(count / long)
        if not wide:
            continue
        spells[spell] = {"hit": [round(hit_others / non_tanks, 2), round(hit_tanks / max(tanks, 1), 2),
                                 round(seen / len(kills), 2), round(statistics.median(wide), 2)]}
        if int(spell) in soak:
            spells[spell]["soak"] = True
        by_phase = {str(phase): [round(upper(v, share), 1) for share in (0.5, 0.75, 0.9)]
                    for phase, v in sorted(rate.items()) if upper(v, 0.9) > 0}
        if by_phase:
            spells[spell]["perMin"] = by_phase
    out = {"kills": len(kills), "lengthSec": round(statistics.median(k["len"] for k in kills) / 1000), "phases": rules}
    if any(len({p[0] for p in k["phases"]}) < len(k["phases"]) for k in kills):
        out["repeat"] = True
    return out, spells


def stages_of(phases):
    out, stages, intermissions = [], 0, 0
    for p in phases:
        if p["isIntermission"]:
            intermissions += 1
            out.append({"phase": p["id"], "number": intermissions, "intermission": True})
        else:
            stages += 1
            out.append({"phase": p["id"], "number": stages})
    return out


def build(work):
    about = json.loads((work / "encounters.json").read_text(encoding="utf-8"))
    kills = defaultdict(list)
    for file in sorted((work / "kills").glob("*.json.gz")):
        with gzip.open(file, "rt", encoding="utf-8") as f:
            kill = json.load(f)
        kills[kill["enc"], kill["dif"]].append(kill)
    soak = soaks()
    encounters = {}
    for (encounter, difficulty), found in sorted(kills.items()):
        if len(found) < FEWEST_KILLS:
            print(f"{encounter} on {difficulty}: only {len(found)} kills, left out")
            continue
        norm, spells = difficulty_norm(found, soak)
        info = about[str(encounter)]
        if stages := stages_of(info["phases"]):
            norm["stages"] = stages
        norm["spells"] = spells
        entry = encounters.setdefault(str(encounter), {"name": info["name"], "difficulties": {}})
        if encounter in NOTE_PHASES:
            entry["note"] = NOTE_PHASES[encounter]
        entry["difficulties"][str(GAME_DIFFICULTY[difficulty])] = norm
        known = {r["phase"] for r in norm["phases"]}
        missing = [s["phase"] for s in norm.get("stages", []) if s["phase"] not in known and s["phase"] != 1]
        print(f"{info['name']} on {difficulty}: {len(found)} kills, {len(spells)} spells" +
              (f", nothing marks phase {missing}" if missing else ""))
    OUTPUT.write_text(json.dumps({"_note": NOTE, "encounters": encounters}, ensure_ascii=False, separators=(",", ":")),
                      encoding="utf-8")
    print(f"{OUTPUT}: {OUTPUT.stat().st_size // 1024} KB")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("step", choices=("fetch", "build"))
    parser.add_argument("work", type=Path, help="folder for what WarcraftLogs answered")
    parser.add_argument("--encounters", default="", help="encounter ids for fetch, with commas between")
    args = parser.parse_args()
    if args.step == "build":
        build(args.work)
    elif not args.encounters:
        parser.error("fetch needs --encounters")
    else:
        fetch(args.work, [int(e) for e in args.encounters.split(",")])


if __name__ == "__main__":
    main()
