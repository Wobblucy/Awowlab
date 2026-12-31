#!/usr/bin/env python3
"""
Write what the addon needs to show a boss's abilities in the game: addon/AwowLab/Fight<encounter>.lua

  python write_addon_fight.py SCENE_DIR ROOMS.json [--sizes creature_sizes.csv] [--out FILE]

SCENE_DIR is what build_preview.py made, as for write_recipe.py. The file has numbers only: which of the game's models
appear when and where. The game itself has the models. ROOMS.json, beside this script as rooms_<encounter>.json, has the
places of the fight: { "middle": [ x, y ], "rooms": [ { name, map | tiles | floor, round, sky, models } ], "phases": { phase name: room from 1 },
"spells": { spell: room, where it isn't its phase's }, "made": see extra_abilities.py,
"sunk": { display: [ scale, yards ] } for models that go that deep into the ground: the addon's floor hides nothing, so they stand on it, smaller }.
"""
import argparse
import csv
import json
import re
import struct
from pathlib import Path

import extra_abilities
from PIL import Image, ImageChops, ImageFilter, ImageStat

HERE = Path(__file__).resolve().parent
ADDON = HERE.parent.parent / "addon" / "AwowLab"
DECAL, BEAM, CREATURE = 0x20000000, 0x30000000, 0x40000000
POINTS = 9          # of a missile's way
AGAIN = 10000       # ms after which something that hangs in the air starts over, before it would fade


def lua(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, float):
        return f"{value:.3f}".rstrip("0").rstrip(".") if abs(value) >= 0.0005 else "0"
    if isinstance(value, str):
        return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'
    if isinstance(value, dict):
        return "{" + ",".join((k if isinstance(k, str) else f"[{k}]") + "=" + lua(v) for k, v in value.items() if v is not None) + "}"
    if isinstance(value, (list, tuple)):
        return "{" + ",".join(map(lua, value)) + "}"
    return str(value)


class Scene:
    def __init__(self, folder):
        self.folder, self.models = folder, {}

    def model(self, i):
        if i not in self.models:
            self.models[i] = json.loads((self.folder / f"{i}.json").read_bytes())
        return self.models[i]

    def reach(self, i):
        data = (self.folder / f"{i}.vtx").read_bytes()
        return max(struct.unpack_from("<3f", data, k) for k in range(0, len(data), 48)), max(struct.unpack_from("<f", data, k + 8)[0] for k in range(0, len(data), 48))

    def glow(self, i):
        """The pictures of a circle on the ground. The game multiplies a few with each other, an addon can't: the one with the
        most in it, in the colour that the others make of it."""
        model, made = self.model(i), []
        for batch in model["batches"]:
            images = [Image.open(self.folder / f"{model['textures'][t]['file']}.png").convert("RGB") for t in batch["tex"]]
            stats = [ImageStat.Stat(image) for image in images]
            # Small shapes count: a picture that only goes from light to dark is there to fade the others
            fine = [ImageStat.Stat(ImageChops.difference(image, image.filter(ImageFilter.GaussianBlur(image.width / 12)))) for image in images]
            best = max(range(len(stats)), key=lambda k: sum(fine[k].mean) / (sum(stats[k].mean) + 20))
            tint = list(model["colors"][batch["color"]]["rgb"]["s"]["0"][1][0:3]) if batch["color"] >= 0 else [1.0] * 3
            for k, stat in enumerate(stats):
                if k != best:
                    tint = [c * m / 255 for c, m in zip(tint, stat.mean)]
            made.append([model["textures"][batch["tex"][best]]["file"], *(round(min(1.0, c), 2) for c in tint)])
        return made

    def animation(self, i, sequence):
        """The game's number of an animation, and which of those with that number"""
        all_ = sorted(self.model(i)["sequences"], key=lambda q: q["index"])
        number = next((q["id"] for q in all_ if q["index"] == sequence), 0)
        return number, [q["index"] for q in all_ if q["id"] == number].index(sequence) if any(q["index"] == sequence for q in all_) else 0

    def plays(self, i, segments):
        # when, animation, which of its kind, speed, from where in it
        return [[s["at"], *self.animation(i, s["seq"]), float(s["speed"]), s["from"]] for s in segments] or None


def item_of(scene, i):
    m = i["model"]
    made = {"on": {"caster": 1, "target": 2, "missile": 3}[i["on"]], "from": round(i["start"]), "to": round(i["end"])}
    if DECAL <= m < BEAM:
        return made | {"radius": float(scene.reach(m)[0][0]) * i["scale"], "glow": scene.glow(m)}
    if BEAM <= m < CREATURE:
        return made | {"beam": True}
    made |= {"display": m - CREATURE} if m >= CREATURE else {"file": m}
    if i["attachment"] >= 0 and i["attachment"] != 19:      # 19: the ground
        made["part"] = i["attachment"]
    if i["scale"] != 1:
        made["scale"] = float(i["scale"])
    for name in ("yaw", "pitch", "roll"):
        if i.get(name):
            made[name] = float(i[name])
    if any(i["offset"]):
        made["off"] = [float(v) for v in i["offset"]]
    if i.get("leaves"):
        made["leaves"] = i["leaves"]
    if i.get("falls"):
        made["falls"], made["again"] = True, AGAIN
    made["play"], made["after"] = scene.plays(m, i["play"]), scene.plays(m, i["release"])
    if i["on"] == "missile":
        made["part"], made["hand"] = (0 if i["attachment"] >= 0 else None), i.get("fromAttachment", -1) if i.get("fromAttachment", -1) > 0 else 34
        path = i.get("path") or []
        if len(path) > 1:
            made["path"] = [[float(v) for v in path[round(k * (len(path) - 1) / (POINTS - 1))][:3]] for k in range(POINTS)]
    return made


def stand(item, sunk):
    if str(item.get("display")) in sunk:
        size, deep = sunk[str(item["display"])]
        x, y, z = item.get("off", [0.0, 0.0, 0.0])
        item |= {"scale": item.get("scale", 1.0) * size, "off": [x, y, z + deep * size]}
    return item


def cast_ms(a):
    """When the cast is over. One that takes no time in the files but does something at the caster later on is over then,
    as in the app (NotePlays.cpp)."""
    lets = [i["start"] for i in a["items"] if i["on"] == "caster" and i["start"] > 0 and i["spell"] in (a["spell"], a["moves"])]
    return round(a["castMs"] or min(lets, default=0))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("rooms", type=Path)
    ap.add_argument("--sizes", type=Path, default=HERE.parent.parent / "AwowLab" / "data" / "creature_sizes.csv")
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    boss, abilities = (json.loads((args.scene / f).read_bytes()) for f in ("boss.json", "summary.json"))
    rooms, scene = json.loads(args.rooms.read_text(encoding="utf-8")), Scene(args.scene)
    heights = {int(r["display"]): float(r["height"]) for r in csv.DictReader(args.sizes.open(encoding="utf-8"))}
    abilities = extra_abilities.add(abilities, rooms)
    extra = {one["spell"]: one for one in rooms.get("made", [])}
    by_spell = {a["spell"]: a for a in abilities}

    lines, order = [], []
    for phase in boss["phases"]:
        spells = [(e["spell"], e["caster"] + 1) for e in phase["entries"] if by_spell[e["spell"]]["items"]]
        if spells:
            order.append({"name": phase["name"], "room": rooms["phases"].get(phase["name"], 1), "spells": spells})
    shown = {spell: caster for phase in order for spell, caster in phase["spells"]}

    parts = {i for a in abilities for item in a["items"] for i in (item["attachment"], item.get("fromAttachment", -1), 34) if i >= 0}
    casters = []
    for c in boss["casters"]:
        model, display = scene.model(c["model"]), c["model"] - CREATURE
        height = heights.get(display) or round(scene.reach(c["model"])[1] * c["scale"], 1)
        acts = {}
        for act in c["acts"]:
            if act["spell"] in by_spell:
                name = ("before", "cast", "lasts")[act["when"]]
                acts.setdefault(act["spell"], {})[name] = scene.plays(c["model"], act["play"] + [{**s, "at": s["at"] + max(p["at"] + p["dur"] for p in act["play"])} for s in act["release"] if act["when"] != 0])
        casters.append({"name": c["name"], "display": display, "height": float(height),
                        "parts": {int(k): [float(x) * c["scale"] for x in v] for k, v in model["attachments"].items() if int(k) in parts}, "acts": acts})

    lines.append(f"-- Written by tools/ability-preview/write_addon_fight.py from the game's files, build {boss['build']}. Numbers only.\nlocal _, AWL = ...\nlocal fight = {{ encounter = {boss['encounter']}, name = {lua(boss['name'])}, casters = {{}}, spells = {{}} }}\nAWL.fights[{boss['encounter']}] = fight")
    lines.append(f"fight.roomOf = {lua({int(k): v for k, v in rooms.get('spells', {}).items()})}")
    # Logs often have another number for a cast than the boss's guide: what sets it off, or one of the spells it is made of
    same = {}
    for a in abilities:
        if a["items"] and a["moves"] and a["moves"] not in by_spell:
            same.setdefault(a["moves"], a["spell"])
    for a in abilities:
        for item in a["items"]:
            if not by_spell.get(item["spell"], {}).get("items"):
                same.setdefault(item["spell"], a["spell"])
    lines.append(f"fight.same = {lua(same)}")
    lines.append(f"fight.middle = {lua(rooms['middle'])}")
    lines.append(f"fight.rooms = {lua(rooms['rooms'])}")
    lines.append("fight.phases = {")
    lines += [f"    {lua(phase)}," for phase in order]
    lines.append("}")
    lines += [f"fight.casters[{i}] = {lua(c)}" for i, c in enumerate(casters, 1)]
    for a in abilities:
        if not a["items"]:
            continue
        made = {"caster": shown.get(a["spell"], 1), "length": round(a["lengthMs"]), "cast": cast_ms(a), "moves": a["moves"] or None,
                "stays": extra.get(a["spell"], {}).get("stays"), "map": extra.get(a["spell"], {}).get("map"),
                "stuns": True if re.search(rf"stuns {re.escape(boss['name'])}", a["description"]) else None, "items": [stand(item_of(scene, i), rooms.get("sunk", {})) for i in a["items"]]}
        lines.append(f"fight.spells[{a['spell']}] = {lua(made)}  -- {a['name']}")
    out = args.out or ADDON / f"Fight{boss['encounter']}.lua"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"{out}: {len(shown)} abilities, {out.stat().st_size / 1e3:.0f} KB")


if __name__ == "__main__":
    main()
