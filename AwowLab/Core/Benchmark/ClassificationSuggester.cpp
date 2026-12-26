#include "Core/Benchmark/ClassificationSuggester.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace benchmark {

namespace {

// Cadence bands, in casts per minute. The gaps between them are deliberate:
// a spell landing between two bands gets a lower confidence rather than being
// forced into whichever is nearer.
constexpr float kMajorCooldownMaxCpm = 1.0f;   // Sub-1/min: two-minute-ish
constexpr float kMinorCooldownMaxCpm = 3.0f;   // 1-3/min: short cooldown
constexpr float kFillerMinCpm        = 6.0f;   // 6+/min: pressed constantly

// Below this many casts, cadence says nothing useful - two casts have exactly
// one gap, which is not a rhythm.
constexpr int kMinCastsForCadence = 3;

// How much the gaps between casts may vary before the spell reads as
// situational rather than rhythmic. Expressed as a share of the median gap.
constexpr double kRegularGapTolerance = 0.35;

// A cooldown this long is a defining ability of the rotation rather than
// something folded into it, whatever its cast rate happens to be.
constexpr int32_t kMajorCooldownMs = 90000;
// A minute is enough for a buff to be a cooldown window (Demonic Tyrant, Kingsbane)
constexpr int32_t kWindowCooldownMs = 60000;
// Shorter than this and it's pressed as part of the rotation
constexpr int32_t kShortCooldownMs = 30000;

// Auras this short are almost never something the player maintains; they are
// the tail of a proc or a brief buff riding a cooldown.
constexpr int32_t kMaintenanceMinDurationMs = 8000;

// A cooldown is up for part of a pull, not most of it. Anything above this is
// a passive or a stacking resource aura wearing a long duration, and calling
// it a cooldown would make the whole pull read as one burst window.
constexpr float kMaxCooldownUptimeShare = 0.75f;

// Nothing a player presses can repeat faster than the global cooldown, and the
// floor sits near 750ms even at extreme haste. Anything landing well under
// that was not pressed at all - logs report passive procs, aura ticks and
// pet contributions as casts, and one of those firing every fifth of a second
// will outnumber the real rotation several times over. The threshold is set
// below the true floor so a genuinely fast off-global ability is never caught
// by it; the intent is to exclude what is impossible, not what is merely fast.
constexpr int32_t kImpossibleCastGapMs = 500;

// Two presses that both take the global cannot land closer than this. A
// free spell that keeps landing this close to a paid cast (one that was
// certainly pressed) is firing on its own: a proc, or something riding the
// auto-attack. A pressed spell almost never does. Neighbours are only paid
// casts because procs fire beside everything: next to them, a busy proc
// spec's real presses would look like procs too.
constexpr int32_t kInsideGlobalMs = 700;
constexpr int kMinCastsForProc = 6;
constexpr int kProcShareDivisor = 5;   // a fifth of its casts beside a paid one

// How long after a cast its effect on damage is measured, and how far above
// the pull's average the damage must rise to suggest a cooldown. A soft sign:
// two cooldowns pressed together both get it.
constexpr int32_t kSpikeWindowMs = 20000;
constexpr double kSpikeRatio = 1.3;

int32_t medianGap(std::vector<int32_t>& gaps) {
    if (gaps.empty()) return 0;
    std::sort(gaps.begin(), gaps.end());
    return gaps[gaps.size() / 2];
}

// How evenly spaced the casts were, 0..1. A spell pressed on cooldown gives
// near-identical gaps; one pressed when a mechanic demanded it does not.
double gapRegularity(const std::vector<int32_t>& gaps, int32_t median) {
    if (gaps.size() < 2 || median <= 0) return 0.0;

    double totalDeviation = 0.0;
    for (int32_t gap : gaps) {
        totalDeviation += std::abs(static_cast<double>(gap - median));
    }
    const double meanDeviation = totalDeviation / gaps.size();
    const double relative = meanDeviation / median;

    // Deviation at or beyond the tolerance reads as no rhythm at all.
    if (relative >= kRegularGapTolerance) return 0.0;
    return 1.0 - (relative / kRegularGapTolerance);
}

// Resources a rotation builds and then spends. A cast that pays in one of
// these is a spender. Mana, energy and focus are left out: builders pay
// those too, so paying them says nothing about the spell's role.
bool isBuilderResource(int8_t powerType) {
    switch (powerType) {
        case 1:   // Rage
        case 4:   // Combo points
        case 6:   // Runic power
        case 7:   // Soul shards
        case 8:   // Astral power
        case 9:   // Holy power
        case 11:  // Maelstrom
        case 12:  // Chi
        case 13:  // Insanity
        case 16:  // Arcane charges
        case 17:  // Fury
        case 19:  // Essence
            return true;
        default:
            return false;
    }
}

struct CastStats {
    int32_t count = 0;
    int32_t paidWithBuilder = 0;   // casts that spent a builder resource
    int32_t paidAnything = 0;      // casts that cost anything, mana included
    int32_t besideOtherPress = 0;  // casts within a global of another spell's paid cast
    double damageAfter = 0.0;      // damage after its casts against the pull's average, 0 if unknown
    int32_t firstMs = 0;
    int32_t lastMs = 0;
    int32_t medianGapMs = 0;
    double regularity = 0.0;
    float castsPerMinute = 0.0f;
};

// Decide a role from cadence, and say how much to trust it.
//
// The confidence is not a probability - it orders the review queue, so what
// matters is that a shaky call sorts above a solid one. Anything the
// heuristics cannot read lands near zero and reaches the user first.
struct RoleGuess {
    CastRole role = CastRole::Unclassified;
    SuggestionBasis basis = SuggestionBasis::None;
    float confidence = 0.0f;
};

RoleGuess guessRole(const CastStats& stats, int32_t knownCooldownMs,
                    uint32_t spellId, const SuggesterInput::ClassSpellHint* hint) {
    RoleGuess guess;

    // Checked before anything else. These are not weak readings of a real
    // ability - they are events that were never a global in the first place,
    // and letting them reach the cadence bands would have them counted as the
    // most-used spells in the pull.
    if (spellId == kMeleeSpellId) {
        guess.role = CastRole::Melee;
        guess.basis = SuggestionBasis::AutoAttack;
        guess.confidence = 0.95f;
        return guess;
    }
    // Taught and on one of the spec's Cooldown Manager bars: the game says
    // it is pressed, so the timing rules that call a spell a proc don't apply
    // (Purifying Brew and Fel Rush are free and land beside other presses)
    const bool onBar = hint && (hint->essential || hint->utility);
    const bool pressed = hint && hint->taught && onBar;
    // A cast that paid any cost was pressed: procs and auto-casts are free.
    // So a spell that paid is never written off as too fast to be pressed.
    if (!pressed && stats.paidAnything == 0 && stats.count >= kMinCastsForCadence &&
        stats.medianGapMs > 0 && stats.medianGapMs < kImpossibleCastGapMs) {
        guess.role = CastRole::Ignored;
        guess.basis = SuggestionBasis::FasterThanGcd;
        guess.confidence = 0.9f;
        return guess;
    }

    // What a raid plans around is a major cooldown even though the game files
    // it with the defensives or on the Utility bar: Spirit Link Totem is a
    // healer's big button, not a personal one
    if (hint && hint->raid && knownCooldownMs >= kMajorCooldownMs) {
        guess.role = CastRole::MajorCooldown;
        guess.basis = hint->essential ? SuggestionBasis::GameEssential : SuggestionBasis::CadenceMajor;
        guess.confidence = 0.8f;
        return guess;
    }

    // The game's own data, ahead of anything read from timings. A defensive
    // is cast as rarely as a damage cooldown, so cadence alone can't tell
    // them apart.
    if (hint && hint->defensive) {
        guess.role = CastRole::Defensive;
        guess.basis = SuggestionBasis::GameDefensive;
        guess.confidence = 0.85f;
        return guess;
    }
    // A class spell this spec isn't taught, cast for free, fired on its own.
    // A paid cast was pressed, whatever the table says, and so is a spell on
    // one of the bars or with a cooldown of its own: a spec's replacement or
    // hero talent id can be missing from the taught lists (Brewmaster's
    // Blackout Kick, Protection's Hammer of Wrath and Sacred Weapon), and
    // procs have no cooldown.
    if (hint && !hint->taught && !onBar && knownCooldownMs <= 0 && stats.paidAnything == 0) {
        guess.role = CastRole::Ignored;
        guess.basis = SuggestionBasis::NotOnBar;
        guess.confidence = 0.7f;
        return guess;
    }
    // The Cooldown Manager's Utility bar: pressed, but not for damage, so
    // its cadence says nothing about cooldowns (Blessing of Sacrifice is
    // cast as rarely as Avenging Wrath). A spell pressed more often than a
    // cooldown is part of the rotation whatever bar it sits on (Havoc's
    // Felblade).
    if (hint && hint->utility && !hint->essential && stats.castsPerMinute <= kMinorCooldownMaxCpm) {
        guess.role = CastRole::Utility;
        guess.basis = SuggestionBasis::GameUtility;
        guess.confidence = 0.75f;
        return guess;
    }

    // A known long cooldown settles it regardless of rhythm. This is the one
    // piece of real spell data available, so it outranks inference from
    // timings - a player who only had time for two uses still used a major
    // cooldown twice.
    // Damage after it is not used to rule a long cooldown out: one pull's
    // damage follows the fight (a boss that can't be hit) as much as the
    // button, so it only ever raises a guess.
    if (knownCooldownMs >= kMajorCooldownMs) {
        guess.role = CastRole::MajorCooldown;
        guess.basis = stats.damageAfter >= kSpikeRatio ? SuggestionBasis::DamageSpike : SuggestionBasis::CadenceMajor;
        guess.confidence = 0.8f;
        return guess;
    }

    // Spending a builder resource is what a spender is. Procs can make some
    // casts free (a free Final Verdict, a free Hammer of Light), so a share
    // of paid casts is enough rather than all of them.
    if (stats.paidWithBuilder > 0 && stats.paidWithBuilder * 4 >= stats.count) {
        guess.role = CastRole::ResourceSpender;
        guess.basis = SuggestionBasis::SpendsResource;
        guess.confidence = 0.75f;
        return guess;
    }

    // Free, and landing beside other presses inside a global: it was not
    // pressed, it fired
    // A spell with a cooldown of its own isn't a proc, however close it lands
    // to other presses: a tank's off-global spender lands beside everything
    if (!pressed && knownCooldownMs <= 0 && stats.paidAnything == 0 && stats.count >= kMinCastsForProc &&
        stats.besideOtherPress * kProcShareDivisor >= stats.count) {
        guess.role = CastRole::Ignored;
        guess.basis = SuggestionBasis::OffGcdProc;
        guess.confidence = 0.6f;
        return guess;
    }

    // Damage rising after a spell that is rarely cast reads as a cooldown.
    // Soft: checked after everything firmer, and only where the guess would
    // otherwise fall back to Utility.
    const bool spikes = stats.damageAfter >= kSpikeRatio;
    const auto spikeGuess = [&]() {
        guess.role = stats.castsPerMinute <= kMajorCooldownMaxCpm ? CastRole::MajorCooldown
                                                                  : CastRole::MinorCooldown;
        guess.basis = SuggestionBasis::DamageSpike;
        guess.confidence = 0.35f;
        return guess;
    };

    if (stats.count == 1) {
        if (spikes) return spikeGuess();
        // One cast is a fact, not a pattern. Something used once is usually
        // situational, but it could equally be a cooldown the pull was too
        // short to repeat, so this goes to the user with low confidence.
        guess.role = CastRole::Utility;
        guess.basis = SuggestionBasis::SingleUse;
        guess.confidence = 0.15f;
        return guess;
    }

    if (stats.count < kMinCastsForCadence) {
        if (knownCooldownMs <= 0 && spikes) return spikeGuess();
        guess.role = knownCooldownMs > 0 ? CastRole::MinorCooldown : CastRole::Utility;
        guess.basis = SuggestionBasis::SingleUse;
        guess.confidence = 0.2f;
        return guess;
    }

    const float cpm = stats.castsPerMinute;
    const double regularity = stats.regularity;

    // Irregular usage is situational when it is rare, and rotational when it
    // is frequent: a spell pressed several times a minute without a rhythm is
    // being spent or used off procs, not saved for a mechanic. Checked before
    // the rate bands so a spell pressed twice early and twice late does not
    // get read as a steady two-per-minute cooldown.
    if (regularity < 0.25) {
        if (cpm > kMinorCooldownMaxCpm) {
            guess.role = CastRole::Filler;
            guess.basis = SuggestionBasis::Rotational;
            guess.confidence = 0.3f;
        } else if (spikes) {
            return spikeGuess();
        } else {
            guess.role = CastRole::Utility;
            guess.basis = SuggestionBasis::Irregular;
            guess.confidence = 0.2f;
        }
        return guess;
    }

    if (cpm <= kMajorCooldownMaxCpm) {
        guess.role = CastRole::MajorCooldown;
        guess.basis = SuggestionBasis::CadenceMajor;
        guess.confidence = static_cast<float>(0.45 + 0.35 * regularity);
        return guess;
    }

    if (cpm <= kMinorCooldownMaxCpm) {
        guess.role = CastRole::MinorCooldown;
        guess.basis = SuggestionBasis::CadenceMinor;
        guess.confidence = static_cast<float>(0.40 + 0.35 * regularity);
        return guess;
    }

    if (cpm >= kFillerMinCpm) {
        guess.role = CastRole::Filler;
        guess.basis = SuggestionBasis::CadenceFiller;
        guess.confidence = static_cast<float>(0.50 + 0.30 * regularity);
        return guess;
    }

    // Between the minor-cooldown and filler bands. Common for resource
    // spenders, which is the suggestion offered - but the gap is exactly
    // where cadence stops being informative, so confidence stays low and the
    // user sees it early.
    guess.role = CastRole::ResourceSpender;
    guess.basis = SuggestionBasis::Irregular;
    guess.confidence = 0.25f;
    return guess;
}

// Being cast rarely, or with damage rising after it, makes a spell look like
// a major cooldown. What the game says about it can rule that out.
void checkMajor(RoleGuess& guess, int32_t knownCooldownMs, const SuggesterInput::ClassSpellHint* hint) {
    // Not a class spell: a potion, a trinket or a racial. Used along with the
    // big cooldowns, not one of them.
    if (!hint) {
        guess.role = CastRole::MinorCooldown;
        return;
    }
    const bool ofTheSpec = hint->taught || hint->essential || hint->utility;
    if (hint->charges || knownCooldownMs >= (ofTheSpec ? kWindowCooldownMs : kMajorCooldownMs)) return;
    // A minute isn't enough for one the spec isn't taught (Demonic Healthstone)
    if (knownCooldownMs >= kShortCooldownMs) {
        guess.role = CastRole::MinorCooldown;
    } else if (hint->essential || !hint->taught) {
        // A healer's one Flame Shock
        guess.role = CastRole::Filler;
        guess.basis = SuggestionBasis::Rotational;
    } else {
        // Hunter's Mark, Moonkin Form
        guess.role = CastRole::Utility;
        guess.basis = SuggestionBasis::Irregular;
    }
    guess.confidence = 0.3f;
}

} // namespace

SpecClassification suggestClassifications(const SuggesterInput& input) {
    SpecClassification spec;
    spec.specId = input.specId;
    spec.specName = input.specName;
    spec.gameVersion = input.gameVersion;

    if (input.pullDurationMs <= 0) {
        return spec;
    }
    const double pullMinutes = input.pullDurationMs / 60000.0;

    // Gather per-spell timings. Casts arrive in whatever order the database
    // held them, so each spell's list is sorted before gaps are measured.
    std::unordered_map<uint32_t, std::vector<int32_t>> castTimes;
    // What each spell paid in builder resources, one entry per paid cast
    std::unordered_map<uint32_t, std::vector<std::pair<int8_t, int32_t>>> paid;
    std::unordered_map<uint32_t, int32_t> paidAnything;
    for (const auto& cast : input.casts) {
        if (cast.spellId == 0) continue;
        if (cast.powerType >= 0) ++paidAnything[cast.spellId];
        if (isBuilderResource(cast.powerType)) paid[cast.spellId].emplace_back(cast.powerType, cast.powerCost);
        // Pre-pull casts carry negative timestamps. They are real casts, but
        // they distort cadence for a pull that had not started, so the
        // opening cast is clamped to the pull start.
        castTimes[cast.spellId].push_back(std::max(cast.timestampMs, 0));
    }

    // How many of each spell's casts land within a global of another
    // spell's paid cast
    struct TimelineCast {
        int32_t time;
        uint32_t spell;
        bool paid;
    };
    std::vector<TimelineCast> timeline;
    timeline.reserve(input.casts.size());
    for (const auto& cast : input.casts) {
        if (cast.spellId != 0) timeline.push_back({std::max(cast.timestampMs, 0), cast.spellId, cast.powerType >= 0});
    }
    std::sort(timeline.begin(), timeline.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    std::unordered_map<uint32_t, int32_t> beside;
    for (size_t i = 0; i < timeline.size(); ++i) {
        const auto& cast = timeline[i];
        const auto isNeighbour = [&](const TimelineCast& other) { return other.paid && other.spell != cast.spell; };
        bool nearby = false;
        for (size_t j = i; j-- > 0 && cast.time - timeline[j].time < kInsideGlobalMs;) {
            if (isNeighbour(timeline[j])) { nearby = true; break; }
        }
        for (size_t j = i + 1; !nearby && j < timeline.size() && timeline[j].time - cast.time < kInsideGlobalMs; ++j) {
            if (isNeighbour(timeline[j])) nearby = true;
        }
        if (nearby) ++beside[cast.spell];
    }

    // The player's damage as a running total over time, for the damage in
    // any window
    std::vector<std::pair<int32_t, int64_t>> damage = input.damage;
    std::sort(damage.begin(), damage.end());
    std::vector<int64_t> runningDamage(damage.size() + 1, 0);
    for (size_t i = 0; i < damage.size(); ++i) runningDamage[i + 1] = runningDamage[i] + damage[i].second;
    const auto damageBetween = [&](int32_t from, int32_t to) {
        const auto lower = std::lower_bound(damage.begin(), damage.end(), std::make_pair(from, std::numeric_limits<int64_t>::min()));
        const auto upper = std::lower_bound(damage.begin(), damage.end(), std::make_pair(to, std::numeric_limits<int64_t>::min()));
        return static_cast<double>(runningDamage[upper - damage.begin()] - runningDamage[lower - damage.begin()]);
    };
    const double averageRate =
        input.pullDurationMs > 0 ? damageBetween(0, input.pullDurationMs) / input.pullDurationMs : 0.0;

    for (auto& [spellId, times] : castTimes) {
        if (times.empty()) continue;
        std::sort(times.begin(), times.end());

        CastStats stats;
        stats.count = static_cast<int32_t>(times.size());
        if (const auto it = paidAnything.find(spellId); it != paidAnything.end()) {
            stats.paidAnything = it->second;
        }
        if (const auto it = beside.find(spellId); it != beside.end()) {
            stats.besideOtherPress = it->second;
        }
        if (averageRate > 0.0) {
            double after = 0.0;
            for (int32_t t : times) after += damageBetween(t, t + kSpikeWindowMs);
            const double rate = after / (static_cast<double>(times.size()) * kSpikeWindowMs);
            stats.damageAfter = rate / averageRate;
        }
        int8_t spendsType = -1;
        int32_t spendsCost = 0;
        if (const auto it = paid.find(spellId); it != paid.end()) {
            auto& costs = it->second;
            stats.paidWithBuilder = static_cast<int32_t>(costs.size());
            // The usual amount: the median of what the paid casts cost
            std::sort(costs.begin(), costs.end());
            spendsType = costs[costs.size() / 2].first;
            spendsCost = costs[costs.size() / 2].second;
        }
        stats.firstMs = times.front();
        stats.lastMs = times.back();
        stats.castsPerMinute = pullMinutes > 0.0
                                   ? static_cast<float>(stats.count / pullMinutes)
                                   : 0.0f;

        std::vector<int32_t> gaps;
        gaps.reserve(times.size() > 0 ? times.size() - 1 : 0);
        for (size_t i = 1; i < times.size(); ++i) {
            gaps.push_back(times[i] - times[i - 1]);
        }
        stats.medianGapMs = medianGap(gaps);
        stats.regularity = gapRegularity(gaps, stats.medianGapMs);

        int32_t knownCd = 0;
        if (auto it = input.cooldownMs.find(spellId); it != input.cooldownMs.end()) {
            knownCd = it->second;
        }

        const auto hint = input.classSpells.find(spellId);
        RoleGuess guess =
            guessRole(stats, knownCd, spellId, hint != input.classSpells.end() ? &hint->second : nullptr);
        // On the Essential bar it is part of the damage kit, so a spell with
        // a cooldown, cast too seldom for cadence to read, is a cooldown and
        // not utility. One without (a Wrath cast once) stays as it was.
        if (hint != input.classSpells.end() && hint->second.essential && knownCd > 0 &&
            guess.role == CastRole::Utility) {
            guess.role = knownCd >= kMajorCooldownMs ? CastRole::MajorCooldown : CastRole::MinorCooldown;
            guess.basis = SuggestionBasis::GameEssential;
            guess.confidence = 0.6f;
        }
        if (guess.role == CastRole::MajorCooldown && !input.classSpells.empty()) {
            checkMajor(guess, knownCd, hint != input.classSpells.end() ? &hint->second : nullptr);
        }

        SpellClass spell;
        spell.spellId = spellId;
        if (auto it = input.spellNames.find(spellId); it != input.spellNames.end()) {
            spell.name = it->second;
        } else if (input.fallbackName) {
            spell.name = input.fallbackName(spellId);
        }
        spell.role = guess.role;
        spell.confirmed = false;   // Always. The user decides.
        spell.basis = guess.basis;
        spell.suggestionConfidence = guess.confidence;
        spell.castsPerMinute = stats.castsPerMinute;
        spell.observedCasts = stats.count;
        spell.medianGapMs = stats.medianGapMs;
        spell.spendsPowerType = spendsType;
        spell.spendsCost = spendsCost;

        spec.spells[spellId] = std::move(spell);
    }

    // Auras the player put on themselves. Anything applied by someone else is
    // outside the player's control and would only add noise to a review list
    // that is already long.
    struct AuraStats {
        int32_t applications = 0;
        int32_t totalUptimeMs = 0;
        int32_t longestMs = 0;
    };
    std::unordered_map<uint32_t, AuraStats> auraStats;

    for (const auto& aura : input.auras) {
        if (aura.spellId == 0 || !aura.selfApplied) continue;

        const int32_t start = std::max(aura.appliedMs, 0);
        const int32_t end = std::min(aura.removedMs, input.pullDurationMs);
        const int32_t duration = end > start ? end - start : 0;

        auto& stats = auraStats[aura.spellId];
        stats.applications += 1;
        stats.totalUptimeMs += duration;
        stats.longestMs = std::max(stats.longestMs, duration);
    }

    for (const auto& [auraId, stats] : auraStats) {
        AuraClass aura;
        aura.spellId = auraId;
        if (auto it = input.spellNames.find(auraId); it != input.spellNames.end()) {
            aura.name = it->second;
        } else if (input.fallbackName) {
            aura.name = input.fallbackName(auraId);
        }
        aura.applications = stats.applications;
        aura.totalUptimeMs = stats.totalUptimeMs;
        aura.uptimeShare = static_cast<float>(
            static_cast<double>(stats.totalUptimeMs) / input.pullDurationMs);
        aura.basis = SuggestionBasis::AuraSelfBuff;
        aura.confirmed = false;

        // An aura that is up nearly always and was refreshed repeatedly is
        // something the player maintains. One that comes and goes in short
        // bursts is a proc. A single long window usually belongs to a
        // cooldown. All three are guesses about intent, so none is confident.
        if (aura.uptimeShare >= 0.80f && stats.applications >= 2) {
            aura.role = AuraRole::Maintenance;
            aura.suggestionConfidence = 0.5f;
        } else if (stats.applications >= 4 && stats.longestMs < kMaintenanceMinDurationMs) {
            aura.role = AuraRole::Proc;
            aura.suggestionConfidence = 0.4f;
        } else if (stats.applications <= 3 && stats.longestMs >= kMaintenanceMinDurationMs &&
                   aura.uptimeShare < kMaxCooldownUptimeShare) {
            aura.role = AuraRole::CooldownBuff;
            aura.suggestionConfidence = 0.35f;
        } else {
            aura.role = AuraRole::Unimportant;
            aura.suggestionConfidence = 0.15f;
        }

        spec.auras[auraId] = std::move(aura);
    }

    // Link each major cooldown to the buff that marks its window, so the
    // burst/filler split can follow real uptime instead of an assumed
    // duration. Only the shared id is stored; a buff of the same name with an
    // id of its own is found on demand, by windowAuraFor.
    for (auto& [spellId, spell] : spec.spells) {
        if (spell.role != CastRole::MajorCooldown) continue;
        if (spec.auras.count(spellId)) spell.windowAuraSpellId = spellId;
    }

    // A major cooldown's buff is its window, the one kind of buff the scene
    // shows over a unit, but only when the game data says the cast is one: the
    // spec teaches it, it isn't on the utility bar and its own cooldown is a
    // minute or more. A pull alone can't tell Avatar from a potion, a trinket or a
    // raid buff cast once. The buff is the cast's own id, or a buff of the
    // same name the player put on themselves (Metamorphosis casts 191427 and
    // wears 162264).
    const auto promote = [&spec](uint32_t auraId) {
        auto aura = spec.auras.find(auraId);
        if (aura == spec.auras.end()) return;
        if (aura->second.role == AuraRole::CooldownBuff || aura->second.role == AuraRole::Unimportant) {
            aura->second.role = AuraRole::MajorCooldown;
            aura->second.suggestionConfidence = 0.5f;
        }
    };
    for (const auto& [spellId, spell] : spec.spells) {
        if (spell.role != CastRole::MajorCooldown) continue;
        const auto hint = input.classSpells.find(spellId);
        const auto cooldown = input.cooldownMs.find(spellId);
        const bool fromGameData = hint != input.classSpells.end() && hint->second.taught && !hint->second.utility &&
                                  cooldown != input.cooldownMs.end() && cooldown->second >= kWindowCooldownMs;
        if (!fromGameData) continue;
        promote(spellId);
        if (spell.name.empty()) continue;
        for (const auto& [auraId, aura] : spec.auras) {
            if (auraId != spellId && aura.name == spell.name) promote(auraId);
        }
    }

    return spec;
}

} // namespace benchmark
