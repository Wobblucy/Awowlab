#!/usr/bin/env python3
"""
What a creature does while it casts, as the game's tables have it.

  spell -> SpellXSpellVisual -> SpellVisualEvent on the caster -> SpellVisualKitEffect (6)
        -> SpellVisualAnim -> an animation, or an AnimKit's segments

A model without an animation uses the one AnimationData names in its place, and so on
down to standing still. Those come to nothing here: the creature just keeps standing.

Many casts of a fight are under other ids than the guide's. They are found by name among
the ids around the encounter's.
"""
STAND, DEATH, WALK, RUN, READY = 0, 1, 4, 5, 25
SWINGS = (17, 18, 16)          # with one weapon, with two hands, without
MELEE = 1                      # the "spell" Warcraft Logs has for a swing
ALWAYS = (STAND, DEATH, WALK, RUN, READY)
NEARBY_IDS = 3000
WIND_UP, RELEASE, LASTING = 0, 1, 2
# SpellVisualEvent.StartEvent: precast start, cast, travel start, channel start, aura start
WHEN = {1: WIND_UP, 3: RELEASE, 4: RELEASE, 11: LASTING, 7: LASTING}
ONE_SHOT = 13                  # SpellVisualEvent.EndEvent
CASTER = 1                     # SpellVisualEvent.TargetType
LONGEST_MS = 20000
TABLES = ["SpellXSpellVisual", "SpellVisualEvent", "SpellVisualKitEffect", "SpellVisualAnim", "AnimKitSegment",
          "AnimationData", "SpellMisc", "SpellCastTimes", "SpellDuration", "Spell"]


class Moves(dict):
    """A model's animations by id, where a missing one is the one the game would use instead."""

    def __init__(self, game, seqs):
        super().__init__({q["id"]: q for q in seqs})
        self.instead = {int(r["ID"]): int(r["Fallback"]) for r in game.rows("AnimationData")}

    def get(self, anim, default=None):
        for _ in range(20):
            if anim in self or anim not in self.instead:
                break
            anim = self.instead[anim]
        return super().get(anim, default)


def spells(game, known, names):
    """{spell: [(when, one shot, SpellVisualAnim row)]} of the fight's casts that move the caster."""
    game.fetch_tables(TABLES)
    near = range(min(known) - NEARBY_IDS, max(known) + NEARBY_IDS)
    ids = set(known) | {int(r["ID"]) for r in game.rows("Spell")
                        if int(r["ID"]) in near and r["Name_lang"] in names}
    visuals = {}
    for r in game.rows("SpellXSpellVisual", "SpellID", ids):
        visuals.setdefault(int(r["SpellVisualID"]), set()).add(int(r["SpellID"]))
    events = [r for r in game.rows("SpellVisualEvent", "SpellVisualID", set(visuals))
              if int(r["TargetType"]) == CASTER and int(r["StartEvent"]) in WHEN]
    moves = {}
    for r in game.rows("SpellVisualKitEffect", "ParentSpellVisualKitID", {int(e["SpellVisualKitID"]) for e in events}):
        if int(r["EffectType"]) == 6:
            moves.setdefault(int(r["ParentSpellVisualKitID"]), []).append(int(r["Effect"]))
    anims = game.by_id("SpellVisualAnim", {a for of in moves.values() for a in of})
    out = {}
    for e in sorted(events, key=lambda e: int(e["ID"])):
        for a in moves.get(int(e["SpellVisualKitID"]), []):
            if a in anims:
                for s in visuals[int(e["SpellVisualID"])]:
                    out.setdefault(s, []).append((WHEN[int(e["StartEvent"])], int(e["EndEvent"]) == ONE_SHOT, anims[a]))
    return out


def times(game, ids):
    """{spell: (cast ms, how long it lasts in ms, 0 when that isn't fixed)}"""
    misc = {int(r["SpellID"]): r for r in game.rows("SpellMisc", "SpellID", ids) if int(r["DifficultyID"]) == 0}
    casts = game.by_id("SpellCastTimes", {int(m["CastingTimeIndex"]) for m in misc.values()})
    lasts = game.by_id("SpellDuration", {int(m["DurationIndex"]) for m in misc.values()})
    number = lambda rows, i, k: max(0, int(rows[i][k])) if i in rows else 0
    return {s: (number(casts, int(m["CastingTimeIndex"]), "Base"), number(lasts, int(m["DurationIndex"]), "Duration"))
            for s, m in misc.items()}


def acts(game, seqs, casts, clock, play, kit_playlist, notes):
    """What a creature with these sequences does for each of the casts it has a movement for."""
    moves, out = Moves(game, seqs), []
    still = moves.get(STAND)

    def add(spell, when, once, lasts, segments, release=()):
        if not segments or all(still and x["seq"] == still["index"] for x in segments):
            return
        if once:             # each part once, and the last to its end
            last = segments[-1]
            lasts = last["at"] + (last["dur"] - last["from"]) / max(abs(last["speed"]), .01)
            if lasts <= 0:   # begins past the end of the one this model has instead
                return
        if not any(a["spell"] == spell and a["when"] == when for a in out):
            out.append({"spell": spell, "when": when, "lasts": round(min(lasts, LONGEST_MS)), "play": segments,
                        "release": list(release)})

    for spell in sorted(casts):
        cast_ms, lasts = clock.get(spell, (0, 0))
        for when, once, a in casts[spell]:
            length = LONGEST_MS if when == WIND_UP else lasts or LONGEST_MS
            stays = cast_ms if when == WIND_UP else lasts
            kit, first, loop = int(a["AnimKitID"]), int(a["InitialAnimID"]), int(a["LoopAnimID"])
            if kit:
                got = kit_playlist(game, kit, moves, length, notes)
                if got:
                    add(spell, when, once, stays, [x for x in got[0] if x], [x for x in got[1] if x])
                continue
            segments, at = [], 0
            if first >= 0 and moves.get(first):
                segments.append(play(moves, first, 0))
                at = moves.get(first)["duration"]
            if loop >= 0 and moves.get(loop):
                segments.append(play(moves, loop, at))
            add(spell, when, once, stays, segments)
    swing = next((s for s in SWINGS if s in moves), None)
    if swing is not None:
        add(MELEE, RELEASE, True, 0, [play(moves, swing, 0)])
    return out


def same_name(game, spells, moving):
    """{spell: the nearest one of the same name that moves its caster}, for those that don't
    themselves: the guide often has another id than the cast."""
    names = {s: r["Name_lang"] for s, r in game.by_id("Spell", set(spells) | set(moving)).items()}
    out = {}
    for s in set(spells) - set(moving):
        same = [m for m in moving if names.get(m) == names.get(s, "")]
        if same:
            out[s] = min(same, key=lambda m: (abs(m - s), m))
    return out


def kept(seqs, acts):
    """The animation ids a pack keeps: what the creature does, and getting about."""
    used = {x["seq"] for a in acts for x in a["play"] + a["release"]}
    return {q["id"] for q in seqs if q["id"] in ALWAYS or q["index"] in used}
