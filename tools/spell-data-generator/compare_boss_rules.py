#!/usr/bin/env python3
"""
Compare generated boss map rules with the hand-made ones in data/triggers.

For every boss that has a hand-made rule file, the rules build_boss_rules.py
makes for it are matched against the hand-made ones, ability by ability:

  matched          same ability, same shape, size close, same kind of event
  size differs     same shape, size off by more than the allowance
  shape differs    the ability is covered with another shape
  event differs    same shape and size, drawn by another kind of event
  only hand-made   no generated rule for the ability
  only generated   a generated rule no hand-made one covers

A hand-made rule and a generated one are the same ability when they name the
same spell, the same spell name, or when one spell triggers the other.

Close, for a boss: every hand-made spell rule's ability is generated with the
same shape, a size within 20% or 2 yards, and the same kind of event.
Actor rules (an add spawning, dying or followed) are not spells and are
listed apart; the journal has nothing to make them from.

Usage:
  python compare_boss_rules.py [db2_folder] [--version 12.1] --out <report.md>
         [--triggers AwowLab/data/triggers] [--no-restrictions]
"""

import argparse
import json
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from build_boss_rules import REPO, build, file_name, follow
from db2_layouts import DEFAULT_VERSION, resolve_db2_dir

SIZE_SHARE = 0.20
SIZE_YARDS = 2.0
ANGLE_DEGREES = 15.0

EVENT_KIND = {
    "OnCastSuccess": "cast", "OnCastStart": "cast", "DuringCast": "cast",
    "OnDamage": "damage", "OnDamageTaken": "damage",
    "OnDebuffApplied": "debuff", "DuringDebuff": "debuff", "OnDebuffEnd": "debuff",
    "OnBuffApplied": "buff", "DuringBuff": "buff", "OnBuffEnd": "buff",
    "Fixate": "tether", "Tether": "tether",
}
# Shapes that draw the same thing: a star is a circle with rays
SAME_SHAPE = {"star": "circle", "rectangle": "line"}


def shape_family(shape):
    return SAME_SHAPE.get(shape, shape)


def size_close(a, b):
    return abs(a - b) <= max(SIZE_YARDS, SIZE_SHARE * max(a, b))


def main_size(rule):
    """The size players read off the map: radius, or length"""
    d = rule["dimensions"]
    if rule["shape"] == "rectangle":
        return max(d[0], d[1])
    return d[0]


def related_spells(data, ability):
    """Every spell id one ability can show up as in a log"""
    spells = set(follow(data, ability.spell))
    if ability.rule:
        spells.add(ability.rule["spell"])
    return spells


def compare_boss(data, abilities, hand_rules):
    by_spell = {}
    by_name = defaultdict(list)
    for ability in abilities:
        for spell in related_spells(data, ability):
            by_spell.setdefault(spell, ability)
        by_name[data.name(ability.spell)].append(ability)

    rows = []
    used = set()
    hand_abilities = {}
    actors = []
    for rule in hand_rules:
        if rule["category"] != "Spell" or not rule["spell_id"]:
            actors.append(rule)
            continue
        spell = rule["spell_id"]
        ability = by_spell.get(spell)
        if ability is None:
            for candidate in by_name.get(data.name(spell), []):
                ability = candidate
                break
        key = ability.spell if ability else f"hand:{data.name(spell) or spell}"
        hand_abilities.setdefault(key, []).append(rule)
        rows.append((rule, ability))
        if ability:
            used.add(ability.spell)

    results = []
    for rule, ability in rows:
        results.append(judge(data, rule, ability))
    only_generated = [a for a in abilities if a.rule and a.spell not in used]

    # A boss is close when each hand-made ability has at least one matched rule
    best = {}
    for result in results:
        key = result["key"]
        rank = ["matched", "event differs", "size differs", "shape differs", "skipped", "only hand-made"].index(result["status"])
        if key not in best or rank < best[key][0]:
            best[key] = (rank, result)
    return results, best, only_generated, actors


def judge(data, hand, ability):
    name = data.name(hand["spell_id"]) or str(hand["spell_id"])
    out = {"hand": hand, "ability": ability, "name": name,
           "key": ability.spell if ability else f"hand:{name}"}
    if ability is None:
        out.update(status="only hand-made", note="no journal ability uses this spell or name")
        return out
    gen = ability.rule
    if gen is None:
        out.update(status="skipped", note=f"generator skipped it: {ability.skip_reason}")
        return out
    out["gen"] = gen
    hs, gs = shape_family(hand["shape"]), shape_family(gen["shape"])
    h_size, g_size = main_size(hand), gen["dimensions"][0]
    notes = []
    if hs != gs:
        out.update(status="shape differs", note=f"hand {hand['shape']} {h_size:g} yd, generated {gen['shape']} {g_size:g} yd")
        return out
    # A tether runs from its source to the player, so its length is not a size
    tethers = EVENT_KIND.get(hand["timing"]) == "tether" and EVENT_KIND.get(gen["timing"]) == "tether"
    size_ok = tethers or size_close(h_size, g_size)
    if hs == "cone":
        angle_ok = abs(hand["dimensions"][1] - gen["dimensions"][1]) <= ANGLE_DEGREES
        if not angle_ok:
            notes.append(f"angle {hand['dimensions'][1]:g} vs {gen['dimensions'][1]:g}")
        size_ok = size_ok and angle_ok
    if not tethers and not size_close(h_size, g_size):
        notes.insert(0, f"size {h_size:g} vs {g_size:g} yd ({g_size - h_size:+g})")
    event_ok = EVENT_KIND.get(hand["timing"], hand["timing"]) == EVENT_KIND.get(gen["timing"], gen["timing"])
    if not event_ok:
        notes.append(f"event {hand['timing']} vs {gen['timing']}")
    if hs == "cone" and abs(abs(hand.get("facingOffset_deg", 0.0)) - abs(gen.get("facing", 0.0))) > 90:
        notes.append(f"faces {hand.get('facingOffset_deg', 0.0):g} vs {gen.get('facing', 0.0):g} deg")
        size_ok = False
    if hand["anchor"].replace("Facing", "") != gen["anchor"].replace("Facing", ""):
        notes.append(f"anchor {hand['anchor']} vs {gen['anchor']}")
    if not size_ok:
        status = "size differs"
    elif not event_ok:
        status = "event differs"
    else:
        status = "matched"
    out.update(status=status, note="; ".join(notes))
    return out


def describe(rule):
    d = rule["dimensions"]
    shape = rule["shape"]
    if shape == "cone":
        size = f"{d[0]:g} yd {d[1]:g} deg"
    elif shape in ("line", "rectangle"):
        size = f"{d[0]:g} x {d[1]:g} yd"
    elif shape == "donut":
        size = f"{d[1]:g}-{d[0]:g} yd"
    else:
        size = f"{d[0]:g} yd"
    return f"{shape} {size}, {rule['timing']} on {rule['anchor']}"


def report(data, compared, used_restrictions):
    lines = ["# Generated boss rules against the hand-made ones", ""]
    lines += [f"Generated from the journal and spell tables{' with' if used_restrictions else ' without'} "
              "spelltargetrestrictions (cone angles, line widths).", "",
              "Close means: every hand-made spell ability is generated with the same shape, a size within "
              f"{int(SIZE_SHARE * 100)}% or {SIZE_YARDS:g} yd (cone angle within {ANGLE_DEGREES:g} degrees), "
              "and the same kind of event (cast, damage, debuff, buff, tether). Actor rules are listed but not "
              "counted: the journal has nothing to make them from.", ""]
    summary = ["| Boss | Hand-made abilities | Matched | Size | Shape | Event | Skipped | Missing | Only generated | Verdict |",
               "|---|---|---|---|---|---|---|---|---|---|"]
    body = []
    for name, (results, best, only_generated, actors) in compared.items():
        counts = defaultdict(int)
        for rank, result in best.values():
            counts[result["status"]] += 1
        total = len(best)
        verdict = "close" if total and counts["matched"] == total else "not close"
        summary.append(f"| {name} | {total} | {counts['matched']} | {counts['size differs']} | {counts['shape differs']} | "
                       f"{counts['event differs']} | {counts['skipped']} | {counts['only hand-made']} | "
                       f"{len(only_generated)} | {verdict} |")
        body += [f"## {name}", "", f"Verdict: **{verdict}** ({counts['matched']} of {total} abilities matched)", "",
                 "| Hand-made rule | Spell | Generated | Status | Note |", "|---|---|---|---|---|"]
        for result in results:
            hand = result["hand"]
            gen = result.get("gen")
            body.append(f"| {result['name']}: {describe(hand)} | {hand['spell_id']} | "
                        f"{describe(gen) + ' (' + str(gen['spell']) + ')' if gen else '-'} | {result['status']} | {result.get('note', '')} |")
        for ability in only_generated:
            body.append(f"| - | {ability.spell} | {data.name(ability.spell)}: {describe(ability.rule)} | only generated | |")
        for rule in actors:
            body.append(f"| actor: {rule['creature_name'] or rule['actorNameFilter']} {rule['timing']}, {rule['shape']} "
                        f"{rule['dimensions'][0]:g} yd | - | - | actor rule | not made from the journal |")
        body.append("")
    return "\n".join(lines + summary + [""] + body) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("db2_dir", nargs="?")
    parser.add_argument("--version", default=DEFAULT_VERSION)
    parser.add_argument("--triggers", default=str(REPO / "AwowLab" / "data" / "triggers"))
    parser.add_argument("--out", required=True, help="report file (markdown)")
    parser.add_argument("--no-restrictions", action="store_true")
    args = parser.parse_args()

    db2_dir = resolve_db2_dir(args.db2_dir, args.version)
    hand_files = {}
    for path in sorted(Path(args.triggers).glob("*.json")):
        if path.stem.endswith("-manual"):
            continue
        doc = json.loads(path.read_text(encoding="utf-8"))
        if doc.get("triggers"):
            hand_files[doc.get("encounterName") or path.stem] = doc["triggers"]

    data, built = build(db2_dir, set(), list(hand_files), not args.no_restrictions)
    by_log_name = {}
    for encounter, abilities in built.items():
        e = data.encounters[encounter]
        by_log_name[data.log_names.get(e["dungeon_encounter"], e["name"])] = abilities

    compared = {}
    for name, hand_rules in hand_files.items():
        abilities = by_log_name.get(name)
        if abilities is None:
            print(f"  no journal encounter for {name}")
            continue
        compared[name] = compare_boss(data, abilities, hand_rules)

    text = report(data, compared, not args.no_restrictions)
    Path(args.out).write_text(text, encoding="utf-8", newline="\n")
    for name, (results, best, only_generated, actors) in compared.items():
        matched = sum(1 for rank, r in best.values() if r["status"] == "matched")
        print(f"  {name:<32} {matched}/{len(best)} abilities matched, {len(only_generated)} only generated")
    print(f"Wrote {args.out}")


if __name__ == "__main__":
    main()
