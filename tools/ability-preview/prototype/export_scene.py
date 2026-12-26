#!/usr/bin/env python3
"""
Prototype: unpack .m2 models into the plain JSON/bin/PNG that viewer.js draws.

  python export_scene.py OUT_DIR --build 12.2.0.71601 FDID[:anim,anim...] ...

Only the listed animation ids are exported (default 0,158,159: the start, loop
and end animations of effect models). Output is game art: do not commit it.
"""
import argparse
import io
import json
import struct
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import game_files
from trace_spell_visual import chunks

MAX_TEXTURE = 512


def low_mip(data, limit):
    """(format, mips, bytes, image) for the largest mip no wider than limit.

    BLP2 stores its full mip chain, so the game's own smaller version is already in
    the file. The bytes are BC1-3 and can go to the GPU as they are; the few textures
    stored another way become RGBA8. Formats are numbered as in PreviewPack.h.
    """
    w, h = struct.unpack_from("<II", data, 12)
    offs, sizes = struct.unpack_from("<16I", data, 20), struct.unpack_from("<16I", data, 84)
    k = 0
    while max(w, h) >> k > limit and k < 15 and offs[k + 1] and sizes[k + 1]:
        k += 1
    head = bytearray(data[:148])
    struct.pack_into("<II", head, 12, max(1, w >> k), max(1, h >> k))
    struct.pack_into("<16I", head, 20, *(offs[k:] + (0,) * k))
    struct.pack_into("<16I", head, 84, *(sizes[k:] + (0,) * k))
    image = Image.open(io.BytesIO(bytes(head) + data[148:])).convert("RGBA")
    encoding, alpha, kind = data[8:11]
    fmt = {0: 2 if alpha else 1, 1: 3, 7: 4}.get(kind) if encoding == 2 else None
    chain, mips = b"", 0
    if fmt:
        block = 8 if fmt < 3 else 16
        while k + mips < 16 and offs[k + mips] and max(w, h) >> (k + mips):
            mw, mh = (max(1, side >> (k + mips)) for side in (w, h))
            size, at = (mw + 3) // 4 * ((mh + 3) // 4) * block, offs[k + mips]
            if len(data) < at + size:
                break
            chain, mips = chain + data[at:at + size], mips + 1
    if not mips:
        fmt, level = 0, image
        while True:
            chain, mips = chain + level.tobytes(), mips + 1
            if max(level.size) == 1:
                break
            level = level.resize([max(1, side // 2) for side in level.size], Image.BOX)
    return fmt, mips, chain, image

# shader id & 0x7fff -> (combiner, texcoord set per stage, edge fade)
SPECIAL = {0: ("opaque_mod2xna_alpha", ["t1", "env"], 0),
           1: ("opaque_addalpha", ["t1", "env"], 0),
           2: ("opaque_addalpha_alpha", ["t1", "env"], 0),
           21: ("mod_mod", ["t1", "t2"], 1),
           33: ("mod_mod2x", ["t1", "t2"], 1),
           34: ("mod", ["t1"], 1)}
OPS = {1: "mod", 3: "add", 4: "mod2x", 6: "mod2xna", 7: "addna"}


def quat16(v):
    v = v.astype(np.float32)
    return np.where(v < 0, v + 32768, v - 32767) / 32767


class M2:
    def __init__(self, game, fdid, anims):
        self.parts = chunks(game.file(fdid))
        self.md = md = self.parts["MD21"]
        self.game, self.fdid = game, fdid
        self.seqs, self.outside, self.opened = [], {}, {}
        n, o = self.arr(28)
        rows = [struct.unpack_from("<HHIfI", md, o + 64 * i) for i in range(n)]
        files = {(a, v): f for a, v, f in struct.iter_unpack("<HHI", self.parts.get("AFID", b""))}
        for i, (aid, var, dur, speed, flags) in enumerate(rows):
            if var or not (anims is None or aid in anims):
                continue
            k = i
            for _ in range(8):  # one can be another by a second name
                if k < n and rows[k][4] & 0x40:
                    k = struct.unpack_from("<H", md, o + 64 * k + 62)[0]
            if k >= n:
                continue
            if not rows[k][4] & 0x20:  # its keys are in a file of their own
                file = files.get(rows[k][:2], 0)
                if not file:
                    continue
                self.outside[k] = file
            # Flag 1 marks sequences that play once and hold rather than loop.
            self.seqs.append({"id": aid, "index": k, "duration": dur, "loops": not flags & 1, "speed": speed})

    def keys_of(self, k):
        """The bytes that hold sequence k's keys."""
        if k not in self.outside:
            return self.md
        if k not in self.opened:
            data = self.game.file(self.outside[k])
            self.opened[k] = chunks(data)["AFM2"] if data[:4] == b"AFM2" else data
        return self.opened[k]

    def files(self):
        """The animation files the kept sequences are in."""
        return {self.outside[q["index"]] for q in self.seqs if q["index"] in self.outside}

    def arr(self, o):
        return struct.unpack_from("<II", self.md, o)

    def track(self, o, dtype, width, conv=None):
        interp, gseq = struct.unpack_from("<Hh", self.md, o)
        tn, to = self.arr(o + 4)
        vn, vo = self.arr(o + 12)
        wanted = [0] if gseq >= 0 else [s["index"] for s in self.seqs]
        out = {}
        for i in wanted:
            if not min(tn, vn):
                continue
            # A track shorter than the sequence list is shared: use its first entry.
            # (An empty entry inside the list means "no keys", i.e. the default.)
            k = i if i < min(tn, vn) else 0
            (cn, co), (dn, do) = self.arr(to + 8 * k), self.arr(vo + 8 * k)
            n = min(cn, dn)
            if not n:
                continue
            held = self.md if gseq >= 0 else self.keys_of(k)
            t = np.frombuffer(held, "<u4", n, co)
            # Spline keys (2, 3) are value, in and out tangent; the values are close enough
            parts = 3 if interp >= 2 else 1
            v = np.frombuffer(held, dtype, n * width * parts, do).reshape(n, parts, width)[:, 0].ravel()
            v = conv(v) if conv else v.astype(np.float32)
            out[i] = [t.tolist(), np.round(v, 5).tolist()]
        return {"i": min(interp, 1), "g": gseq, "s": out} if out else None

    def vec3(self, o):
        return self.track(o, "<f4", 3)

    def scalar(self, o):
        return self.track(o, "<f4", 1)

    def fixed(self, o):
        return self.track(o, "<i2", 1, lambda v: v / 32767)

    def curve(self, o, dtype, width, div):
        """Particle-lifetime curve: times 0..1, not a per-animation track."""
        (tn, to), (vn, vo) = self.arr(o), self.arr(o + 8)
        n = min(tn, vn)
        t = np.frombuffer(self.md, "<u2", n, to) / 32767
        v = np.frombuffer(self.md, dtype, n * width, vo) / div
        return [np.round(t, 5).tolist(), np.round(v.astype(float), 5).tolist()]

    def particles(self):
        md, out = self.md, []
        n, base = self.arr(296)
        for k in range(n):
            o = base + 492 * k
            f = lambda at: struct.unpack_from("<f", md, o + at)[0]
            flags, = struct.unpack_from("<I", md, o + 4)
            tex, = struct.unpack_from("<H", md, o + 22)
            multi = bool(flags & 0x10000000)
            rows, cols = struct.unpack_from("<HH", md, o + 48)
            gravity = (self.track(o + 132, "<u4", 1, self.packed_gravity)
                       if flags & 0x800000 else self.scalar(o + 132))
            out.append({
                "flags": flags, "pos": struct.unpack_from("<3f", md, o + 8),
                "bone": struct.unpack_from("<H", md, o + 20)[0],
                "tex": [tex & 31, tex >> 5 & 31, tex >> 10 & 31] if multi else [tex],
                "blend": md[o + 40], "type": md[o + 41], "rows": max(rows, 1), "cols": max(cols, 1),
                "uvScale": [struct.unpack_from("<b", md, o + 44 + i)[0] / 32 for i in range(2)],
                "speed": self.scalar(o + 52), "speedVar": self.scalar(o + 72),
                "vRange": self.scalar(o + 92), "hRange": self.scalar(o + 112),
                "gravity": gravity, "gravity3": bool(flags & 0x800000),
                "life": self.scalar(o + 152), "lifeVar": f(172),
                "rate": self.scalar(o + 176), "rateVar": f(196),
                "length": self.scalar(o + 200), "width": self.scalar(o + 220),
                "zSource": self.scalar(o + 240),
                "color": self.curve(o + 260, "<f4", 3, 255), "alpha": self.curve(o + 276, "<i2", 1, 32767),
                "scale": self.curve(o + 292, "<f4", 2, 1), "scaleVar": struct.unpack_from("<2f", md, o + 308),
                "cell": self.curve(o + 316, "<u2", 1, 1),
                # "Twinkle" range is a plain size multiplier: modern effects author
                # sizes near 1/36 and carry the real size here.
                "sizeMul": struct.unpack_from("<2f", md, o + 360),
                "drag": f(372), "baseSpin": f(376), "baseSpinVar": f(380), "spin": f(384), "spinVar": f(388),
                "scroll": [x / 512 for x in struct.unpack_from("<8h", md, o + 476)],
                "enabled": self.track(o + 456, "<u1", 1)})
        return out

    @staticmethod
    def packed_gravity(v):
        raw = np.ascontiguousarray(v).view(np.uint8).reshape(-1, 4)
        xy = raw[:, :2].astype(np.int8) / 128
        z = raw[:, 2:].copy().view("<i2")[:, 0] * 0.04238648
        dz = np.sqrt(np.maximum(0, 1 - (xy ** 2).sum(1))) * np.where(z < 0, -1, 1)
        return np.column_stack([xy, dz]).ravel() * np.abs(z).repeat(3)

    def batches(self, lowest=False):
        md = self.md
        # SFID lists the skins from full detail down to the last level of detail.
        ids = [i for i in np.frombuffer(self.parts["SFID"], "<u4").tolist() if i]
        # Each level has its own run of vertices, stored one after another, and its
        # 16-bit lookup counts from the start of that run.
        skin, base, total = self.game.file(ids[0]), 0, self.arr(60)[0]
        if lowest:
            for i in ids[1:]:
                step = struct.unpack_from("<I", skin, 4)[0]
                after = self.game.file(i)
                if base + step + struct.unpack_from("<I", after, 4)[0] > total:
                    break  # this model's levels share one run; keep what is known good
                skin, base = after, base + step
        sk = lambda o: struct.unpack_from("<II", skin, o)
        combos = {k: np.frombuffer(md, "<u2", *self.arr(o)) for k, o in
                  dict(tex=128, coord=136, weight=144, xform=152).items() if self.arr(o)[0]}
        at = lambda k, i: int(combos[k][i]) if k in combos and i < len(combos[k]) else 0xFFFF
        n, o = sk(4)
        lookup = np.frombuffer(skin, "<u2", n, o)
        n, o = sk(12)
        indices = lookup[np.frombuffer(skin, "<u2", n, o)].astype("<u4") + base
        mats, subs, out = self.arr(112)[1], sk(28)[1], []
        n, first = sk(36)
        for i in range(n):
            b = struct.unpack_from("<BbHHHhHHHHHHH", skin, first + 24 * i)
            _, prio, shader, sub, _, color, mat, layer, count, tc, cc, wc, xc = b
            flags, blend = struct.unpack_from("<HH", md, mats + 4 * mat)
            s = struct.unpack_from("<HHHHHH", skin, subs + 48 * sub)
            if shader & 0x8000:
                if shader & 0x7FFF not in SPECIAL:
                    print(f"  {self.fdid}: shader {shader:#x} approximated as mod_mod")
                comb, uvs, edge = SPECIAL.get(shader & 0x7FFF, ("mod_mod", ["t1", "t2"], 0))
            else:
                a, edge = "mod" if shader >> 4 & 7 else "opaque", 0
                uvs = ["env" if shader & 0x80 else "t1"]
                comb = a
                if count > 1:
                    comb += "_" + OPS.get(shader & 7, "mod")
                    uvs.append("env" if shader & 8 else "t2" if shader & 0x4000 else "t1")
                if count > 2:  # third texture multiplies, usually as a mask
                    uvs.append("t2" if at("coord", cc + 2) == 1 else "t1")
            k = len(uvs)
            out.append({"start": s[4] + (s[1] << 16), "count": s[5], "priority": prio, "layer": layer,
                        "flags": flags, "blend": blend, "combiner": comb, "uv": uvs, "edge": edge,
                        "color": color, "tex": [at("tex", tc + j) for j in range(k)],
                        "weight": [at("weight", wc + j) for j in range(k)],
                        "xform": [at("xform", xc + j) for j in range(k)]})
        return indices, out

    def rest_pose(self):
        """Each bone's matrix at the start of Stand, or of the first sequence without one."""
        stand = next((q for q in self.seqs if q["id"] == 0), self.seqs[0] if self.seqs else {"index": 0})["index"]

        def first(track, default):
            keys = track and track["s"].get(0 if track["g"] >= 0 else stand)
            return np.array(keys[1][:len(default)] if keys else default, float)
        mats = []
        for i in range(self.arr(44)[0]):
            p = self.arr(44)[1] + 88 * i
            t, k = first(self.vec3(p + 16), [0, 0, 0]), first(self.vec3(p + 56), [1, 1, 1])
            x, y, z, w = first(self.track(p + 36, "<i2", 4, quat16), [0, 0, 0, 1])
            pivot = np.array(struct.unpack_from("<3f", self.md, p + 76))
            m = np.eye(4)
            m[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * k
            m[:3, 3] = pivot + t - m[:3, :3] @ pivot
            parent = struct.unpack_from("<h", self.md, p + 8)[0]
            mats.append(mats[parent] @ m if parent >= 0 else m)
        return mats

    def export(self, out, lowest=False, creature=False, skins=()):
        md = self.md
        each = lambda at, size, fn: [fn(self.arr(at)[1] + size * i) for i in range(self.arr(at)[0])]
        n, o = self.arr(60)  # vertices
        vertices = np.frombuffer(md, np.uint8, 48 * n, o).reshape(-1, 48)
        indices, batches = self.batches(lowest)
        keep, indices = np.unique(indices, return_inverse=True)
        vertices, indices = vertices[keep], indices.astype("<u4").reshape(-1)
        # Some layers ask for the second set of coordinates in a model that left it empty.
        # Read as it is, most would never be seen; they are laid out for the first set.
        second = vertices[:, 40:48].copy().view("<f4")
        for b in batches:
            if "t2" in b["uv"] and not second[indices[b["start"]:b["start"] + b["count"]]].any():
                b["uv"] = ["t1" if s == "t2" else s for s in b["uv"]]
        attach = each(240, 40, lambda p: (struct.unpack_from("<IH", md, p), struct.unpack_from("<3f", md, p + 8)))
        if creature:  # effects hang on it where it has them standing still
            mats = self.rest_pose()
            attach = [(a, (mats[a[1]] @ [*v, 1])[:3].tolist()) for a, v in attach if a[1] < len(mats)]
        (out / f"{self.fdid}.vtx").write_bytes(vertices.tobytes())
        (out / f"{self.fdid}.idx").write_bytes(indices.tobytes())
        txid = np.frombuffer(self.parts["TXID"], "<u4").tolist() if "TXID" in self.parts else []
        # Creature texture slots 11-13 and then 5 are filled by the display's own skins.
        slot = {11: 0, 12: 1, 13: 2, 5: 3}
        for i, kind in enumerate(each(80, 16, lambda p: struct.unpack_from("<I", md, p)[0])):
            if slot.get(kind, 9) < len(skins) and skins[slot[kind]]:
                txid[i] = skins[slot[kind]]
        texflags = each(80, 16, lambda p: struct.unpack_from("<I", md, p + 4)[0])
        data = {
            "fdid": self.fdid, "sequences": self.seqs,
            "loops": np.frombuffer(md, "<u4", *self.arr(20)).tolist(),
            "attachments": {a[0]: [round(x, 3) for x in v] for a, v in attach},
            "bones": each(44, 88, lambda p: {
                "flags": struct.unpack_from("<I", md, p + 4)[0],
                "parent": struct.unpack_from("<h", md, p + 8)[0],
                "t": self.vec3(p + 16), "r": self.track(p + 36, "<i2", 4, quat16),
                "s": self.vec3(p + 56), "pivot": struct.unpack_from("<3f", md, p + 76)}),
            "colors": each(72, 40, lambda p: {"rgb": self.vec3(p), "a": self.fixed(p + 20)}),
            "weights": each(88, 20, self.fixed),
            "xforms": each(96, 60, lambda p: {"t": self.vec3(p), "r": self.track(p + 20, "<f4", 4),
                                              "s": self.vec3(p + 40)}),
            "textures": [{"file": t, "wrap": f & 3} for t, f in zip(txid, texflags)],
            "batches": batches, "particles": [] if creature else self.particles()}
        (out / f"{self.fdid}.json").write_text(json.dumps(data, separators=(",", ":")))
        return {t for t in txid if t}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path)
    ap.add_argument("models", nargs="+")
    game_files.add_arguments(ap)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    game = game_files.from_arguments(args)

    textures = set()
    for spec in args.models:
        fdid, _, anims = spec.partition(":")
        wanted = {int(a) for a in anims.split(",")} if anims else {0, 158, 159}
        textures |= M2(game, int(fdid), wanted).export(args.out)

    def texture(t):
        im = Image.open(io.BytesIO(game.file(t))).convert("RGBA")
        im.thumbnail((MAX_TEXTURE, MAX_TEXTURE))
        im.save(args.out / f"{t}.png")
    with ThreadPoolExecutor(8) as pool:
        list(pool.map(texture, textures))
    print(f"{len(args.models)} models, {len(textures)} textures")


if __name__ == "__main__":
    main()
