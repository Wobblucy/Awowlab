#!/usr/bin/env python3
"""
Export the models a key lists to OBJ, straight from the local install, for bake_season_models.py.

  python export_models.py --build 12.2.0.71601 --key season_12.1_raid_fixes.json --out season_models

Writes model_<file>.obj as wow.export does (Y up), standing as at the start of the Stand
animation. The files are game art: they stay out of the repository.
"""
import argparse
import json
import sys
import tempfile
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE.parent / "ability-preview"), str(HERE.parent / "ability-preview" / "prototype")]
import game_files
from export_scene import M2


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    game_files.add_arguments(ap)
    ap.add_argument("--key", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    game = game_files.from_arguments(args)
    args.out.mkdir(parents=True, exist_ok=True)
    key = json.loads(args.key.read_text(encoding="utf-8"))
    for fdid in sorted({row["m2_fdid"] for row in key.values()}):
        with tempfile.TemporaryDirectory() as folder:
            model, raw = M2(game, fdid, {0}), Path(folder)
            model.export(raw, lowest=False, pose=model.arr(44)[0] > 0)
            v = np.frombuffer((raw / f"{fdid}.vtx").read_bytes(), np.uint8).reshape(-1, 48)[:, :12].copy().view("<f4")
            index = np.frombuffer((raw / f"{fdid}.idx").read_bytes(), "<u4")
            batches = json.loads((raw / f"{fdid}.json").read_text())["batches"]
        # Without glows and shadow cards, which would bake into solid sheets
        parts = [index[b["start"]:b["start"] + b["count"]] for b in batches if b["blend"] < 2 and not b["layer"]]
        faces = (np.concatenate(parts) if parts else index).reshape(-1, 3) + 1
        lines = ["v %.5f %.5f %.5f" % (x, z, -y) for x, y, z in v] + ["f %d %d %d" % tuple(f) for f in faces]
        (args.out / f"model_{fdid}.obj").write_text("\n".join(lines) + "\n")
        print(f"model_{fdid}.obj: {len(faces)} triangles")


if __name__ == "__main__":
    main()
