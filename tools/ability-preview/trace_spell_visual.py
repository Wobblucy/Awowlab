#!/usr/bin/env python3
"""
Trace a boss ability to the client assets that draw it.

  spell -> SpellXSpellVisual -> SpellVisual -> SpellVisualEvent (when, on whom)
        -> SpellVisualKit -> SpellVisualKitEffect -> models / animations / ...

and report, for each model, what a renderer must support to draw it.

Tables and models come from the local WoW install, see game_files.py.

The journal's spell is rarely the only one involved. A few helpers are named by the
spell's own effects (EffectTriggerSpell). The rest are cast by server script, so no
DB2 field links them. Two heuristics find them: $<id> references in the tooltip,
spells whose whole text is this one's, and spells with exactly the same name. Name matching can pull in unrelated spells, so each spell records how it was found ("via").
build_preview.py also passes helpers that the boss spell list ties to the spell.

Usage:
  python trace_spell_visual.py 1315638 --build 12.2.0.71601 --difficulty 16
  python trace_spell_visual.py 1315638 --build 12.2.0.71601 --display 146537 --inspect
"""

import argparse
import json
import re
import struct
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import game_files

TABLES = ["Spell", "SpellMisc", "SpellCastTimes", "SpellDuration",
          "SpellXSpellVisual", "SpellVisual", "SpellVisualEvent",
          "SpellVisualKitEffect", "SpellVisualKitModelAttach",
          "SpellVisualEffectName", "SpellVisualAnim", "SpellVisualMissile",
          "BeamEffect", "SpellEffect", "Positioner", "PositionerState", "PositionerStateEntry"]
BASE = 19              # the attachment on the ground a unit stands on

# From WoWDBDefs meta/enums.
EVENTS = {0: "none", 1: "precast start", 2: "precast end", 3: "cast",
          4: "travel start", 5: "travel end", 6: "impact", 7: "aura start",
          8: "aura end", 9: "areatrigger start", 10: "areatrigger end",
          11: "channel start", 12: "channel end", 13: "one shot",
          14: "area occupied", 16: "area vacant", 23: "ramp up", 24: "ramp down"}
TARGETS = {0: "none", 1: "caster", 2: "target", 3: "area",
           4: "target (not caster)", 5: "missile destination"}
EFFECTS = {1: "procedural", 2: "model", 3: "camera", 4: "camera",
           5: "sound", 6: "animation", 7: "shadowy", 8: "emission",
           9: "outline", 10: "unit sound", 11: "dissolve", 12: "edge glow",
           13: "beam", 14: "client scene", 15: "clone", 16: "gradient",
           17: "barrage", 18: "rope", 19: "screen", 20: "decal"}
BLENDS = {0: "opaque", 1: "alpha key", 2: "alpha", 3: "no-alpha add",
          4: "add", 5: "mod", 6: "mod2x", 7: "blend add"}


def related_spells(game, spell_id, helpers=()):
    """{id: (row, via)} for the spell plus the helpers the heuristics find."""
    if game.names is None:
        game.names, game.parts = {}, {}
        for r in game.rows("Spell"):
            game.names.setdefault(r["Name_lang"], []).append(int(r["ID"]))
            # A text that is only another spell's text: the game's own word that this is part of it (now and then misspelt "spelldes")
            if whole := re.fullmatch(r"\s*\$@spelldesc?(\d+)\s*", r["Description_lang"]):
                game.parts.setdefault(int(whole[1]), []).append(int(r["ID"]))
    root = game.by_id("Spell", {spell_id}).get(spell_id)
    if root is None:
        sys.exit(f"spell {spell_id} is not in build {game.build}")
    found = {spell_id: (root, "requested")}
    text = root["Description_lang"] + root["AuraDescription_lang"]
    # $@spellname123 only mentions another ability; $123s1 reads a helper's numbers.
    refs = {int(x) for x in re.findall(r"\$(?!@spellname)(?:@[a-z]+)?(\d{4,})", text)}
    for sid, row in sorted(game.by_id("Spell", refs).items()):
        found.setdefault(sid, (row, "tooltip"))
    for sid, row in sorted(game.by_id("Spell", helpers).items()):
        found.setdefault(sid, (row, "encounter"))
    ring = set(found)
    while ring:
        fired = {int(e["EffectTriggerSpell"]) for e in game.rows("SpellEffect", "SpellID", ring)} - {0} - set(found)
        ring = set()
        for sid, row in sorted(game.by_id("Spell", fired).items()):
            found[sid] = (row, "trigger")
            ring.add(sid)
    for sid, row in sorted(game.by_id("Spell", game.parts.get(spell_id, [])).items()):
        found.setdefault(sid, (row, "part"))
    same = set(game.names[root["Name_lang"]]) if root["Name_lang"] else set()
    for sid, row in sorted(game.by_id("Spell", same).items()):
        found.setdefault(sid, (row, "same name"))
    return found


# Difficulty.FallbackDifficultyID of the raid difficulties: where one has no row of its
# own the game takes the next one's, and the default (0) only after those
FALLBACK = {16: 233, 233: 15, 15: 14, 17: 14, 14: 0, 220: 0}


def for_difficulty(rows, difficulty):
    """The rows a difficulty uses. Each effect of a spell falls back by itself."""
    order = [difficulty]
    while order[-1]:
        order.append(FALLBACK.get(order[-1], 0))
    used = {}
    for r in rows:
        d = int(r["DifficultyID"])
        if d in order:
            k = r.get("EffectIndex")
            used[k] = min(used.get(k, len(order)), order.index(d))
    return [r for r in rows if int(r["DifficultyID"]) in order and order.index(int(r["DifficultyID"])) == used[r.get("EffectIndex")]]


def trace(game, spell_id, difficulty, helpers=()):
    game.fetch_tables(TABLES)
    spells = related_spells(game, spell_id, helpers)

    grouped = {}
    for r in game.rows("SpellXSpellVisual", "SpellID", spells):
        grouped.setdefault(int(r["SpellID"]), []).append(r)
    links = {s: [int(r["SpellVisualID"]) for r in for_difficulty(rs, difficulty)]
             for s, rs in grouped.items()}

    misc_rows = {}
    for r in game.rows("SpellMisc", "SpellID", spells):
        misc_rows.setdefault(int(r["SpellID"]), []).append(r)
    misc = {s: (for_difficulty(rs, difficulty) or rs)[0] for s, rs in misc_rows.items()}
    casts = game.by_id("SpellCastTimes", {int(m["CastingTimeIndex"]) for m in misc.values()})
    durations = game.by_id("SpellDuration", {int(m["DurationIndex"]) for m in misc.values()})

    visuals = {v for vs in links.values() for v in vs}
    visual_rows = game.by_id("SpellVisual", visuals)
    events = {}
    for r in game.rows("SpellVisualEvent", "SpellVisualID", visuals):
        events.setdefault(int(r["SpellVisualID"]), []).append(r)
    kits = {int(r["SpellVisualKitID"]) for rs in events.values() for r in rs}

    effects = {}
    wanted = {}
    for r in game.rows("SpellVisualKitEffect", "ParentSpellVisualKitID", kits):
        kind, ref = int(r["EffectType"]), int(r["Effect"])
        effects.setdefault(int(r["ParentSpellVisualKitID"]), []).append((kind, ref))
        wanted.setdefault(kind, set()).add(ref)

    attaches = game.by_id("SpellVisualKitModelAttach", wanted.get(2, set()))
    anims = game.by_id("SpellVisualAnim", wanted.get(6, set()))
    beams = game.by_id("BeamEffect", wanted.get(13, set()))
    sets = {int(v["SpellVisualMissileSetID"]) for v in visual_rows.values()} - {0}
    missiles = {}
    for r in game.rows("SpellVisualMissile", "SpellVisualMissileSetID", sets):
        missiles.setdefault(int(r["SpellVisualMissileSetID"]), []).append(r)
    names = game.by_id("SpellVisualEffectName",
                       {int(r["SpellVisualEffectNameID"]) for r in attaches.values()} |
                       {int(r["SpellVisualEffectNameID"]) for rs in missiles.values() for r in rs})

    worn = {}      # the skins a creature display puts on a model, by its file

    def model_of(name_id):
        n = names.get(name_id)
        if n and int(n["Type"]) == 2:  # a creature display
            file, skins = display_model(game, int(n["GenericID"]))
            if any(skins):
                worn[file] = skins     # such a model names none itself, and would be drawn white
            return file
        # Type 0 names a model file; the rest are items and the unit's own gear.
        return int(n["ModelFileDataID"]) if n and int(n["Type"]) == 0 else 0

    states = game.by_id("PositionerState", {int(r["FirstStateID"]) for r in game.by_id(
        "Positioner", {int(a["PositionerID"]) for a in attaches.values()} - {0}).values()})
    places = game.by_id("PositionerStateEntry", {int(r["PosEntryID"]) for r in states.values()})

    def attached(a):
        """Where on the unit a model goes. Without a place of its own a positioner has it, or where it begins."""
        own, positioner = int(a["AttachmentID"]), int(a["PositionerID"])
        if own >= 0 or not positioner:
            return own
        row = game.by_id("Positioner", {positioner}).get(positioner)
        place = places.get(int(states.get(int(row["FirstStateID"]), {}).get("PosEntryID", 0))) if row else None
        on_unit = place and int(place["SrcValType"]) == 1 and int(place["SrcType"]) == 0
        return int(place["SrcVal"]) if on_unit and int(place["SrcVal"]) != BASE else own

    def describe(kind, ref):
        out = {"type": EFFECTS.get(kind, f"unknown {kind}"), "id": ref}
        if kind == 2 and ref in attaches:
            a = attaches[ref]
            name = names.get(int(a["SpellVisualEffectNameID"]), {})
            out.update(model=model_of(int(a["SpellVisualEffectNameID"])),
                       attachment=attached(a),
                       offset=[float(a[f"Offset_{i}"]) for i in range(3)],
                       rotation=[float(a[k]) for k in ("Yaw", "Pitch", "Roll")],
                       scale=float(a["Scale"]) * float(name.get("Scale") or 1),
                       delay=float(a["StartDelay"]),
                       anims=[int(a[k]) for k in ("StartAnimID", "AnimID", "EndAnimID")],
                       animKit=int(a["AnimKitID"]))
        elif kind == 6 and ref in anims:
            a = anims[ref]
            out.update(initial=int(a["InitialAnimID"]), loop=int(a["LoopAnimID"]),
                       kit=int(a["AnimKitID"]))
        elif kind == 13 and ref in beams:
            out["beam"] = int(beams[ref]["BeamID"])
        elif kind in (2, 6, 13):
            out["missing"] = True
        return out

    result = {"build": game.build, "spell": spell_id, "difficulty": difficulty, "spells": []}
    for sid, (row, via) in sorted(spells.items()):
        m = misc.get(sid)
        cast = casts.get(int(m["CastingTimeIndex"])) if m else None
        dur = durations.get(int(m["DurationIndex"])) if m else None
        entry = {"id": sid, "name": row["Name_lang"], "via": via,
                 "castMs": int(cast["Base"]) if cast else 0,
                 "speed": float(m["Speed"]) if m else 0,
                 # Attribute 9 bit 0x10: "speed" is the flight time in seconds.
                 "speedIsTime": bool(m and int(m["Attributes_9"]) & 0x10), "launchMs": int(float(m["LaunchDelay"]) * 1000) if m else 0,
                 "durationMs": int(dur["Duration"]) if dur else 0, "visuals": []}
        for vid in links.get(sid, []):
            v = visual_rows.get(vid)
            evs = sorted(events.get(vid, []), key=lambda e: (int(e["StartEvent"]), int(e["ID"])))
            entry["visuals"].append({
                "id": vid,
                "missiles": [model_of(int(r["SpellVisualEffectNameID"])) for r in
                             missiles.get(int(v["SpellVisualMissileSetID"]), [])] if v else [],
                "flights": [{"motion": int(r["SpellMissileMotionID"]), "from": int(r["Attachment"]),
                             "to": int(r["DestinationAttachment"]),
                             "castOffset": [float(r[f"CastOffset_{i}"]) for i in range(3)],
                             "impactOffset": [float(r[f"ImpactOffset_{i}"]) for i in range(3)]} for r in
                            missiles.get(int(v["SpellVisualMissileSetID"]), [])] if v else [],
                "events": [{
                    "start": EVENTS.get(int(e["StartEvent"]), e["StartEvent"]),
                    "startMs": int(e["StartMinOffsetMs"]),
                    "end": EVENTS.get(int(e["EndEvent"]), e["EndEvent"]),
                    "endMs": int(e["EndMinOffsetMs"]),
                    "on": TARGETS.get(int(e["TargetType"]), e["TargetType"]),
                    "kit": int(e["SpellVisualKitID"]),
                    "effects": [describe(*x) for x in effects.get(int(e["SpellVisualKitID"]), [])],
                } for e in evs]})
        result["spells"].append(entry)
    result["skins"] = worn
    return result


def models_in(result):
    found = set()
    for s in result["spells"]:
        for v in s["visuals"]:
            found.update(v["missiles"])
            for e in v["events"]:
                found.update(x.get("model", 0) for x in e["effects"])
    return sorted(found - {0})


def display_model(game, display_id):
    """(.m2 fileDataID, [skin texture fileDataIDs, 0 where unused]) for a creature display."""
    d = game.by_id("CreatureDisplayInfo", {display_id}).get(display_id)
    if d is None:
        return 0, []
    m = game.by_id("CreatureModelData", {int(d["ModelID"])})[int(d["ModelID"])]
    skins = [int(v) for k, v in d.items() if k.startswith("TextureVariationFileDataID")]
    return int(m["FileDataID"]), skins


def chunks(data):
    out, pos = {}, 0
    while pos + 8 <= len(data):
        tag, size = struct.unpack_from("<4sI", data, pos)
        out[tag.decode("latin1")] = data[pos + 8:pos + 8 + size]
        pos += 8 + size
    return out


def inspect_m2(game, fdid):
    data = game.file(fdid)
    parts = chunks(data) if data[:4] != b"MD20" else {"MD21": data}
    md = parts.get("MD21")
    if not md or md[:4] != b"MD20":
        raise ValueError(f"{fdid}: not an M2 (magic {data[:4]!r})")

    def arr(offset, src=md):
        return struct.unpack_from("<II", src, offset)

    # A .skel file, when referenced, holds the bones and sequences instead.
    bones, seqs = arr(44)[0], arr(28)[0]
    skel = struct.unpack("<I", parts["SKID"][:4])[0] if "SKID" in parts else 0
    if skel:
        sk = chunks(game.file(skel))
        if "SKB1" in sk:
            bones = arr(0, sk["SKB1"])[0]
        if "SKS1" in sk:
            seqs = arr(8, sk["SKS1"])[0]

    n, off = arr(112)
    blends = Counter(struct.unpack_from("<HH", md, off + 4 * i)[1] for i in range(n))
    tris = 0
    skins = struct.unpack(f"<{len(parts.get('SFID', b'')) // 4}I", parts.get("SFID", b""))
    if skins and skins[0]:
        skin = game.file(skins[0])
        if skin[:4] != b"SKIN":
            raise ValueError(f"{fdid}: bad skin file {skins[0]}")
        tris = arr(12, skin)[0] // 3
    txid = parts.get("TXID", b"")
    textures = [t for t in struct.unpack(f"<{len(txid) // 4}I", txid) if t]
    return {"fdid": fdid, "bytes": len(data), "vertices": arr(60)[0], "triangles": tris,
            "bones": bones, "sequences": seqs, "textures": textures,
            "uvAnimations": arr(96)[0], "ribbons": arr(288)[0], "particles": arr(296)[0],
            "blends": {BLENDS.get(k, str(k)): v for k, v in sorted(blends.items())},
            "skeleton": skel, "skins": [s for s in skins if s]}


def listfile_names(path, fdids):
    names = {}
    if path:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                key, _, name = line.rstrip("\r\n").partition(";")
                if key.isdigit() and int(key) in fdids:
                    names[int(key)] = name
    return names


def report(result, names):
    print(f"spell {result['spell']}  build {result['build']}  difficulty {result['difficulty']}")
    for s in result["spells"]:
        print(f"\n{s['id']} {s['name']} ({s['via']})  cast {s['castMs']}ms  duration {s['durationMs']}ms")
        if not s["visuals"]:
            print("  no visual")
        for v in s["visuals"]:
            print(f"  visual {v['id']}" + (f"  missiles {v['missiles']}" if v["missiles"] else ""))
            for e in v["events"]:
                print(f"    {e['start']} -> {e['end']}, on {e['on']}, kit {e['kit']}")
                for x in e["effects"]:
                    detail = {k: val for k, val in x.items() if k not in ("type", "id")}
                    if x.get("model") in names:
                        detail["model"] = f"{x['model']} {names[x['model']].rsplit('/', 1)[-1]}"
                    print(f"      {x['type']} {x['id']} {detail or ''}")
    if result.get("models"):
        print(f"\n{'model':>8} {'verts':>6} {'tris':>6} {'bones':>5} {'uvAnim':>6} {'ribbon':>6} {'partcl':>6}  blends / name")
        for m in result["models"]:
            if "error" in m:
                print(f"{m['fdid']:>8} ERROR {m['error']}")
                continue
            print(f"{m['fdid']:>8} {m['vertices']:>6} {m['triangles']:>6} {m['bones']:>5} "
                  f"{m['uvAnimations']:>6} {m['ribbons']:>6} {m['particles']:>6}  "
                  f"{m['blends']} {names.get(m['fdid'], '')}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("spell", type=int)
    game_files.add_arguments(ap)
    ap.add_argument("--difficulty", type=int, default=16, help="14 normal, 15 heroic, 16 mythic (default)")
    ap.add_argument("--display", type=int, help="also include this creature display's model")
    ap.add_argument("--inspect", action="store_true", help="read the models and report renderer needs")
    ap.add_argument("--listfile", help="community-listfile.csv, to show file names")
    ap.add_argument("--json", help="write the full result here")
    args = ap.parse_args()

    game = game_files.from_arguments(args)
    result = trace(game, args.spell, args.difficulty)
    models = models_in(result)
    if args.display:
        fdid, skins = display_model(game, args.display)
        if not fdid:
            sys.exit(f"display {args.display} is not in build {args.build}")
        result["boss"] = {"display": args.display, "model": fdid, "skins": skins}
        models.append(fdid)
    result["modelFiles"] = models

    if args.inspect:
        def one(fdid):
            try:
                return inspect_m2(game, fdid)
            except (OSError, ValueError, struct.error) as e:
                return {"fdid": fdid, "error": str(e)}
        with ThreadPoolExecutor(4) as pool:
            result["models"] = list(pool.map(one, models))

    report(result, listfile_names(args.listfile, set(models)))
    if "boss" in result:
        print(f"\nboss: {result['boss']}")
    if args.json:
        Path(args.json).write_text(json.dumps(result, indent=1), encoding="utf-8")
    if any("error" in m for m in result.get("models", [])):
        sys.exit(1)


if __name__ == "__main__":
    main()
