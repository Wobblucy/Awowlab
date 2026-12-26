#include "AbilityPreview/CreatureMotion.h"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace ability_preview {

namespace {

// Ids of the game's animations
constexpr uint16_t kStand = 0, kDeath = 1, kWalk = 4, kRun = 5, kReady = 25;

constexpr double kBlendMs = 200.0;       // from one animation into the next
constexpr double kJumpMs = 500.0;        // more than this between frames is a jump in the replay
constexpr int32_t kNoEndMs = 6000;       // for what lasts until something the log doesn't tell
constexpr int32_t kFightingMs = 4000;    // around a swing, it stands ready
constexpr float kStandingSpeed = 0.8f;   // yards a second; slower than this is standing
constexpr float kWalkSpeed = 2.5f, kRunSpeed = 7.0f;   // of a model that doesn't say

int32_t lengthOf(const std::vector<PlaySegment>& play) {
    if (play.empty()) return 0;
    const PlaySegment& last = play.back();
    return last.at + static_cast<int32_t>((static_cast<double>(last.duration) - last.from) / std::max(std::abs(last.speed), 0.01f));
}

size_t partAt(const std::vector<PlaySegment>& play, double t) {
    size_t part = 0;
    for (size_t i = 0; i < play.size(); ++i) if (play[i].at <= t) part = i;
    return part;
}

}  // namespace

CreatureMotion::CreatureMotion(const Model& model, const std::vector<Act>& acts, std::vector<Cast> casts) : model_(&model) {
    for (const Cast& c : casts) {
        if (c.spell == kMelee) swings_.push_back(c.end);
        for (const Act& a : acts) {
            if (a.spell != c.spell) continue;
            const bool windUp = a.when == Act::When::WindUp;
            if (windUp ? c.end <= c.start : !c.finished) continue;
            Move m;
            m.item.start = windUp ? c.start : c.end;
            m.item.end = windUp ? c.end : c.end + (a.lasts > 0 ? a.lasts : kNoEndMs);
            m.item.play = a.play;
            m.item.release = a.release;
            m.until = m.item.end + std::clamp(lengthOf(a.release), 0, 1500);
            m.rank = c.spell == kMelee ? 0 : a.when == Act::When::Release ? 2 : 1;
            moves_.push_back(std::move(m));
        }
    }
    std::ranges::stable_sort(moves_, {}, [](const Move& m) { return m.item.start; });
    std::ranges::sort(swings_);
}

CreatureMotion motionFor(const PreviewPack& pack, const Ability& ability, const Caster& who) {
    // The ability itself or, when that moves nobody, the cast of its name or the first of
    // the spells behind it
    std::vector<uint32_t> spells{ability.spell, ability.moves};
    for (const TimelineItem& i : ability.items) spells.push_back(i.spell);
    const Model* model = pack.model(who.model);
    if (!model) return {};
    for (uint32_t spell : spells) {
        if (std::ranges::find(who.acts, spell, &Act::spell) == who.acts.end()) continue;
        return {*model, who.acts, {{spell, 0, ability.castMs, true}}};
    }
    return {*model, who.acts, {}};
}

int32_t CreatureMotion::fallMs() const {
    const Animation* a = model_ ? model_->animation(kDeath) : nullptr;
    return a ? static_cast<int32_t>(a->duration) : 0;
}

// The last to start wins, but a swing never cuts a spell short, and what follows the
// end of one gives way to anything
const CreatureMotion::Move* CreatureMotion::moveAt(double ms) const {
    const Move* best = nullptr;
    const auto order = [&](const Move& m) {
        return std::tuple(ms < m.item.end, m.rank > 0, m.item.start, m.rank);
    };
    for (const Move& m : moves_) {
        if (m.item.start > ms) break;
        if (ms < m.until && (!best || order(m) >= order(*best))) best = &m;
    }
    return best;
}

CreatureMotion::Doing CreatureMotion::doingAt(double ms, float speed) {
    const auto play = [&](const Animation& a, double time) {
        const double length = std::max(a.duration, 1u);
        return Doing{&a, 0, {a.sequence, a.loops ? std::fmod(std::max(time, 0.0), length) : std::clamp(time, 0.0, length), ms}};
    };
    if (death_ && ms >= *death_) {
        if (const Animation* a = model_->animation(kDeath)) return play(*a, std::min(ms - *death_, static_cast<double>(a->duration)));
    }
    if (const Move* m = moveAt(ms)) {
        Doing d{m, 0, {}};
        if (clockAt(m->item, ms, d.clock)) {
            const bool after = ms >= m->item.end && !m->item.release.empty();
            d.part = after ? 1000 + partAt(m->item.release, ms - m->item.end) : partAt(m->item.play, ms - m->item.start);
            d.clock.loopTime = ms;
            return d;
        }
    }
    const Animation* walk = model_->animation(kWalk);
    const Animation* run = model_->animation(kRun);
    if (speed > kStandingSpeed && (walk || run)) {
        const auto made = [](const Animation* a, float usual) { return a && a->speed > 0.1f ? a->speed : usual; };
        const float walking = made(walk, kWalkSpeed), running = made(run, kRunSpeed);
        const bool runs = run && (!walk || speed > (walking + running) / 2.0f);
        // Its feet keep to the ground, within reason
        const double pace = std::clamp(speed / (runs ? running : walking), 0.6f, 1.8f);
        const double since = ms - lastMs_;
        if (started_ && since > 0.0 && since < kJumpMs) stride_ += since * pace;
        return play(runs ? *run : *walk, stride_);
    }
    const auto swing = std::ranges::lower_bound(swings_, static_cast<int32_t>(ms) - kFightingMs);
    const Animation* stand = model_->animation(kStand);
    const Animation* ready = swing != swings_.end() && *swing <= ms + kFightingMs ? model_->animation(kReady) : nullptr;
    if (const Animation* a = ready ? ready : stand) return play(*a, ms);
    return {};
}

BodyPose CreatureMotion::at(double ms, float speed) {
    if (!model_) return {};
    const Doing now = doingAt(ms, speed);
    const double since = ms - lastMs_;
    if (!started_ || since < 0.0 || since > kJumpMs) {
        changedMs_ = ms - kBlendMs;
    } else if (now.what != doing_.what || now.part != doing_.part) {
        before_ = doing_.clock;
        changedMs_ = ms;
    }
    started_ = true;
    lastMs_ = ms;
    doing_ = now;
    const double x = std::clamp((ms - changedMs_) / kBlendMs, 0.0, 1.0);
    return {now.clock, before_, static_cast<float>(x * x * (3.0 - 2.0 * x))};
}

}  // namespace ability_preview
