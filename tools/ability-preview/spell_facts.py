"""What an ability does to players, as far as its spell data says so outright.

Read from SpellEffect and SpellCategories, never from wording. Anything the game's
servers decide, such as what ends a mind control early, isn't in there and isn't guessed.
"""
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
