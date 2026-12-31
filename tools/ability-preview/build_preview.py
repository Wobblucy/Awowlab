#!/usr/bin/env python3
"""
Build lightweight ability previews: description + timeline + small models.

  python build_preview.py OUT --build 12.2.0.71601 --encounter 2909 --plan-only
  python build_preview.py OUT --build 12.2.0.71601 --boss 146537 1315638 1315637
  python build_preview.py OUT --build 12.2.0.71601 --encounter 2909 --boss 147740 --phase-boss 4:146537

For each spell this writes OUT/<spell>.json (resolved description and a timeline
of model instances) and the models and textures they use. Everything is timed
from game data: SpellMisc (cast, duration, missile speed), SpellVisualEvent
(when each kit runs), AnimKitSegment (which animation plays, from where, at what
speed), SpellMissileMotion (flight paths) and the models' own sequence lengths.
Needs numpy, Pillow and lupa. Game data is read from the local install, see game_files.py.

An anim kit's speed can be negative. It then reverses the model's free-running
texture scrolls as well: Heavenfall's beam only falls because its kit plays at -0.5.

Kept small on purpose:
  textures  the game's own smaller mip levels (--texture, default 128px)
  meshes    the game's own lowest-detail skin
  boss      one posed mesh; no skeleton, animation or particles

Damage amounts are worked out from the game's scaling tables (boss_guide.py) and
rounded, and written as LFR/Normal/Heroic/Mythic with 0 where the ability isn't used. Amounts that scaling doesn't cover, such as healing, are dropped.

With --encounter the abilities are grouped as the boss guide has them: by phase,
and by the creature that casts them, which is posed in the boss's place.
"""
import argparse
import json
import math
import re
import struct
import sys
import zlib
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE / "prototype")]
import lupa
from PIL import Image

import game_files
import boss_guide
import creature_moves
import effect_meshes
from spell_facts import facts
from trace_spell_visual import display_model, for_difficulty, related_spells, trace
from export_scene import M2, low_mip

TABLES = ["AnimKitSegment", "SpellEffect", "SpellRadius", "SpellAuraOptions", "CreatureDisplayInfo", "SpellMissileMotion",
          "CreatureModelData", "JournalEncounter", "JournalEncounterSection", "JournalSectionXDifficulty",
          "DungeonEncounter", "MapDifficulty", "ContentTuning", "ContentTuningXExpected", "ExpectedStat", "ExpectedStatMod",
          "SpellVisualKitDecalAttach", "DecalProperties", "TextureBlendSet", "SpellChainEffects", "SpellCategories"]
MAX_MS = 8000          # cap for endless auras and very long channels
ENDLESS_MS = 5000
MARK_MS = 15000        # a mark that ends in a burst runs in full: it is the time players have. Longer is a phase
MOST_LOOKS = 2         # shown at once of spells a script picks from
HOLD, END = 158, 159   # the animations of an effect: it begins with 0
WARNING_MS = 4000      # an area up to this long, ended by a hit, is the hit's warning
HIT_MS = 500           # a script ticking faster is keeping watch, not hitting
HIGH = 5               # yards: a missile that ends higher up makes something that hangs there
NEARBY_IDS = 2000      # helpers the boss spell list misses sit just past its own ids
HINTS = HERE.parent.parent / "AwowLab/data/boss_spell_hints_12.2.json"
# SpellEffect.ImplicitTarget_0 of a burst: around where its caster or its target stands. 22, everyone near
# the caster, is left out: bosses use it to hit the whole raid.
BURST_AROUND = {18, 63}
PLACE = 87             # a chosen place. Damage there lands on the mark; summons and lasting areas may not
ADD_MS = 5000          # how long a creature an ability brings in is shown
ADD_APART = 4.0        # yards
DISTANCE = 14.0        # caster to target on the preview stage, yards
# Not world models: cameravignette (a full-screen overlay), invisible (a placeholder) and
# fadetoblack_camera (a solid black ball around the player's own camera).
SKIP = {1601271, 166432, 1417938}
POSED = 0x40000000     # added to a creature display to make the id of its posed model
OUR_BODY, NOT_IN_GUIDE, SEEN_IN_PULL = 1 << 29, 1 << 30, 1 << 31     # PhaseEntry.flags in PreviewPack.h
DAMAGE = "\0"          # an amount that can't be worked out


class Amount(float):
    """Damage: still damage after any sum it is part of."""


MARKED = re.compile("\x01([^\x02]*)\x02")    # how an Amount is left in a text until all_amounts


def short(v):
    """Three figures: 397K, 1.32M."""
    for size, unit in ((1e6, "M"), (1e3, "K")):
        if v >= size * 0.9995:
            digits = max(0, 2 - math.floor(math.log10(v / size) + 1e-9))
            n = f"{v / size:.{digits}f}"
            return (n.rstrip("0").rstrip(".") if "." in n else n) + unit
    return f"{v:.0f}"


def all_amounts(texts):
    """(description, whether it has damage) from one text per difficulty, None where the
    ability isn't used. The hardest difficulty's wording is kept, as it leaves nothing out;
    an amount is found in the others by its place, or where some have fewer, by the words
    before it. Numbers in those words can differ too ("for 10 sec")."""
    before = lambda piece: re.sub(r"[\d.]+", "#", piece)[-40:]
    known = [t for t in texts if t is not None]
    pieces = MARKED.split(known[-1])
    others = []
    for t in texts:
        parts = MARKED.split(t) if t is not None else []
        found = {}
        same = len(parts) == len(pieces)
        for k, (words, amount) in enumerate(zip(parts[0::2], parts[1::2])):
            found.setdefault(k if same else before(words), []).append(float(amount))
        others.append(found)
    out = pieces[0]
    for k in range(1, len(pieces), 2):
        values = [f[key].pop(0) if f.get(key := k // 2 if k // 2 in f else before(pieces[k - 1])) else 0 for f in others]
        out += "/".join(short(v) if v else "0" for v in values) + pieces[k + 1]
    return out, len(pieces) > 1


# ---------------------------------------------------------------- description
class Text:
    def __init__(self, game, difficulty, tuning=None):
        self.w, self.diff, self.tuning = game, difficulty, tuning

    def effect(self, spell, index):
        rows = [r for r in self.w.rows("SpellEffect", "SpellID", {spell}) if int(r["EffectIndex"]) == index]
        rows = for_difficulty(rows, self.diff)
        return rows[0] if rows else None

    def value(self, spell, kind, index):
        """One $-token's value as a float, DAMAGE, or None when unknown."""
        kind = kind.lower() if kind != "A" else "a"
        if kind == "d":
            misc = for_difficulty(self.w.rows("SpellMisc", "SpellID", {spell}), self.diff)
            d = self.w.by_id("SpellDuration", {int(misc[0]["DurationIndex"])}) if misc else {}
            return next((int(r["Duration"]) / 1000 for r in d.values()), None)
        if kind == "u":
            rows = for_difficulty(self.w.rows("SpellAuraOptions", "SpellID", {spell}), self.diff)
            return float(rows[0]["CumulativeAura"]) if rows else None
        e = self.effect(spell, index - 1)
        if e is None:
            return None
        if kind == "t":
            return int(e["EffectAuraPeriod"]) / 1000 or None
        if kind == "a":
            r = self.w.by_id("SpellRadius", {int(e["EffectRadiusIndex_0"]) or int(e["EffectRadiusIndex_1"])})
            return next((float(x["Radius"]) if float(x["Radius"]) >= 0.5 else None for x in r.values()), None)
        if kind in "smow":
            amount = self.tuning.amount(e, self.diff) if self.tuning else None
            if amount:
                return Amount(amount)
            # Direct damage, or a periodic/absorb aura: a coefficient, not a number.
            if int(e["Effect"]) in (2, 7, 9, 10) or int(e["EffectAura"]) in (3, 8, 53, 69, 301):
                return DAMAGE
            return abs(float(e["EffectBasePointsF"]))
        return None

    def resolve(self, spell, text=None, depth=0):
        if text is None:
            row = self.w.by_id("Spell", {spell}).get(spell)
            text = row["Description_lang"] if row else ""
        if depth > 4:
            return ""
        name = lambda m: (self.w.by_id("Spell", {int(m[1])}).get(int(m[1])) or {}).get("Name_lang", "")
        text = re.sub(r"\$@spellname(\d+)", name, text)
        text = re.sub(r"\$@spelldesc(\d+)", lambda m: self.resolve(int(m[1]), None, depth + 1), text)
        text = re.sub(r"\$@spellicon\d+|\$@spelltooltip\d+", "", text)
        text = re.sub(r"\|c[0-9a-fA-F]{8}|\|r|\|T.*?\|t", "", text)

        def choose(m):
            yes = any(int(d) == self.diff for d in re.findall(r"diff(\d+)", m[1]))
            return m[2] if yes else m[3]
        text = re.sub(r"\$\?([^\[]*)\[([^\]]*)\]\??\[([^\]]*)\]", choose, text)

        token = r"\$(\d+)?([a-zA-Z])(\d*)"
        get = lambda m: self.value(int(m[1]) if m[1] else spell, m[2], int(m[3] or 1))

        def show(v):
            return f"\x01{v!r}\x02" if isinstance(v, Amount) else DAMAGE if v == DAMAGE else "?" if v is None else f"{v:.2f}".rstrip("0").rstrip(".")

        def expr(m):
            vals = []
            body = re.sub(token, lambda t: vals.append(get(t)) or (f"({vals[-1]:.6f})" if isinstance(vals[-1], float) else f"({vals[-1]})"), m[1])
            if DAMAGE in vals:
                return DAMAGE
            if None in vals or not re.fullmatch(r"[\d.\s()+\-*/]+", body) or "**" in body:
                return "?"
            try:
                total = float(eval(body, {"__builtins__": {}}))  # digits and operators only
                return show(Amount(total) if any(isinstance(v, Amount) for v in vals) else total)
            except (SyntaxError, ZeroDivisionError, TypeError):
                return "?"
        text = re.sub(r"\$\{([^}]*)\}(?:\.\d)?", expr, text)

        def simple(m):
            v = get(m)
            return show(v) + (" sec" if m[2] == "d" and v is not None else "")
        text = re.sub(r"\$[lL]([^:;]*):([^;]*);", r"\2", text)
        text = re.sub(token, simple, text)
        text = re.sub(r"(up to |an additional )?" + DAMAGE + r"\s*", lambda m: "additional " if m[1] and "add" in m[1] else "", text)
        # What the tables leave open is left unsaid: "every ? sec", "by ?%"
        text = re.sub(r" within [?0] yards( of)?", lambda m: " near" if m[1] else " nearby", text)
        text = re.sub(r" (every|for|by|up to) \?( sec|%)?(?=[\s.,])", "", text)
        text = re.sub(r"(inflicting|inflicts) \? ", r"\1 ", text)
        return re.sub(r"[ \t]+", " ", text.replace("\r", "")).strip()


# ---------------------------------------------------------------- animation
def play(seqs, anim, at, length=None, start=0, speed=1.0):
    q = seqs.get(anim) or seqs.get(0) or next(iter(seqs.values()), None)
    if q is None:
        return None
    return {"at": round(at), "seq": q["index"], "from": start, "speed": speed,
            "dur": q["duration"], "loop": q["loops"], "len": length}


def kit_playlist(game, kit, seqs, length, notes, chained=False):
    """Flatten an anim kit into [(time, sequence...)] covering length ms, plus what
    starts when the kit is released. chained, for effects: whatever their files say, one
    begins once, holds and ends, where a creature stays with the first until released."""
    segs = sorted(game.rows("AnimKitSegment", "ParentAnimKitID", {kit}), key=lambda r: int(r["OrderIndex"]))
    if not segs:
        notes["empty anim kit"] += 1
        return None
    out, release, at, i, ends = [], [], 0.0, 0, {}
    while i < len(segs) and at < max(length, 1) and len(out) < 100:
        s = segs[i]
        speed = float(s["Speed"])
        q = seqs.get(int(s["AnimID"])) or seqs.get(0)
        if q is None:
            return None
        start_cond, end_cond = int(s["StartCondition"]), int(s["EndCondition"])
        if start_cond == 1:
            notes["anim kit start condition 1"] += 1
        begin = at + int(s["StartConditionDelay"])
        out.append(play(seqs, int(s["AnimID"]), begin, start=int(s["AnimStartTime"]), speed=speed))
        if end_cond == 3 or chained and end_cond == 2 and int(s["EndConditionDelay"]):      # after a fixed time
            at = begin + int(s["EndConditionDelay"])
        elif end_cond == 1 or chained and not end_cond and int(s["AnimID"]) != HOLD \
                and i + 1 < len(segs) and int(segs[i + 1]["AnimID"]) != END:    # after playing N times
            at = begin + q["duration"] / max(abs(speed), .01) * max(1, int(s["EndConditionParam"]))
        else:                  # runs until the kit is released
            if end_cond not in (0, 4):
                notes[f"anim kit end condition {end_cond}"] += 1
            release = [play(seqs, int(n["AnimID"]), 0, start=int(n["AnimStartTime"]), speed=float(n["Speed"]))
                       for n in segs[i + 1:i + 2]]
            break
        loop = int(s["LoopToSegmentIndex"])
        i = loop if loop >= 0 else i + 1
        if at == begin and loop >= 0:
            break
    return out, release


def model_playlist(game, effect, seqs, length, notes):
    if effect.get("animKit"):
        got = kit_playlist(game, effect["animKit"], seqs, length, notes, chained=True)
        if got:
            return got
    first, loop, last = effect.get("anims", (-1, -1, -1))
    first, loop, last = first if first >= 0 else 0, loop if loop >= 0 else 158, last if last >= 0 else 159
    out, at = [], 0
    if first in seqs:
        out.append(play(seqs, first, 0))
        at = seqs[first]["duration"]
    if loop in seqs and loop != first:
        out.append(play(seqs, loop, at if out else 0))
    if not out:
        out.append(play(seqs, 0, 0))
    return [x for x in out if x], [play(seqs, last, 0)] if last in seqs else []


# ---------------------------------------------------------------- missiles
FLIGHT_KEYS = 48


def flight(game, motion, ms, notes):
    """Bake a SpellMissileMotion script into keyframes, one list per missile.

    The game moves missiles with small Lua scripts stored in the table. A key is
    [front, right, up, yaw, pitch, roll, scale], relative to the straight line.
    """
    row = game.by_id("SpellMissileMotion", {motion}).get(motion) if motion else None
    if not row or not row["ScriptBody"].strip():
        return [None] * (max(1, min(int(row["MissileCount"]), 12)) if row else 1)
    count, paths = max(1, min(int(row["MissileCount"]), 12)), []
    deg = lambda f: lambda a: f(math.radians(a))
    for index in range(count):
        # Game data, but still a script: no Lua libraries and no way back into Python.
        lua = lupa.LuaRuntime(register_eval=False, register_builtins=False,
                              attribute_filter=lambda o, n, s: (_ for _ in ()).throw(AttributeError(n)))
        g = lua.globals()
        for name in list(g.keys()):
            if name not in ("math", "_G"):
                g[name] = None
        base = {"sin": deg(math.sin), "cos": deg(math.cos), "tan": deg(math.tan), "abs": abs, "sqrt": math.sqrt,
                "min": min, "max": max, "floor": math.floor, "ceil": math.ceil, "pi": math.pi, "mod": math.fmod,
                "pow": math.pow, "exp": math.exp, "missileIndex": index, "missileCount": count,
                "startDistance": DISTANCE}
        for k in range(1, 6):
            base[f"rand{k}"] = zlib.crc32(f"{motion}/{index}/{k}".encode()) / 2**32  # repeatable
        keys = []
        try:
            for k in range(FLIGHT_KEYS + 1):
                p = k / FLIGHT_KEYS
                for name, v in {**base, "progress": p, "time": p * ms / 1000, "distanceToImpactPos": DISTANCE * (1 - p),
                                "distanceToFirePos": DISTANCE * p, "transFront": 0, "transRight": 0, "transUp": 0,
                                "transAngle": 0, "transMag": 0, "modelYaw": 0, "modelPitch": 0, "modelRoll": 0,
                                "scale": 1}.items():
                    g[name] = v
                lua.execute(row["ScriptBody"])
                a, mag = math.radians(g.transAngle), g.transMag
                keys.append([round(float(v), 3) for v in (
                    g.transFront, g.transRight + mag * math.sin(a), g.transUp + mag * math.cos(a),
                    math.radians(g.modelYaw), math.radians(g.modelPitch), math.radians(g.modelRoll), g.scale)])
        except (lupa.LuaError, TypeError, ValueError, ArithmeticError) as e:
            notes[f"missile script {motion} failed: {str(e)[:60]}"] += 1
            keys = None
        paths.append(keys)
    return paths


# ---------------------------------------------------------------- timeline
def spell_clock(spell, begin, longest=MAX_MS):
    """Absolute ms at which each SpellVisualEvent of one spell happens."""
    dur = spell["durationMs"]
    dur = ENDLESS_MS if dur < 0 else min(dur, longest)
    cast = begin + spell["castMs"]
    launch = cast + spell["launchMs"]
    speed = spell["speed"]
    travel = speed * 1000 if spell["speedIsTime"] else DISTANCE / speed * 1000 if speed > 0 else 0
    if not speed and any(any(v["missiles"]) for v in spell["visuals"]):
        travel = 1000  # launched by a server script; the tables do not say how fast
    hit = launch + min(travel, MAX_MS)
    return {"precast start": begin, "precast end": cast, "cast": cast, "travel start": launch,
            "travel end": hit, "impact": hit, "aura start": hit, "aura end": hit + dur,
            "areatrigger start": hit, "areatrigger end": hit + dur, "area occupied": hit,
            "area vacant": hit + dur, "channel start": cast, "channel end": cast + dur,
            "ramp up": hit, "ramp down": hit + dur}


def made_model(game, x, difficulty, made):
    """The model id standing in for a decal or beam, or 0. made collects {id: how to write it}."""
    if x["type"] == "decal":
        radius = effect_meshes.decal_radius(game, x["id"], difficulty, for_difficulty)
        if not radius:
            return 0
        made[effect_meshes.DECAL + x["id"]] = lambda out: effect_meshes.decal(game, out, x["id"], radius)
        return effect_meshes.DECAL + x["id"]
    if x["type"] == "beam" and x.get("beam"):
        made[effect_meshes.BEAM + x["id"]] = lambda out: effect_meshes.beam(game, out, x["id"], DISTANCE)
        return effect_meshes.BEAM + x["id"]
    return 0


def after_the_tell(game, chosen, shows, notes):
    """(chosen with bursts moved to when their tell runs out, {ids of those bursts}, {ids of the tells}).

    Nothing in the tables orders an ability's helpers, but one pattern is telling: a
    timed marker on a player, and an instant burst around the burst's own caster or
    target. That is then the player, or whatever came down on the marker, and not the
    boss, so the burst belongs on the marked spot at the moment the marker ends.
    """
    # A debuff that hurts all along is what the burst leaves behind, not its warning, and
    # one that sets a spell off every so often has its hits during it
    hurts = lambda s: any(int(e["EffectAura"]) in (3, 53, 23, 227) or int(e["EffectAura"]) == 226 and int(e["EffectAuraPeriod"]) >= HIT_MS for e in game.rows("SpellEffect", "SpellID", {s["id"]}))
    marks = [(s, begin) for s, begin in chosen if 0 < s["durationMs"] <= MARK_MS and not hurts(s) and any(
        e["start"] == "aura start" and e["on"] == "target" and any(map(shows, e["effects"]))
        for v in s["visuals"] for e in v["events"])]
    if not marks:
        return chosen, set(), set()
    lands = max(spell_clock(s, begin, MARK_MS)["aura end"] for s, begin in marks)
    out, bursts = [], set()
    for n, (s, begin) in enumerate(chosen):
        around_itself = any(int(e["ImplicitTarget_1"]) and (int(e["ImplicitTarget_0"]) in BURST_AROUND
                                                            or int(e["ImplicitTarget_0"]) == PLACE and int(e["Effect"]) == 2)
                            for e in game.rows("SpellEffect", "SpellID", {s["id"]}))
        if n and not s["durationMs"] and around_itself and any(
                any(map(shows, e["effects"])) for v in s["visuals"] for e in v["events"]):
            begin = lands
            bursts.add(s["id"])
            notes["burst after its tell"] += 1
        out.append((s, begin))
    return out, bursts, {s["id"] for s, _ in marks} if bursts else set()


def art(game, spell, difficulty):
    """What a spell draws, to tell two that look the same."""
    return {x.get("model") or (x["type"], made_model(game, x, difficulty, {})) for v in spell["visuals"] for e in v["events"]
            for x in e["effects"] if x.get("model") or made_model(game, x, difficulty, {})} \
        | {m for v in spell["visuals"] for m in v["missiles"] if m}


def shape(spell):
    """How a spell's effects are laid out, whatever they are. One of four runes has the same as the others."""
    return (spell["castMs"], spell["durationMs"], tuple(sorted(
        (e["start"], e["on"], x["type"], x.get("attachment", -1)) for v in spell["visuals"] for e in v["events"] for x in e["effects"]
        if x.get("model") not in SKIP)))


def parts(result, clock, have, difficulty, game, notes):
    """([(helper, when it begins)], when the ability hits or None) for those whose whole text
    is the ability's own, so they are part of it. The tables don't order them, but how they
    work does: one with a cast is the ability being cast, an area or a mark follows, and an
    instant hit ends the area. One that short was the warning, so what hurts comes then too."""
    drawn = set().union(*(art(game, s, difficulty) for s in result["spells"] if s["id"] in have)) - SKIP
    # Spells that do nothing but show something are a script's to pick from, one for each kind of creature
    only_looks = lambda s: not s["castMs"] and not s["durationMs"] and all(
        int(e["Effect"]) == 3 for e in game.rows("SpellEffect", "SpellID", {s["id"]}))
    looks = 0
    found, shapes = [], {shape(s) for s in result["spells"] if s["id"] in have}
    for s in sorted((s for s in result["spells"] if s["via"] == "part" and s["id"] not in have),
                    key=lambda s: (not s["castMs"], s["id"])):
        new = art(game, s, difficulty) - SKIP - drawn
        # A copy for another target or difficulty, or another of a set players get one each of
        if not new or shape(s) in shapes and s["durationMs"] or only_looks(s) and looks == MOST_LOOKS:
            notes["another of the same"] += bool(new)
            continue
        looks += only_looks(s)
        drawn |= new
        shapes.add(shape(s))
        found.append(s)
    starts = lambda s: {e["start"] for v in s["visuals"] for e in v["events"] if e["effects"]}
    areas = [s for s in found if "areatrigger start" in starts(s) and 0 < s["durationMs"] <= MARK_MS]
    over = max((clock["cast"] + s["durationMs"] for s in areas), default=clock["cast"])
    out = []
    for s in found:
        if s["castMs"]:
            begin = max(0, clock["cast"] - s["castMs"])
        elif s in areas:
            begin = clock["cast"]
        else:
            begin = over if not s["durationMs"] else clock["impact"]
        out.append((s, begin))
        notes["part of the ability"] += 1
    warned = 0 < over - clock["cast"] <= WARNING_MS and any(not s["castMs"] and not s["durationMs"] for s in found)
    return out, over if warned else None


def plan(game, result, seqs_of, notes, helpers, id_range, difficulty, made, others=()):
    """Timeline items for the spell and the helpers known to belong to it: those its
    tooltip reads from or that have its text, and helpers, {spell: kind} from the boss
    spell list. others: spells that share its name but are another ability's."""
    root = next(s for s in result["spells"] if s["via"] == "requested")
    clock = spell_clock(root, 0)
    # A debuff, buff or triggered spell lands when the ability does; anything else fires with the cast.
    when = lambda s: clock["impact" if helpers.get(s["id"]) in ("debuff", "buff") or s["via"] == "trigger" else "cast"]
    chosen = [(root, 0)] + [(s, when(s)) for s in result["spells"] if s["via"] in ("tooltip", "encounter", "trigger")]
    has_model = lambda s: any(x.get("model") or made_model(game, x, difficulty, {}) for v in s["visuals"] for e in v["events"] for x in e["effects"]) \
        or any(any(v["missiles"]) for v in s["visuals"])
    confidence = "direct" if has_model(root) else \
        "encounter" if any(has_model(s) and s["via"] == "encounter" for s, _ in chosen) else "tooltip"
    known = any(has_model(s) for s, _ in chosen)
    linked, hits_at = parts(result, clock, {s["id"] for s, _ in chosen}, difficulty, game, notes)
    if hits_at is not None:
        hurts = lambda s: any(int(e["Effect"]) == 2 for e in game.rows("SpellEffect", "SpellID", {s["id"]}))
        chosen = [(s, hits_at if s["via"] == "tooltip" and begin == clock["cast"] and hurts(s) else begin) for s, begin in chosen]
        notes["hits when its warning ends"] += 1
    chosen += linked
    if not known or confidence == "encounter":
        # Names are reused across expansions; an encounter's own spells were made
        # together, so one outside their id range is reported and not used. The boss
        # spell list rarely has every helper, so its finds are added to, not trusted alone.
        have, guessed = {s["id"] for s, _ in chosen}, False
        for s in result["spells"]:
            if s["id"] in have or s["via"] == "part" or s["id"] in others:
                continue
            if id_range[0] <= s["id"] <= id_range[1]:
                chosen.append((s, when(s)))
                guessed |= has_model(s)
            elif has_model(s):
                notes["same name outside the encounter"] += 1
        confidence = confidence if known else "name match" if guessed else "tooltip"
    shows = lambda x: x.get("model") or made_model(game, x, difficulty, {})
    chosen, bursts, tells = after_the_tell(game, chosen, shows, notes)
    # How far over their target a spell's missiles end. What is there then is up there too, and so is an area that
    # is part of the same ability: lances that meet over somebody, and the hammer they make.
    ends = {s["id"]: max((f["impactOffset"][2] for v in s["visuals"] for m, f in zip(v["missiles"], v["flights"]) if m), default=0) for s, _ in chosen}
    over = max((ends[s["id"]] for s, _ in chosen if s["via"] == "part"), default=0)
    over = over if over >= HIGH else 0
    struck = [clock[e["start"]] for v in root["visuals"] for e in v["events"] if e["start"] == "aura end" and e["on"] == "target" and any(map(shows, e["effects"]))]
    items = []
    for spell, begin in chosen:
        t = spell_clock(spell, begin, MARK_MS if spell["id"] in tells else MAX_MS)
        for v in spell["visuals"]:
            for m, f in zip(v["missiles"], v["flights"]):
                ms = t["impact"] - t["travel start"]
                if m and m not in SKIP and ms > 0 and seqs_of(m):
                    pl, rel = model_playlist(game, {}, seqs_of(m), ms, notes)
                    for path in flight(game, f["motion"], ms, notes):
                        items.append({"model": m, "on": "missile", "start": t["travel start"], "end": t["impact"],
                                      "attachment": f["to"], "fromAttachment": f["from"], "path": path,
                                      "castOffset": f["castOffset"], "offset": f["impactOffset"],
                                      "play": pl, "release": rel, "scale": 1, "spell": spell["id"]})
            for e in v["events"]:
                if e["start"] not in t:
                    notes[f"event {e['start']}"] += 1
                    continue
                start = t[e["start"]] + e["startMs"]
                for x in e["effects"]:
                    stand_in = made_model(game, x, difficulty, made)
                    if stand_in:
                        beam = x["type"] == "beam"
                        # A beam's own length and direction take it from the caster to the target
                        x = {"type": x["type"], "model": stand_in, "delay": 0, "offset": [0, 0, 0], "rotation": [0, 0, 0],
                             "scale": 1, "attachment": effect_meshes.CHEST if beam else -1, "onCaster": beam or e["on"] == "caster"}
                    elif x["type"] in ("beam", "rope", "barrage", "decal", "procedural", "dissolve", "clone"):
                        notes[f"{x['type']} effect skipped"] += 1
                    m = x.get("model")
                    if not m or m in SKIP:
                        continue
                    seqs = seqs_of(m)
                    if not seqs:
                        notes["model without usable animation"] += 1
                        continue
                    one_shot = e["end"] in ("one shot", "none")
                    begin_ms = start + x["delay"] * 1000
                    end = MAX_MS + start if one_shot else t.get(e["end"], start) + e["endMs"]
                    pl, rel = model_playlist(game, x, seqs, end - begin_ms, notes)
                    if one_shot:
                        # Runs once: first animation, or the kit's fixed-time segments.
                        last = pl[-1]
                        if x.get("animKit") and len(pl) > 1:
                            end = begin_ms + min(last["at"] + last["dur"] / max(abs(last["speed"]), .01), MAX_MS)
                        else:
                            pl, end = pl[:1], begin_ms + pl[0]["dur"] / max(abs(pl[0]["speed"]), .01)
                            rel = []
                    if end - begin_ms < 1:
                        end = begin_ms + pl[0]["dur"]
                    hangs = over and e["start"] == "areatrigger start" and spell["via"] == "part"
                    up = over if hangs else ends[spell["id"]] if e["start"] in ("impact", "travel end") and ends[spell["id"]] >= HIGH else 0
                    if up:
                        notes["over its target"] += 1
                    if hangs and struck:
                        end = min(end, struck[0])       # it comes down on them
                    items.append({"model": m, "on": "caster" if x.get("onCaster", e["on"] == "caster") and spell["id"] not in bursts else "target",
                                  "attachment": x["attachment"], "offset": [*x["offset"][:2], x["offset"][2] + up], "yaw": x["rotation"][0],
                                  "pitch": x["rotation"][1], "roll": x["rotation"][2], "scale": x["scale"] or 1,
                                  "start": round(begin_ms), "end": round(end), "play": pl, "release": rel,
                                  "spell": spell["id"], **({"falls": True} if hangs and struck else {})})
    unique = {json.dumps(i, sort_keys=True): i for i in items}
    items = sorted(unique.values(), key=lambda i: i["start"])
    own_cast = any(s["via"] == "part" and s["castMs"] for s, _ in chosen)      # charging up, then what comes of it
    total = min(max((i["end"] for i in items), default=0) + 800, (MARK_MS if tells or own_cast else MAX_MS) + 3000)
    return items, total, confidence


def encounter_links(game, encounter, hints):
    """({ability: {helper: kind}}, the encounter's id range) from the app's boss spell list.

    The list is keyed by the log's encounter id, the journal by its own.
    """
    logged = int(game.by_id("JournalEncounter", {encounter})[encounter]["DungeonEncounterID"])
    entries = {a["spell"]: a for a in json.loads(hints.read_text(encoding="utf-8"))["abilities"].get(str(logged), [])}
    links = {}
    for spell, a in entries.items():
        owner, seen = a.get("of"), {spell}
        while owner in entries and entries[owner].get("of") and owner not in seen:
            seen.add(owner)
            owner = entries[owner]["of"]
        if owner:
            links.setdefault(owner, {})[spell] = a["kind"]
    return links, (min(entries, default=0) - NEARBY_IDS, max(entries, default=0) + NEARBY_IDS)


def encounter_spells(game, encounter):
    sections = sorted(game.rows("JournalEncounterSection", "JournalEncounterID", {encounter}),
                      key=lambda r: int(r["OrderIndex"]))
    return list(dict.fromkeys(int(r["SpellID"]) for r in sections if int(r["SpellID"])))


def floor(path, out):
    """Copy an encounter floor and return its size in yards along world X and Y.

    Takes the app's own files, encounter_<id>_x<cx>_y<cy>_s<scale>.png, and sizes them
    as EncounterTextureManager::calculateEncounterBounds does.
    """
    m = re.fullmatch(r"encounter_\d+_x-?[\d.]+_y-?[\d.]+_s([\d.]+)\.png", path.name)
    if not m:
        sys.exit(f"{path.name} is not named encounter_<id>_x<x>_y<y>_s<scale>.png")
    image = Image.open(path).convert("RGBA")
    scale = float(m[1])
    size = [scale, scale * image.width / image.height]
    image.thumbnail((2048, 2048))
    image.save(out / "floor.png")
    return size


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path)
    ap.add_argument("spells", nargs="*", type=int)
    game_files.add_arguments(ap)
    ap.add_argument("--encounter", type=int, help="every spell in this JournalEncounter")
    ap.add_argument("--casts", type=int, nargs="*", default=[], help="more spells its creatures cast, for how they move")
    ap.add_argument("--hints", type=Path, default=HINTS, help="the app's boss spell list")
    ap.add_argument("--boss", type=int, help="creature display to pose as the caster")
    ap.add_argument("--look", action="append", default=[], metavar="NAME=DISPLAY",
                    help="one more creature of the fight, for the replay; those the journal pictures are always in")
    ap.add_argument("--phase-boss", action="append", default=[], metavar="N:DISPLAY",
                    help="another display for the boss in the guide's Nth phase")
    ap.add_argument("--done-by", nargs="*", default=[], metavar="SPELL=NAME=DISPLAY",
                    help="a creature that this ability brings in, and that does what the guide has under it")
    ap.add_argument("--drawn-as", nargs="*", default=[], metavar="SPELL=CAST=DISPLAY=SHRINK",
                    help="show an ability as another of its casts, by the boss in a body the guide doesn't have, so many "
                         "times smaller than in the game")
    ap.add_argument("--hidden", nargs="*", default=[], metavar="SPELL[:seen]",
                    help="abilities the guide leaves out, in a phase of their own; seen: in a real pull")
    ap.add_argument("--floor", type=Path, help="encounter_<id>_x_y_s.png from PNG/EncounterMaps")
    ap.add_argument("--difficulty", type=int, default=16)
    ap.add_argument("--texture", type=int, default=128, help="largest texture size (default 128)")
    ap.add_argument("--plan-only", action="store_true", help="timelines and descriptions, no textures or meshes")
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    game = game_files.from_arguments(args)
    game.fetch_tables(TABLES)
    hidden = {int(x.split(":")[0]): x.endswith(":seen") for x in args.hidden}
    spells = args.spells + (encounter_spells(game, args.encounter) if args.encounter else []) + list(hidden)

    links, id_range = encounter_links(game, args.encounter, args.hints) if args.encounter else ({}, None)

    traced = {}
    for s in spells:
        if s in game.by_id("Spell", {s}):
            traced[s] = trace(game, s, args.difficulty, links.get(s, {}))
        else:
            print(f"{s}: not in this build's Spell table, skipped")
    ids = {x["model"] for r in traced.values() for s in r["spells"] for v in s["visuals"]
           for e in v["events"] for x in e["effects"] if x.get("model")}
    ids |= {m for r in traced.values() for s in r["spells"] for v in s["visuals"] for m in v["missiles"] if m}
    worn = {f: s for r in traced.values() for f, s in r["skins"].items()}
    models, failed = {}, {}

    def load(fdid):
        try:
            models[fdid] = M2(game, fdid, None)
        except Exception as e:  # one unreadable model must not stop the batch
            failed[fdid] = repr(e)
    with ThreadPoolExecutor(3) as pool:
        list(pool.map(load, sorted(ids)))
    seqs_of = lambda m: {q["id"]: q for q in models[m].seqs} if m in models else effect_meshes.clip(m) if m in made else {}

    made = {}
    encounter = game.by_id("JournalEncounter", {args.encounter})[args.encounter] if args.encounter else None
    tuning = boss_guide.Tuning(game, int(encounter["DungeonEncounterID"])) if encounter else None
    if tuning:
        print("a 100% spell hits for", {d: round(v) for d, v in tuning.full_hit.items()})
    phases, casters = [], []
    brings = boss_guide.adds(game, args.encounter) if args.boss and args.encounter else {}
    done_by = {int(s): (n, int(d)) for s, n, d in (x.split("=") for x in args.done_by)}
    drawn_as = {int(s): (int(cast), int(d), float(k)) for s, cast, d, k in (x.split("=") for x in args.drawn_as)}
    for s, (n, display) in done_by.items():
        brings.setdefault(s, {})[display] = n
    if args.boss:
        in_phase = {int(n): int(d) for n, d in (x.split(":") for x in args.phase_boss)}
        name_of = lambda s: (game.by_id("Spell", {s}).get(s) or {}).get("Name_lang", "")
        phases, casters = boss_guide.phases(game, args.encounter, args.boss, in_phase, name_of, done_by) if args.encounter else \
            ([{"name": "", "entries": [{"spell": s, "caster": 0, "group": "", "depth": 0, "difficulties": 15, "flags": 0}
                                       for s in traced]}], [("", args.boss)])
        if hidden:
            phases.append({"name": "Not in the boss guide", "entries": [
                {"spell": s, "caster": 0, "group": "", "depth": 0, "difficulties": 15,
                 "flags": NOT_IN_GUIDE | (SEEN_IN_PULL if seen else 0)} for s, seen in hidden.items() if s in traced]})
        for e in (e for f in phases for e in f["entries"] if e["spell"] in drawn_as):
            body = (casters[e["caster"]][0], drawn_as[e["spell"]][1])
            if body not in casters:
                casters.append(body)
            e["caster"], e["flags"] = casters.index(body), e["flags"] | OUR_BODY
    if args.boss and args.encounter:     # the replay shows the rest too
        looks = [(r["Name_lang"], int(r["CreatureDisplayInfoID"])) for r in
                 game.rows("JournalEncounterCreature", "JournalEncounterID", {args.encounter})]
        looks += [(n, int(d)) for n, d in (x.rsplit("=", 1) for x in args.look)]
        for name, display in looks:
            if display and name and name not in {n for n, _ in casters}:
                casters.append((name, display))
    on = Counter()
    for e in (e for f in phases for e in f["entries"]):
        on[e["spell"]] |= e["difficulties"]
    # Two bosses' Consume: what is one ability's by its text isn't the other's by its name
    others_of = lambda s: {x for a in traced if a != s for x in (a, *game.parts.get(a, []))} - set(game.parts.get(s, []))
    texts, used, summary = [Text(game, d, tuning) for d in boss_guide.DIFFICULTIES], {}, []
    for s, result in traced.items():
        notes = Counter()
        items, total, confidence = plan(game, result, seqs_of, notes, links.get(s, {}), id_range or (s - 25000, s + 25000),
                                        args.difficulty, made, others_of(s))
        cast_ms = next((x["castMs"] for x in result["spells"] if x["id"] == s), 0)
        if s in drawn_as:
            cast, _, shrink = drawn_as[s]
            items = [i for i in items if i["spell"] == cast]
            for i in items:
                i["scale"] /= shrink
                i["offset"] = [v / shrink for v in i["offset"]]
            total, cast_ms = max(i["end"] for i in items) + 800, next(x["castMs"] for x in result["spells"] if x["id"] == cast)
        if brought := brings.get(s):
            root = next((x for x in result["spells"] if x["id"] == s), None)
            at = round(spell_clock(root, 0)["cast"]) if root else 0
            for n, display in enumerate(brought):
                items.append({"model": POSED + display, "on": "target", "attachment": -1, "start": at,
                              "offset": [2.0, ADD_APART * (n - (len(brought) - 1) / 2), 0], "end": max(at + ADD_MS, round(total)),
                              "play": [], "release": [], "scale": 1, "yaw": math.pi, "spell": s})
            total = max(i["end"] for i in items[-len(brought):])
            confidence = "direct" if len(items) == len(brought) else confidence
        name = result["spells"] and next(x["name"] for x in result["spells"] if x["id"] == s)
        used_on = on[s] or 15
        description, estimated = all_amounts([t.resolve(s) if used_on >> i & 1 else None for i, t in enumerate(texts)])
        out = {"spell": s, "name": name, "description": description, "estimated": estimated, "lengthMs": round(total),
               "castMs": cast_ms,
               "facts": sorted(facts(game, {i: via for i, (_, via) in related_spells(game, s, links.get(s, {})).items()},
                                     for_difficulty, args.difficulty)),
               "confidence": confidence if items else "nothing to show", "boss": args.boss, "items": items,
               "adds": list(dict.fromkeys(brings.get(s, {}).values())), "notes": dict(notes)}
        (args.out / f"{s}.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
        summary.append(out)
        for i in items:
            used.setdefault(i["model"], set()).update(p["seq"] for p in i["play"] + i["release"])
        print(f"{s:>8} {name[:28]:<28} {out['confidence']:<15} {len(items):>2} items {total/1000:>5.1f}s {dict(notes) or ''}")
    print(Counter(o["confidence"] for o in summary))
    if failed:
        print("unreadable models:", failed)
    (args.out / "summary.json").write_text(json.dumps(summary), encoding="utf-8")
    if args.plan_only:
        return

    textures, sizes = set(), Counter()
    jobs = [(m, models[m], used[m], False) for m in used if m in models]
    for m in used:
        if m in made:
            textures |= made[m](args.out)
    posed_scale, creatures = {}, {}
    casts = {}
    if encounter:
        logged = json.loads(args.hints.read_text(encoding="utf-8"))["abilities"].get(encounter["DungeonEncounterID"], [])
        known = set(traced) | {a["spell"] for a in logged} | set(args.casts)
        names = {r["Name_lang"] for r in game.by_id("Spell", known).values()} | {
            r["Title_lang"] for r in game.rows("JournalEncounterSection", "JournalEncounterID", {args.encounter})}
        casts = creature_moves.spells(game, known, names - {""})
    clock = creature_moves.times(game, set(casts))

    def own_casts(display):
        """A creature that is only there for some abilities needs no more moves than theirs."""
        if only := {cast for cast, d, _ in drawn_as.values() if d == display}:
            return {s: c for s, c in casts.items() if s in only}
        if display not in {d for _, d in done_by.values()}:
            return casts
        his = {e["spell"] for f in phases for e in f["entries"] if casters[e["caster"]][1] == display}
        his |= {x["id"] for s in his for x in traced[s]["spells"] if x["via"] != "same name"}
        named = {r["Name_lang"] for r in game.by_id("Spell", his).values()}
        return {s: c for s, c in casts.items() if s in his or game.by_id("Spell", {s})[s]["Name_lang"] in named}
    for display in sorted({d for _, d in casters} | {d for b in brings.values() for d in b}):
        fdid, skins = display_model(game, display)
        model = M2(game, fdid, None)
        # Player-like characters keep their skeleton in another file, and their armour, hair and
        # weapons are put together by the game
        if not model.batches(True)[1] or not model.arr(44)[0]:
            print(f"display {display}: model {fdid} can't be posed, the boss stands in")
            continue
        row = game.by_id("CreatureDisplayInfo", {display})[display]
        posed_scale[display] = float(row["CreatureModelScale"]) * float(
            game.by_id("CreatureModelData", {int(row["ModelID"])})[int(row["ModelID"])]["ModelScale"])
        posed_scale[display] /= next((k for _, d, k in drawn_as.values() if d == display), 1)
        model.fdid = POSED + display     # two displays can share a file, and an effect can use one too
        creatures[display] = creature_moves.acts(game, model.seqs, own_casts(display), clock, play, kit_playlist, Counter())
        keep = creature_moves.kept(model.seqs, creatures[display])
        model.seqs = [q for q in model.seqs if q["id"] in keep]
        jobs.append((model.fdid, model, None, skins))
    for fdid, m2, keep, posed in jobs:
        m2.seqs = [q for q in m2.seqs if posed is not False or q["index"] in keep]
        textures |= m2.export(args.out, lowest=True, creature=posed is not False, skins=posed or worn.get(fdid, []))
        kind = "boss" if posed is not False else "effect"
        for ext in ("vtx", "idx", "json"):
            sizes[f"{kind} mesh and animation"] += len(zlib.compress((args.out / f"{fdid}.{ext}").read_bytes()))

    moving = {a["spell"] for acts in creatures.values() for a in acts} - {creature_moves.MELEE}
    others = creature_moves.same_name(game, {out["spell"] for out in summary}, moving)
    for out in summary:
        out["moves"] = others.get(out["spell"], 0)

    # Now that they are posed, the creatures abilities bring in; one without a mesh is left out
    for out in summary:
        kept = []
        for i in out["items"]:
            display = i["model"] - POSED
            if i["play"] or display in posed_scale:
                kept.append(i)
            if not i["play"] and display in posed_scale:
                has = json.loads((args.out / f"{i['model']}.json").read_text())["sequences"]
                stand = next((q for q in has if q["id"] == 0), {"index": 0, "duration": 1})
                i["scale"] = posed_scale[display]
                i["play"] = [{"at": 0, "seq": stand["index"], "from": 0, "speed": 1, "dur": max(stand["duration"], 1), "loop": True}]
        out["items"] = kept
        if not kept:
            out["confidence"] = "nothing to show"
    (args.out / "summary.json").write_text(json.dumps(summary), encoding="utf-8")

    def texture(t):
        try:
            fmt, mips, data, image = low_mip(game.file(t), args.texture)
        except OSError as e:  # not installed: the model draws that layer white
            print(f"texture {t} skipped: {e}")
            return 0
        image.save(args.out / f"{t}.png")
        (args.out / f"{t}.tex").write_bytes(struct.pack("<HHBB", *image.size, mips, fmt) + data)
        return len(zlib.compress(data))
    with ThreadPoolExecutor(3) as pool:
        sizes["textures (GPU format)"] += sum(pool.map(texture, sorted(textures)))
    if args.boss:
        used_by = {e["caster"] for f in phases for e in f["entries"]}
        shown = [d if d in posed_scale else args.boss for _, d in casters]
        info = {"build": args.build, "phases": phases,
                "casters": [{"name": n, "model": POSED + d, "scale": posed_scale[d], "stands_in": d != own, "acts": creatures[d]}
                            for k, ((n, own), d) in enumerate(zip(casters, shown)) if d == own or k <= max(used_by, default=0)],
                "skins": {f: s for f, s in worn.items() if f in used}}
        if encounter:
            info |= {"encounter": int(encounter["DungeonEncounterID"]), "name": encounter["Name_lang"]}
        if args.floor:
            info["floor"] = floor(args.floor, args.out)
        (args.out / "boss.json").write_text(json.dumps(info))
    print(f"{len(used)} effect models, {len(textures)} textures;",
          ", ".join(f"{k} {v/1e6:.2f} MB" for k, v in sizes.items()), f"= {sum(sizes.values())/1e6:.2f} MB compressed")


if __name__ == "__main__":
    main()
