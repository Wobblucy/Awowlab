"""What an ability does to players, as far as its spell data says so outright.

Read from SpellEffect and SpellCategories, never from wording. Anything the game's
servers decide, such as what ends a mind control early, isn't in there and isn't guessed.
"""
import re

# Bit order of ability_preview::Fact in PreviewPack.h
FACTS = ("mind control", "absorbs healing", "cuts healing", "stuns", "silences", "roots", "fears", "slows",
         "knocks back", "pulls in", "kills", "magic", "curse", "disease", "poison", "shields caster")
AURAS = {2: "mind control", 6: "mind control", 177: "mind control", 301: "absorbs healing", 12: "stuns", 27: "silences",
         26: "roots", 455: "roots", 7: "fears", 33: "slows"}
EFFECTS = {98: "knocks back", 144: "knocks back", 124: "pulls in", 1: "kills"}
DISPELS = {1: "magic", 2: "curse", 3: "disease", 4: "poison"}
CONTROL = {"stuns", "silences", "roots", "slows"}      # a mind control is built from these too
SELF = {1}
FRIENDS = {21, 30, 31, 33, 34, 56}                     # SpellEffect.ImplicitTarget: someone on the caster's side
ON_UNIT = {6, 35, 119, 128, 129, 143}                  # effects that put an aura on somebody
SURE = ("requested", "tooltip", "encounter", "trigger")


def facts(game, spells, for_difficulty, difficulty):
    """Names from FACTS. spells: {id: how it was tied to the ability}."""
    found, control = set(), False
    for s, via in spells.items():
        if via not in SURE:
            continue
        on_players = False
        for e in for_difficulty(game.rows("SpellEffect", "SpellID", {s}), difficulty):
            effect, aura, value = int(e["Effect"]), int(e["EffectAura"]), float(e["EffectBasePointsF"])
            targets = {int(e["ImplicitTarget_0"]), int(e["ImplicitTarget_1"])} - {0}
            if targets & SELF:
                if effect in ON_UNIT and aura == 69 and value > 0:
                    found.add("shields caster")
                continue
            if not targets or targets & FRIENDS:
                continue
            if effect in EFFECTS:
                found.add(EFFECTS[effect])
            elif effect in ON_UNIT:
                on_players = True
                if aura in AURAS:
                    found.add(AURAS[aura])
                elif aura == 118 and value < 0:
                    found.add("cuts healing")
        if on_players:
            for c in for_difficulty(game.rows("SpellCategories", "SpellID", {s}), difficulty):
                if int(c["DispelType"]) in DISPELS:
                    found.add(DISPELS[int(c["DispelType"])])
    return found - CONTROL if "mind control" in found else found


# Who an ability is for. SpellEffect.ImplicitTarget: everybody hostile near a place
NEAR = {15, 16}
PICKED = NEAR | {7, 8}                                 # with a limit; 7 and 8 are "those the script names"
IN_FRONT = {24, 54, 104, 110}                          # a cone
IN_LINE = {129, 130, 133, 134, 135}
ITS_TARGET = {6, 25}
HURTS = {2, 9, 31, 58, 165}
STARTS_A_SCRIPT = 3
MARKERS = {4, 226}                                     # auras that only drive a script
GIVES_A_BUTTON = 293                                   # the player gets an ability to use
ROOM, SPOT = 100, 40                                   # yards: wider than a room, and an area to stand in or out of


def aims(game, spells, for_difficulty, difficulties, for_tanks, text):
    """{"players": most it picks, "tank", "everyone", "within": yards, "cone": degrees, "line": yards wide}.

    spells: {id: how it was tied to the ability}, without those that are abilities of their
    own. Most boss casts only start a script, and the spells that script sets off say who is
    picked and who is hit. A spell simply cast at "its target" doesn't say who that is,
    unless the boss guide marks it for tanks. What isn't sure is left out; build_spell_facts.py
    says how this was checked.
    """
    out, picks, single, debuffs = {}, 0, False, False
    for s, via in spells.items():
        if via not in SURE:
            continue
        for difficulty in difficulties:
            limits = for_difficulty(game.rows("SpellTargetRestrictions", "SpellID", {s}), difficulty)
            most, cone, width = (float(limits[0][c]) if limits else 0 for c in ("MaxTargets", "ConeDegrees", "Width"))
            for e in for_difficulty(game.rows("SpellEffect", "SpellID", {s}), difficulty):
                targets = {int(e["ImplicitTarget_0"]), int(e["ImplicitTarget_1"])} - {0}
                effect, aura = int(e["Effect"]), int(e["EffectAura"])
                if targets & PICKED and 0 < most <= 20:
                    if effect == STARTS_A_SCRIPT:
                        picks = max(picks, int(most))
                    elif aura != GIVES_A_BUTTON:
                        out["players"] = max(out.get("players", 0), int(most))
                elif via == "encounter":
                    continue                           # the boss has it, but maybe for something else
                elif targets & (NEAR | IN_FRONT | IN_LINE) and effect in HURTS:
                    radius = max((float(r["Radius"]) for r in game.by_id("SpellRadius", {
                        int(e["EffectRadiusIndex_0"]), int(e["EffectRadiusIndex_1"])}).values()), default=0)
                    if targets & IN_FRONT and 0 < cone < 360:
                        out["cone"] = max(out.get("cone", 0), cone)
                    elif targets & IN_LINE and width:
                        out["line"] = max(out.get("line", 0), width)
                    elif targets & NEAR and radius >= ROOM:
                        out["everyone"] = True
                    elif targets & NEAR and 0 < radius <= SPOT:
                        out["within"] = max(out.get("within", 0), radius)
                elif targets & ITS_TARGET:
                    single |= effect in HURTS
                    debuffs |= via == "requested" and effect in ON_UNIT and aura not in MARKERS
    # What a script picks may not be players, unless something of the ability then hits them
    if picks and (single or "within" in out):
        out["players"] = max(out.get("players", 0), picks)
    if single and not for_tanks:
        out.pop("within", None)                        # it also hits somebody the script names, wherever they are
    if "within" in out and "everyone" in out:          # which of the two depends on how it is played
        del out["within"], out["everyone"]
    if re.search(r"players (outside|within the)|inside", text, re.I):    # everyone who is there
        out.pop("everyone", None)
    at_target = "target" in text.lower() or "melee" in text.lower()
    if for_tanks and (single and at_target or debuffs) and not out.keys() & {"players", "everyone", "within"}:
        out["tank"] = True
    return {k: int(v) if v == int(v) else round(v, 1) for k, v in out.items()}
