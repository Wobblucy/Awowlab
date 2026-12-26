#!/usr/bin/env python3
"""
Pack build_preview.py's output into the one file the app loads.

  python pack_preview.py SCENE_DIR OUT.awap

The layout is described in AwowLab/UIManager/include/AbilityPreview/PreviewPack.h;
change both together. The result holds game art: do not commit it, and do not put
it in AwowLab/data, which ships to everyone.
"""
import argparse
import json
import struct
from pathlib import Path

from spell_facts import FACTS

VERSION = 6
CONFIDENCE = ["direct", "tooltip", "encounter", "name match", "nothing to show"]
ON = ["caster", "target", "missile"]
UV = {"t1": 0, "t2": 1, "env": 2}
COMBINERS = ["opaque", "mod", "mod_mod", "mod_mod2x", "mod_mod2xna", "mod_add", "mod_addna", "opaque_mod",
             "opaque_mod2x", "opaque_mod2xna", "opaque_add", "opaque_addna", "opaque_mod2xna_alpha",
             "opaque_addalpha", "opaque_addalpha_alpha"]
NONE = 0xFFFF
p = struct.pack


def text(s):
    b = s.encode("utf-8")
    return p("<H", len(b)) + b


def many(items, write, count="<H"):
    return p(count, len(items)) + b"".join(map(write, items))


def track(t):
    if not t:
        return b"\0"
    keys = [(int(s), times, values) for s, (times, values) in t["s"].items()]
    return p("<Bh", 2 if t["i"] else 1, t["g"]) + many(keys, lambda k: p(
        f"<HI{len(k[1])}I{len(k[2])}f", k[0], len(k[1]), *k[1], *k[2]))


def curve(c):
    return p(f"<H{len(c[0])}f{len(c[1])}f", len(c[0]), *c[0], *c[1])


def segment(s):
    return p("<iHifIB", s["at"], s["seq"], s["from"], s["speed"], s["dur"], s["loop"])


def act(a):
    return p("<IBi", a["spell"], a["when"], a["lasts"]) + many(a["play"], segment) + many(a["release"], segment)


def item(i):
    zero = [0, 0, 0]
    return (p("<IIBii3f3f4fii", i["model"], i["spell"], ON.index(i["on"]), i["attachment"], i.get("fromAttachment", -1),
              *i.get("offset", zero), *i.get("castOffset", zero), i.get("yaw", 0), i.get("pitch", 0), i.get("roll", 0),
              i.get("scale", 1), round(i["start"]), round(max(i["start"], i["end"])))
            + many(i["play"], segment) + many(i["release"], segment)
            + many(i.get("path") or [], lambda k: p("<7f", *k)))


def ability(a):
    return (p("<IBiiBHI", a["spell"], CONFIDENCE.index(a["confidence"]), a["lengthMs"], a["castMs"], a["estimated"],
              sum(1 << FACTS.index(f) for f in a["facts"]), a["moves"]) + text(a["name"])
            + text(a["description"]) + text(", ".join(a["adds"])) + many(a["items"], item))


def phase(number):
    return lambda f: text(f["name"]) + many(f["entries"], lambda e: p(
        "<HBBBI", number[e["spell"]], e["caster"], e["depth"], e["difficulties"], e["flags"]) + text(e["group"]))


def batch(b):
    out = p("<IIbHHBBBHH", b["start"], b["count"], b["priority"], b["layer"], b["flags"], b["blend"],
            COMBINERS.index(b["combiner"]), b["edge"], b["color"] & NONE, b["weight"][0])
    for k in range(3):
        has = k < len(b["uv"])
        out += p("<BHH", UV[b["uv"][k]] if has else 0, b["tex"][k] if has else NONE, b["xform"][k] if has else NONE)
    return out


def emitter(e):
    t = lambda *names: b"".join(track(e[n]) for n in names)
    return (p("<I3fH", e["flags"], *e["pos"], e["bone"]) + many(e["tex"], lambda x: p("<H", x), "<B")
            + p("<BBHH2f", e["blend"], e["type"], e["rows"], e["cols"], *e["uvScale"])
            + t("speed", "speedVar", "vRange", "hRange") + p("<B", e["gravity3"]) + t("gravity", "life")
            + p("<f", e["lifeVar"]) + t("rate") + p("<f", e["rateVar"]) + t("length", "width", "zSource", "enabled")
            + curve(e["color"]) + curve(e["alpha"]) + curve(e["scale"]) + curve(e["cell"])
            + p("<2f2f5f8f", *e["scaleVar"], *e["sizeMul"], e["drag"], e["baseSpin"], e["baseSpinVar"], e["spin"],
                e["spinVar"], *e["scroll"]))


def model(m):
    return (p(f"<H{len(m['loops'])}I", len(m["loops"]), *m["loops"])
            + many(m["sequences"], lambda q: p("<HHIBf", q["id"], q["index"], q["duration"], q["loops"], q.get("speed", 0)))
            + many(list(m["attachments"].items()), lambda a: p("<i3f", int(a[0]), *a[1]))
            + many(m["bones"], lambda b: p("<Ih3f", b["flags"], b["parent"], *b["pivot"])
                   + track(b["t"]) + track(b["r"]) + track(b["s"]))
            + many(m["colors"], lambda c: track(c["rgb"]) + track(c["a"]))
            + many(m["weights"], track)
            + many(m["xforms"], lambda x: track(x["t"]) + track(x["r"]) + track(x["s"]))
            + many(m["textures"], lambda t: p("<IB", t["file"], t["wrap"]))
            + many(m["batches"], batch) + many(m["particles"], emitter))


def head(boss, abilities, scene):
    """(phases, everything between the counts and the directory, model ids, models)"""
    known = {a["spell"] for a in abilities}
    phases = [f | {"entries": [e for e in f["entries"] if e["spell"] in known]} for f in boss["phases"]]
    ids = sorted({i["model"] for a in abilities for i in a["items"]} | {c["model"] for c in boss["casters"]})
    models = {i: json.loads((scene / f"{i}.json").read_bytes()) for i in ids}
    return phases, (text(boss["build"]) + text(boss.get("name", "")) + b"".join(map(ability, abilities))
                    + many(boss["casters"], lambda c: text(c["name"]) + p("<IfB", c["model"], c["scale"], c["stands_in"]) + many(c["acts"], act))
                    + many(phases, phase({a["spell"]: n for n, a in enumerate(abilities)}))), ids, models


def build(scene, texture):
    """(pack, one line about it). `texture` gives a file's .tex bytes, or None without it."""
    read = lambda name: (scene / name).read_bytes()
    boss, abilities = json.loads(read("boss.json")), json.loads(read("summary.json"))
    phases, middle, ids, models = head(boss, abilities, scene)
    files = {f: texture(f) for f in sorted({t["file"] for m in models.values() for t in m["textures"]} - {0})}
    files = {f: data for f, data in files.items() if data}
    start = b"AWAP" + p("<5I", VERSION, boss.get("encounter", 0), len(abilities), len(ids), len(files)) + middle
    blobs, at = [], len(start) + 40 * len(ids) + 22 * len(files)

    def place(data):
        nonlocal at
        pad = -at % 4
        blobs.append(b"\0" * pad + data)
        at += pad + len(data)
        return at - len(data)
    directory = b""
    for i in ids:
        meta, vertices, indices = model(models[i]), read(f"{i}.vtx"), read(f"{i}.idx")
        directory += p("<IQIQIQI", i, place(meta), len(meta), place(vertices), len(vertices) // 48, place(indices),
                       len(indices) // 4)
    for t, data in files.items():
        directory += p("<I", t) + data[:6] + p("<QI", place(data[6:]), len(data) - 6)
    return (start + directory + b"".join(blobs),
            f"{len(abilities)} abilities in {len(phases)} phases, {len(ids)} models, {len(files)} textures, {at / 1e6:.1f} MB")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("out", type=Path)
    args = ap.parse_args()

    def texture(t):
        path = args.scene / f"{t}.tex"
        return path.read_bytes() if path.exists() else None
    pack, about = build(args.scene, texture)
    args.out.write_bytes(pack)
    print(f"{args.out}: {about}")


if __name__ == "__main__":
    main()
