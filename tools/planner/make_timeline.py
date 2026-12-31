"""What a new plan for a boss begins with: its casts, stages, and how many each cast needs, out of a plan made from a pull.

    python tools/planner/make_timeline.py PLAN.awplan [...] --out AwowLab/data/boss_timelines

A plan from a pull says who was there and where they stood. None of that is kept: no players, no names, no spots.
"""
import argparse
import json
import pathlib
import sys

ROLES = {"tanks", "healers", "melee", "ranged", "everyone"}
TANKS = {73, 66, 104, 250, 268, 581}
MOST_OF_A_KIND = 10          # of a cast's jobs of one kind; more is a crowd, and one spot is enough for that
CAST_KEEPS = ("id", "by", "spell", "name", "at", "seconds", "shows", "radius", "goes", "hits", "width", "arc", "length", "rays", "nth")
JOB_KEEPS = ("id", "does", "name", "cast", "whoever", "debuff", "lasts", "rest")


def listed(names):
    return [names] if isinstance(names, str) else names


def number(moment):
    if not isinstance(moment, (int, float)):
        raise SystemExit(f"a cast or stage is tied to another one: {moment}")
    return moment


def timeline(plan):
    specs = {p["id"]: p["spec"] for p in plan["players"]}
    enemies = {e["id"] for e in plan["enemies"]}
    assigned = plan.get("assigned", {})
    kinds = {}
    for job in plan.get("jobs", []):
        kinds.setdefault((job["cast"], job["does"], job.get("name", "")), []).append(job)
    # A debuff that only ever tanks had is the tanks'
    had = {}
    spell = {c["id"]: c["spell"] for c in plan["casts"]}
    for job in plan.get("jobs", []):
        had.setdefault((spell[job["cast"]], job["does"], job.get("name", "")), set()).update(listed(assigned.get(job["id"], [])))
    jobs, whose, gone = [], {}, set()
    for kind in kinds.values():
        for i, job in enumerate(kind):
            if i >= (1 if len(kind) > MOST_OF_A_KIND else len(kind)):
                gone.add(job["id"])
                continue
            kept = {k: job[k] for k in JOB_KEEPS if k in job}
            who = [w for w in listed(assigned.get(job["id"], [])) if w in enemies or w == "everyone"]
            if who:
                whose[job["id"]] = who
            elif not kept.get("whoever") and job["does"] == "debuff":
                them = had[(spell[job["cast"]], job["does"], job.get("name", ""))]
                kept["whoever"] = ["tanks"] if them and all(specs.get(p) in TANKS for p in them) else ["healers", "melee", "ranged"]
            if any(w not in ROLES for w in listed(kept.get("whoever", []))):
                raise SystemExit(f"{job['id']} is for {kept['whoever']}, which only that raid has")
            jobs.append(kept)
    casts = []
    for cast in plan["casts"]:
        number(cast["at"])
        one = {k: cast[k] for k in CAST_KEEPS if k in cast}
        target = [t for t in listed(cast.get("target", [])) if isinstance(t, str) and t not in gone and t not in specs]
        if target:
            one["target"] = target
        casts.append(one)
    held = [{k: e[k] for k in ("id", "name", "npc", "boss", "friend", "at", "from", "until") if k in e} for e in plan["enemies"]]
    for enemy in held:
        if enemy.get("boss") and enemy["id"] == "boss":
            enemy.pop("from", None)
            enemy.pop("until", None)
            enemy.pop("name", None)       # the app has its own, and a log may call it something else
    stages = [{k: s[k] for k in ("name", "phase", "at", "room", "map") if k in s} for s in plan.get("stages", [])]
    for stage in stages:
        number(stage["at"])
        if stage["name"].startswith("progress."):
            raise SystemExit("a stage has no name")
    made = {k: plan[k] for k in ("format", "encounter", "difficulty", "seconds", "map", "middle") if k in plan}
    made.update(encounterName="Boss", stages=stages, players=[], enemies=held, casts=casts, jobs=jobs, assigned=whose, between={})
    return {k: v for k, v in made.items() if v or k in ("players", "between")}


def main():
    ask = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument("plans", nargs="+", type=pathlib.Path)
    ask.add_argument("--out", type=pathlib.Path, required=True)
    given = ask.parse_args()
    given.out.mkdir(parents=True, exist_ok=True)
    for file in given.plans:
        plan = json.loads(file.read_text(encoding="utf-8"))
        if len(plan["casts"]) * 60 < plan["seconds"]:
            print(file, "is left out: it has", len(plan["casts"]), "casts in", round(plan["seconds"]), "seconds")
            continue
        made = timeline(plan)
        text = json.dumps(made, ensure_ascii=False, separators=(",", ":"))
        for player in plan["players"]:
            if len(player.get("name", "")) > 2 and json.dumps(player["name"], ensure_ascii=False) in text:
                raise SystemExit(f"{file}: a player's name is left in it")
        (given.out / f"{plan['encounter']}-{plan['difficulty']}.awplan").write_text(text + "\n", encoding="utf-8", newline="\n")
        print(plan["encounter"], plan["difficulty"], round(plan["seconds"]), "s,", len(made["casts"]), "casts,", len(made.get("jobs", [])), "jobs,", len(text), "bytes")


if __name__ == "__main__":
    sys.exit(main())
