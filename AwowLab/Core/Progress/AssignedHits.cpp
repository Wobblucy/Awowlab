#include "Core/Progress/AssignedHits.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace progress {

namespace {

constexpr double kOnlyLuck = 0.01;     // of being hit that often at one moment by being hit so much

// A moment of the fight: into which phase, and which time that phase comes
struct FightMoment {
    int phase = 1;
    int time = 1;
    int32_t intoMs = 0;
};

FightMoment momentOf(const std::vector<PhaseSpan>& phases, int32_t ms) {
    FightMoment out{1, 1, ms};
    for (size_t i = 0; i < phases.size() && phases[i].startMs <= ms; ++i) {
        out.phase = phases[i].phase;
        out.intoMs = ms - phases[i].startMs;
        out.time = 1;
        for (size_t k = 0; k < i; ++k) out.time += phases[k].phase == out.phase ? 1 : 0;
    }
    return out;
}

// When that moment is in another pull; nothing if the pull or the phase ended before
std::optional<int32_t> sameMoment(const HitsInPull& pull, const FightMoment& moment) {
    int time = 0;
    for (const PhaseSpan& span : *pull.phases) {
        if (span.phase != moment.phase || ++time != moment.time) continue;
        const int32_t at = span.startMs + moment.intoMs;
        if (at + kSameMomentMs > (std::min)(span.endMs, pull.endMs)) return std::nullopt;
        return at;
    }
    return std::nullopt;
}

bool hitAround(const HitsInPull& pull, int32_t ms) {
    return std::ranges::any_of(pull.runs, [&](const HitRun& run) { return run.startMs <= ms + kSameMomentMs && run.lastMs >= ms - kSameMomentMs; });
}

// How long they were in a phase of a pull, and how much of it they were being
// hit in, give or take the same few seconds
struct Cover {
    int phase = 1;
    double hitMs = 0.0;
    double allMs = 0.0;
};

std::vector<Cover> coverOf(const HitsInPull& pull) {
    std::vector<Cover> out;
    for (const PhaseSpan& span : *pull.phases) {
        Cover& cover = out.emplace_back(Cover{span.phase});
        for (const auto& [from, to] : pull.player->alive) {
            const int32_t start = (std::max)(from, span.startMs), end = (std::min)({to, span.endMs, pull.endMs});
            if (end <= start) continue;
            cover.allMs += end - start;
            int32_t done = start;
            for (const HitRun& run : pull.runs) {
                const int32_t a = (std::max)(done, run.startMs - kSameMomentMs), b = (std::min)(end, run.lastMs + kSameMomentMs);
                if (b <= a) continue;
                cover.hitMs += b - a;
                done = b;
            }
        }
    }
    return out;
}

// The chance of `k` or more out of `n`, each as likely as `p`
double thisOften(int k, int n, double p) {
    double chance = std::pow(1.0 - p, n), out = 0.0;
    if (p >= 1.0) return 1.0;
    for (int i = 0; i <= n; ++i) {
        if (i >= k) out += chance;
        chance *= p / (1.0 - p) * (n - i) / (i + 1);
    }
    return out;
}

// Whether a player was hit at a moment of a pull that got there with them alive
struct Look {
    size_t pull = 0;
    bool hit = true;
};

void lookAt(const HitsInPull& pull, size_t index, const FightMoment& moment, std::vector<Look>& looks) {
    const std::optional<int32_t> at = sameMoment(pull, moment);
    if (!at) return;
    const bool hit = hitAround(pull, *at);
    if (hit || pull.player->aliveAt(*at)) looks.push_back({index, hit});
}

// Whether they were hit then in the pulls around this one, too
bool isJob(const std::vector<HitsInPull>& pulls, const std::vector<std::vector<Cover>>& covers, size_t n, int32_t ms) {
    const FightMoment moment = momentOf(*pulls[n].phases, ms);
    // The pulls that got there: up to fourteen before, this one, as many after
    constexpr auto kAround = static_cast<size_t>(kAssignedPulls) - 1;
    std::vector<Look> looks;
    for (size_t k = n; k-- > 0 && looks.size() < kAround;) {
        lookAt(pulls[k], k, moment, looks);
    }
    std::ranges::reverse(looks);
    const size_t here = looks.size();
    looks.push_back({n, true});
    for (size_t k = n + 1; k < pulls.size() && looks.size() - here <= kAround; ++k) {
        lookAt(pulls[k], k, moment, looks);
    }
    if (looks.size() < static_cast<size_t>(kLeastAssignedPulls)) return false;
    // Any fifteen in a row with this one: the job may have begun or ended with it
    const size_t length = (std::min)(looks.size(), static_cast<size_t>(kAssignedPulls));
    for (size_t from = here + 1 > length ? here + 1 - length : 0; from <= here && from + length <= looks.size(); ++from) {
        int times = 0;
        double hitMs = 0.0, allMs = 0.0;
        for (size_t i = from; i < from + length; ++i) {
            times += looks[i].hit ? 1 : 0;
            for (const Cover& cover : covers[looks[i].pull]) {
                if (cover.phase != moment.phase) continue;
                hitMs += cover.hitMs;
                allMs += cover.allMs;
            }
        }
        // Someone who always stands in it is hit at any moment one looks at
        if (static_cast<float>(times) >= kAssignedShare * static_cast<float>(length) && allMs > 0.0 &&
            thisOften(times, static_cast<int>(length), hitMs / allMs) <= kOnlyLuck) {
            return true;
        }
    }
    return false;
}

}  // namespace

std::vector<std::vector<bool>> assignedHits(const std::vector<HitsInPull>& pulls) {
    std::vector<std::vector<bool>> out(pulls.size());
    std::vector<std::vector<Cover>> covers;
    for (const HitsInPull& pull : pulls) covers.push_back(coverOf(pull));
    for (size_t n = 0; n < pulls.size(); ++n) {
        for (const HitRun& run : pulls[n].runs) {
            out[n].push_back(run.startMs <= pulls[n].endMs && isJob(pulls, covers, n, run.startMs + (run.lastMs - run.startMs) / 2));
        }
    }
    return out;
}

}  // namespace progress
