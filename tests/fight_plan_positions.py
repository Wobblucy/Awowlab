"""Where everybody in a plan stands, worked out a second time, for fight_plan_tests.cpp to hold PlanFight.cpp to.

usage: fight_plan_positions.py [plan.awplan ...]
Writes a .csv beside each plan: seconds, id, yards east, yards north. Without plans it does those in fixtures/plans.

Written apart from PlanFight.cpp and to be kept so: when the two differ, one of them has the rules wrong. It takes plans
as they are; whether one is allowed is for FightPlan.cpp to say.
"""
import glob
import json
import math
import os
import sys

STEP = 0.1
SIZES = {"stack": 2.5, "spread": 12, "line": 20, "ring": 15}
ROLES = {"tanks": (250, 268, 73, 66, 104, 581), "healers": (65, 264, 256, 257, 1468, 105, 270),
         "melee": (71, 72, 259, 260, 261, 577, 70, 251, 252, 103, 269, 263, 255),
         "ranged": (62, 63, 64, 253, 254, 258, 262, 265, 266, 267, 102, 1467, 1473, 1480)}


def as_list(names):
    return names if isinstance(names, list) else [names]


def seconds_of(plan, moment):
    seconds = 0
    while isinstance(moment, dict):
        seconds += moment.get("plus", 0)
        moment = next(c for c in plan["casts"] if c.get("id") == moment["cast"])["at"]
    return seconds + moment


def people_of(plan, name, seconds):
    """Who is behind a group's or a job's name at that time, None for somebody's own name"""
    versions = [(-1, plan["groups"][name])] if name in plan.get("groups", {}) else []
    versions += [(seconds_of(plan, s["at"]), s["groups"][name]) for s in plan.get("stages", []) if name in s.get("groups", {})]
    if versions:
        begun = [people for at, people in versions if at <= seconds + 1e-6]
        return begun[-1] if begun else versions[0][1]
    if any(job["id"] == name for job in plan.get("jobs", [])):
        return plan.get("assigned", {}).get(name, [])
    if name == "everyone" or name in ROLES:
        return [p["id"] for p in plan["players"] if name == "everyone" or p["spec"] in ROLES[name]]
    return None


def members_of(plan, names, seconds):
    ids = []
    for name in as_list(names):
        people = people_of(plan, name, seconds)
        found = [name] if people is None or name in as_list(people) else members_of(plan, people, seconds)
        ids += [one for one in found if one not in ids]
    return ids


def in_shape(move, k, n):
    if n < 2:
        return 0.0, 0.0
    if k < len(move.get("places", [])):
        return move["places"][k]
    shape = move.get("shape", "stack")
    size, turn = move.get("size", SIZES[shape]), math.radians(move.get("turn", 0))
    if shape == "line":
        along = (k / (n - 1) - 0.5) * size
        return along * math.sin(turn), along * math.cos(turn)
    if shape == "ring":
        angle, out = turn + 2 * math.pi * k / n, size
    else:
        angle, out = k * 2.399963, size * math.sqrt((k + 0.5) / n)
    return out * math.sin(angle), out * math.cos(angle)


def chance_of(text):
    value = 2166136261
    for byte in text.encode("utf-8"):
        value = (value ^ byte) * 16777619 & 0xFFFFFFFF
    value = (value ^ value >> 15) * 0x2C1B3C6D & 0xFFFFFFFF
    return (value ^ value >> 12) / 4294967296


def earliness(who, number):
    """How early each of them is, from 0 to 1"""
    if len(who) < 2:
        return [0.0] * len(who)
    chances = [chance_of(f"{one}/{number}") for one in who]
    least, most = min(chances), max(chances)
    return [(c - least) / (most - least) if most > least else 0.0 for c in chances]


class Fight:
    def __init__(self, plan):
        self.plan, self.end = plan, plan["seconds"]
        self.steps = math.ceil(self.end / STEP)
        self.start, self.gone, self.orders = {}, {}, {}
        for enemy in plan["enemies"]:
            until = seconds_of(plan, enemy["until"]) if "until" in enemy else self.end + 1
            self.add(enemy["id"], enemy.get("at", (0, 0)), [(-1, seconds_of(plan, enemy.get("from", 0))), (until, self.end + 2)])
        for k, player in enumerate(plan["players"]):
            east, north = in_shape({"shape": "spread", "size": 10}, k, len(plan["players"]))
            self.add(player["id"], (east, north - 20), [])
        for death in plan.get("deaths", []):
            back = seconds_of(plan, death["back"]) if "back" in death else self.end + 1
            self.gone[death["who"]].append((seconds_of(plan, death["at"]), back))
        self.numbers = {one: k for k, one in enumerate(self.start)}
        moves = [(seconds_of(plan, m["by"] if "by" in m else m["at"]), i, m) for i, m in enumerate(plan.get("moves", []))]
        self.walk()
        for due, i, move in sorted(moves, key=lambda m: m[:2]):
            self.give_out(due, i, move)
            self.walk()

    def add(self, one, at, gone):
        self.start[one], self.gone[one], self.orders[one] = tuple(at), gone, []

    def order_at(self, one, t):
        begun = [o for o in self.orders[one] if o["at"] <= t]
        held = [o for o in begun if "until" in o["move"] and t < o["until"]]
        if held:
            return held[-1]
        # Nobody walks back unless told to: they are where the latest one left them
        left = [o for o in begun if not ("until" in o["move"] and o["move"].get("back"))]
        return max(enumerate(left), key=lambda o: (o[1]["due"], "until" in o[1]["move"], o[0]))[1] if left else None

    def target(self, one, order, where):
        """Where an order sends somebody, with everybody else where `where` has them; None: where they are"""
        to = order["move"]["to"]
        if not isinstance(to, list):
            unit, to = (to, (0, 0)) if isinstance(to, str) else (to["unit"], to.get("plus", (0, 0)))
            if unit == one:
                return None
            to = to[0] + where(unit)[0], to[1] + where(unit)[1]
        return to[0] + order["place"][0], to[1] + order["place"][1]

    def walk(self):
        """Everybody's place at each step, with the orders there are"""
        now, self.been = dict(self.start), []
        for i in range(self.steps + 1):
            t = min(i * STEP, self.end)
            for one in now:
                order = self.order_at(one, t)
                if not order or any(a <= t < b for a, b in self.gone[one]):
                    continue
                goal = self.target(one, order, now.get)
                if not goal:
                    continue
                left, stride = math.dist(now[one], goal), order["move"].get("speed", 7) * STEP
                part = 1 if i == 0 or left <= stride else stride / left
                now[one] = tuple(a + (b - a) * part for a, b in zip(now[one], goal))
            self.been.append(dict(now))

    def where(self, one, t):
        before = min(max(math.floor(t / STEP + 1e-4), 0), self.steps)
        a, b = self.been[before][one], self.been[min(before + 1, self.steps)][one]
        part = min(max(t / STEP - before, 0), 1)
        return a[0] + (b[0] - a[0]) * part, a[1] + (b[1] - a[1]) * part

    def way(self, one, order, t):
        """Seconds from where they are at `t` to where they are sent"""
        there_by = "by" in order["move"]

        def seen(unit):   # of two, the later one in the plan sees the other a moment ago
            return self.where(unit, (round((order["due"] if there_by else t) / STEP) - (self.numbers[unit] > self.numbers[one])) * STEP)

        goal = self.target(one, order, seen)
        return math.dist(self.where(one, t), goal) / order["move"].get("speed", 7) if goal else 0

    def give_out(self, due, i, move):
        who = members_of(self.plan, move["who"], due)
        spread = move.get("spread", 0)
        new = []
        for k, (one, early) in enumerate(zip(who, earliness(who, move.get("number", i if spread else 0)))):
            order = {"move": move, "due": due, "place": in_shape(move, k, len(who)), "at": due, "there": due,
                     "until": seconds_of(self.plan, move["until"]) + spread * early if "until" in move else self.end + 1}
            if due <= STEP / 2:
                order["at"] = 0 if "by" in move else due
            elif "by" not in move:
                order["at"] = due + spread * early
                order["there"] = order["at"] + self.way(one, order, order["at"])
            else:
                free = max([0] + [o["until"] if "until" in o["move"] and "until" not in move else o["there"]
                                  for o in self.orders[one] if o["due"] < due - STEP / 2])
                if free < due:
                    there = max(due - spread * early, free)
                    tries = range(math.floor(there / STEP + 1e-6), -1, -1)
                    leave = next((s for s in tries if s * STEP < free - 1e-6 or
                                  s * STEP + self.way(one, order, s * STEP) <= there + STEP / 2), -1)
                    if leave * STEP < free - 1e-6:
                        leave = math.floor(free / STEP + 0.5)
                    if any(o["due"] <= STEP / 2 for o in self.orders[one]):   # they are seen where they stood at the start
                        leave = max(leave, 1)
                    order["at"] = leave * STEP
                order["there"] = order["at"] + self.way(one, order, order["at"])
            new.append((one, order))
        for one, order in new:
            for before in self.orders[one]:   # they turn to this one, wherever they are by then
                if ("until" in before["move"]) == ("until" in move):
                    before["at"], before["there"] = min(before["at"], order["at"]), min(before["there"], order["at"])
            self.orders[one] = sorted(self.orders[one] + [order], key=lambda o: o["at"])


def main():
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures", "plans")
    for path in sys.argv[1:] or glob.glob(os.path.join(here, "*.awplan")):
        with open(path, encoding="utf-8") as file:
            fight = Fight(json.load(file))
        with open(os.path.splitext(path)[0] + ".csv", "w", encoding="utf-8", newline="\n") as out:
            for i in range(0, fight.steps + 1, 20):
                for one, (east, north) in fight.been[i].items():
                    out.write(f"{i * STEP:.1f},{one},{east:.3f},{north:.3f}\n")


if __name__ == "__main__":
    main()
