"""Ground decals and beams as small models, in the form export_scene.py writes.

The game draws these with code of its own; as models the app needs none for them.
Both are approximations from the tables: textures, colours, sizes, fades and scroll
speeds are the game's, how the layers combine is simplified to a plain product.
"""
import json
import math

import numpy as np

DECAL, BEAM = 0x20000000, 0x30000000      # added to a table id to make a model id
LOOP_MS = 20000                           # every scroll rate in use repeats within this
LIFE_MS = 60000                           # longer than any preview
SEGMENTS = 72
CHEST = 34                                # attachment a beam ends on
FACE_ABOUT_X = 0x10                       # bone flag: turn about its own X to the camera


def clip(model):
    """The one animation such a model has, as M2.seqs lists them."""
    return {0: {"id": 0, "index": 0, "duration": LIFE_MS, "loops": False}}


def key(times, values, interpolate=True, loop=-1):
    return {"i": interpolate, "g": loop, "s": {0: [times, values]}}


def layer(start, count, textures, order, tint, fade_ms):
    """One draw: up to three textures multiplied, added over what is behind."""
    return {"start": start, "count": count, "priority": order, "layer": order, "flags": 1 | 4 | 0x10, "blend": 3,
            "combiner": "mod_mod" if len(textures) > 1 else "mod", "uv": ["t1"] * len(textures), "edge": 0,
            "color": order, "tex": [t[0] for t in textures], "weight": [0xFFFF] * len(textures),
            "xform": [t[1] for t in textures]}, \
           {"rgb": key([0], tint, False), "a": key([0, max(1, round(fade_ms))], [0, 1])}


class Builder:
    def __init__(self):
        self.textures, self.xforms, self.batches, self.colors = [], [], [], []

    def texture(self, file, scale, rate):
        self.textures.append({"file": file, "wrap": 3})
        turns = [round(r * LOOP_MS / 1000) for r in rate]
        self.xforms.append({"t": key([0, LOOP_MS], [0, 0, 0, *turns, 0], loop=0), "r": None,
                            "s": key([0], [*scale, 1], False)})
        return len(self.textures) - 1, len(self.xforms) - 1

    def draw(self, start, count, textures, tint, fade_ms):
        batch, colour = layer(start, count, textures, len(self.batches), tint, fade_ms)
        self.batches.append(batch)
        self.colors.append(colour)

    def write(self, out, fdid, points, uv, indices, bone_flags=0):
        v = np.zeros(len(points), dtype=[("p", "<f4", 3), ("w", "u1", 4), ("b", "u1", 4), ("n", "<f4", 3), ("uv", "<f4", 4)])
        v["p"], v["w"][:, 0], v["n"][:, 2] = points, 255, 1
        v["uv"][:, :2] = v["uv"][:, 2:] = uv
        (out / f"{fdid}.vtx").write_bytes(v.tobytes())
        (out / f"{fdid}.idx").write_bytes(np.asarray(indices, "<u4").tobytes())
        (out / f"{fdid}.json").write_text(json.dumps({
            "fdid": fdid, "sequences": list(clip(fdid).values()), "loops": [LOOP_MS], "attachments": {},
            "bones": [{"flags": bone_flags, "parent": -1, "t": None, "r": None, "s": None, "pivot": [0, 0, 0]}],
            "colors": self.colors, "weights": [], "xforms": self.xforms, "textures": self.textures,
            "batches": self.batches, "particles": []}))
        return {t["file"] for t in self.textures}


def blend_set(game, builder, set_id):
    t = game.by_id("TextureBlendSet", {set_id}).get(set_id)
    if not t:
        return None, 0
    numbers = lambda name: [float(t[f"{name}_{i}"]) for i in range(3)]
    su, sv, ru, rv = map(numbers, ("TextureScaleU", "TextureScaleV", "TextureScrollRateU", "TextureScrollRateV"))
    files = [int(t[f"TextureFileDataID_{i}"]) for i in range(3)]
    # One picture is often listed twice to fill the slots; multiplying it by itself only darkens it
    keep = [i for i in range(3) if files[i] and files[i] not in files[:i]]
    return [builder.texture(files[i], (su[i], sv[i]), (ru[i], rv[i])) for i in keep], float(t["ModX_3"])


def decal(game, out, attach_id, radius):
    """A disc whose texture runs around it (across) and from its middle to its rim (down)."""
    attach = game.by_id("SpellVisualKitDecalAttach", {attach_id})[attach_id]
    props = int(attach["DecalPropertiesID"])
    p = game.by_id("DecalProperties", {props})[props]
    builder = Builder()
    around = np.arange(SEGMENTS + 1) / SEGMENTS
    ring = np.column_stack([np.cos(around * math.tau), np.sin(around * math.tau), np.zeros(SEGMENTS + 1)]) * radius
    points = np.concatenate([ring * 0.02, ring])
    repeats = max(1.0, round(float(p["Field_11_2_0_61476_022"]) * radius / 10))   # patterns round a 10 yard circle
    uv = np.concatenate([np.column_stack([around * repeats, np.full(SEGMENTS + 1, v)]) for v in (0.01, 0.99)])
    a = np.arange(SEGMENTS)
    b = a + SEGMENTS + 1
    indices = np.column_stack([a, b, b + 1, a, b + 1, a + 1]).ravel()
    for column in ("BotTextureBlendSetID", "TopTextureBlendSetID"):
        textures, boost = blend_set(game, builder, int(p[column]))
        if textures:
            builder.draw(0, len(indices), textures, [float(p["Gain"]) * boost] * 3, float(attach["FadeIn"]) * 1000)
    return builder.write(out, DECAL + attach_id, points, uv, indices)


def decal_radius(game, attach_id, difficulty, for_difficulty):
    """Yards: its own, or that of the spell it marks out. 0 when neither says."""
    attach = game.by_id("SpellVisualKitDecalAttach", {attach_id}).get(attach_id)
    if not attach:
        return 0
    if float(attach["Radius"]) > 0:
        return float(attach["Radius"])
    effects = for_difficulty(game.rows("SpellEffect", "SpellID", {int(attach["SpellID"]) or -1}), difficulty)
    ids = {int(e[f"EffectRadiusIndex_{i}"]) for e in effects for i in (0, 1)} - {0}
    return max((float(r["Radius"]) for r in game.by_id("SpellRadius", ids).values()), default=0)


def beam(game, out, effect_id, length):
    """A strip along +X that keeps its flat side to the camera."""
    chain_id = int(game.by_id("BeamEffect", {effect_id})[effect_id]["BeamID"])
    c = game.by_id("SpellChainEffects", {chain_id})[chain_id]
    files = [int(c[f"TextureFileDataID_{i}"]) for i in range(3)]
    builder = Builder()
    # The middle slot of these can be a distortion map, so the outline and the last picture are used
    picks = [files[0]] + [f for f in files[2:] if f and f != files[0]]
    lengths = [float(c[f"TextureRepeatLengthU_{i}"]) for i in range(3)]
    textures = [builder.texture(f, (length / repeat if repeat else 1, 1), (-1 if n else 0, 0))
                for n, (f, repeat) in enumerate(zip(picks, [0, lengths[2]]))]
    start, end = float(c["StartWidth"]) / 2, float(c["EndWidth"]) / 2
    points = [[0, start, 0], [0, -start, 0], [length, end, 0], [length, -end, 0]]
    uv = [[0, 0], [0, 1], [1, 0], [1, 1]]
    builder.draw(0, 6, textures, [2 * int(c[k]) / 255 for k in ("Red", "Green", "Blue")], 200)
    return builder.write(out, BEAM + effect_id, np.array(points, float), np.array(uv, float), [0, 1, 2, 2, 1, 3], FACE_ABOUT_X)
