#!/usr/bin/env python3
"""
Write the recipe a player's app follows to make a preview pack from their own game.

  python write_recipe.py SCENE_DIR OUT.awrc --build 12.2.0.71601

A recipe is the pack without its art: abilities, timings and texts, then which files
to convert. It holds no models or textures of the game's, so it can ship. Read by
AwowLab/GameFiles/ArtExtractor.cpp; change both together.

  'AWRC' u32 version  u32 pack version  u32 encounter  u32 abilities
  str build  str name  u32 size + the pack's bytes from its build up to its directory
  models:  u32 count, [u32 id, u8 kind,
             0 effect:   u32 file, u16 count, u16 sequence...
             1 creature: u32 file, u32 skin * 4, u16 count, u16 animation...
             2 made by effect_meshes.py: 3 * (u32 size, bytes), u16 count, u32 texture...
             3 effect in a creature's skin: u32 file, u32 skin * 4, u16 count, u16 sequence...]
  files:   u32 count, [u32 id, MD5]      what each held in this build
  qualities: u8 count, [u32 largest texture, u32 size and MD5 of the pack it makes]
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import game_files
import pack_preview
from build_preview import POSED
from effect_meshes import DECAL
from trace_spell_visual import chunks, display_model
from export_scene import M2, low_mip

VERSION = 3
QUALITIES = (128, 512, 16384)     # smallest first; the last is everything the game has
p = struct.pack
blob = lambda b: p("<I", len(b)) + b


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("out", type=Path)
    game_files.add_arguments(ap)
    args = ap.parse_args()
    game = game_files.from_arguments(args)
    boss, abilities = (json.loads((args.scene / f).read_bytes()) for f in ("boss.json", "summary.json"))
    _, head, ids, _ = pack_preview.head(boss, abilities, args.scene)

    keep, needs, models = {}, set(), b""
    for i in (i for a in abilities for i in a["items"]):
        keep.setdefault(i["model"], set()).update(s["seq"] for s in i["play"] + i["release"])
    for i in ids:
        made = json.loads((args.scene / f"{i}.json").read_bytes())
        textures = {t["file"] for t in made["textures"]} - {0}
        needs |= textures
        if DECAL <= i < POSED:
            parts = pack_preview.model(made), *((args.scene / f"{i}.{e}").read_bytes() for e in ("vtx", "idx"))
            models += p("<IB", i, 2) + b"".join(map(blob, parts)) + pack_preview.many(sorted(textures), lambda t: p("<I", t))
            continue
        if i >= POSED:
            file, skins = display_model(game, i - POSED)
            anims = sorted({q["id"] for q in made["sequences"]})
            models += p("<IBI4I", i, 1, file, *(skins + [0] * 4)[:4]) + pack_preview.many(anims, lambda a: p("<H", a))
            needs |= M2(game, file, set(anims)).files()
        else:
            file = i
            skins = boss.get("skins", {}).get(str(i))
            models += p("<IBI", i, 3 if skins else 0, file) + (p("<4I", *(skins + [0] * 4)[:4]) if skins else b"")
            models += pack_preview.many(sorted(keep[i]), lambda s: p("<H", s))
            m2 = M2(game, file, None)
            m2.seqs = [q for q in m2.seqs if q["index"] in keep[i]]
            needs |= m2.files()
        levels = chunks(game.file(file))["SFID"]
        needs |= {file, *struct.unpack(f"<{len(levels) // 4}I", levels)} - {0}
    files = []
    for f in sorted(needs):
        try:
            files.append(p("<I", f) + hashlib.md5(game.file(f)).digest())
        except OSError as e:
            print(f"file {f} left out: {e}")

    def texture(size):
        def make(t):
            try:
                fmt, mips, data, image = low_mip(game.file(t), size)
            except OSError:
                return None
            return p("<HHBB", *image.size, mips, fmt) + data
        return make
    qualities = b""
    for size in QUALITIES:
        pack, _ = pack_preview.build(args.scene, texture(size))
        qualities += p("<II", size, len(pack)) + hashlib.md5(pack).digest()
        print(f"textures up to {size}: {len(pack) / 1e6:.1f} MB")

    args.out.write_bytes(
        b"AWRC" + p("<4I", VERSION, pack_preview.VERSION, boss.get("encounter", 0), len(abilities))
        + pack_preview.text(boss["build"]) + pack_preview.text(boss.get("name", "")) + blob(head)
        + p("<I", len(ids)) + models + p("<I", len(files)) + b"".join(files)
        + p("<B", len(QUALITIES)) + qualities)
    print(f"{args.out}: {len(ids)} models, {len(files)} files, {args.out.stat().st_size / 1e3:.0f} KB")


if __name__ == "__main__":
    main()
