// The compare result's tabs under the versus table: Cooldowns, Damage and
// Over time, each drawn from a model built once per comparison.

#include "UI/Benchmark/UIBenchmarkReportCard.h"
#include "ReportCardModel.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"
#include "Core/Benchmark/SpellClassification.h"
#include "Core/LocalizationManager.h"
#include "Core/MobWeightSettings.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace benchmark_ui {

namespace {

using awlui::TextRole;
namespace T = awlui::theme;
using benchmark::MentorProfile;
using benchmark::ProfileCooldownUse;

// A window this much later than the reference's reads as late; this much
// earlier as early. The same threshold the engine's cooldown findings use.
constexpr int32_t kLateMs = 5000;
constexpr int32_t kEarlyMs = 2000;
// Seconds of movement shorter than this are strafing, not moving
constexpr float kMovingYardsPerSecond = 2.0f;

// A colour laid over the page at `share`: worked out rather than blended,
// since blending in linear light makes faint colours read too bright
ImVec4 overPage(ImVec4 colour, float share) {
    const ImVec4 page = T::Surface0;
    return ImVec4(page.x + (colour.x - page.x) * share, page.y + (colour.y - page.y) * share,
                  page.z + (colour.z - page.z) * share, 1.0f);
}

// The time covered by spans that may overlap, each moment counted once
int32_t coveredMs(std::vector<awlui::TrackSpan> spans) {
    std::sort(spans.begin(), spans.end(), [](const auto& a, const auto& b) { return a.startMs < b.startMs; });
    int32_t total = 0;
    int32_t reach = INT32_MIN;
    for (const auto& span : spans) {
        const int32_t from = std::max(span.startMs, reach);
        if (span.endMs > from) total += span.endMs - from;
        reach = std::max(reach, span.endMs);
    }
    return total;
}

int32_t overlapMs(int32_t a0, int32_t a1, int32_t b0, int32_t b1) {
    return std::max(0, std::min(a1, b1) - std::max(a0, b0));
}

}  // namespace

UIBenchmarkReportCard::UIBenchmarkReportCard() = default;
UIBenchmarkReportCard::~UIBenchmarkReportCard() = default;

void UIBenchmarkReportCard::buildModel(const ReportContext& context) {
    auto m = std::make_unique<CardModel>();
    m->generation = context.generation;
    const MentorProfile& you = *context.userProfile;
    const MentorProfile& ref = *context.mentorProfile;
    const std::string refName = awlui::format::playerName(context.mentorName);
    const auto name = [&](uint32_t id) { return spellName(context, id); };
    m->lengthMs = std::max({you.pullDurationMs, ref.pullDurationMs, 1});
    const auto* classes = benchmark::ClassificationStore::instance().find(ref.specId);

    // --- Cooldowns: windows matched by spell and use number ------------------------
    {
        std::map<std::pair<uint32_t, int>, std::pair<const ProfileCooldownUse*, const ProfileCooldownUse*>> byKey;
        for (const auto& use : you.cooldownUses) byKey[{use.spellId, use.useIndex}].first = &use;
        for (const auto& use : ref.cooldownUses) byKey[{use.spellId, use.useIndex}].second = &use;
        std::vector<std::pair<const ProfileCooldownUse*, const ProfileCooldownUse*>> pairs;
        for (const auto& [key, pair] : byKey) pairs.push_back(pair);
        const auto startOf = [](const auto& pair) {
            return pair.second ? pair.second->pullOffsetMs : pair.first->pullOffsetMs;
        };
        std::sort(pairs.begin(), pairs.end(), [&](const auto& a, const auto& b) { return startOf(a) < startOf(b); });
        int youCount = 0;
        int refCount = 0;
        double worst = 0.0;
        for (size_t i = 0; i < pairs.size(); ++i) {
            const ProfileCooldownUse* y = pairs[i].first;
            const ProfileCooldownUse* r = pairs[i].second;
            const ProfileCooldownUse* any = r ? r : y;
            CardModel::Window w;
            w.number = std::to_string(i + 1);
            w.firstSpellId = any->spellId;
            w.spellIds.push_back(any->spellId);
            for (uint32_t id : any->stackedSpellIds) {
                if (std::find(w.spellIds.begin(), w.spellIds.end(), id) == w.spellIds.end()) w.spellIds.push_back(id);
            }
            for (uint32_t id : w.spellIds) w.name += (w.name.empty() ? "" : " + ") + name(id);
            if (y) {
                w.youStartMs = y->pullOffsetMs;
                w.youOpened = awlui::format::formatDuration(y->pullOffsetMs);
                w.youDamage = awlui::format::formatRounded(static_cast<double>(y->damageInWindow));
                w.youCasts = y->castSequence;
                ++youCount;
                awlui::TrackSpan span;
                span.startMs = y->pullOffsetMs;
                span.endMs = y->pullOffsetMs + y->windowMs;
                span.colour = overPage(userColour_, 0.85f);
                m->youWindowSpans.push_back(span);
            } else {
                w.youOpened = L("benchmark.not_used");
            }
            if (r) {
                w.refStartMs = r->pullOffsetMs;
                w.refOpened = awlui::format::formatDuration(r->pullOffsetMs);
                w.refDamage = awlui::format::formatRounded(static_cast<double>(r->damageInWindow));
                w.refCasts = r->castSequence;
                ++refCount;
                awlui::TrackSpan span;
                span.startMs = r->pullOffsetMs;
                span.endMs = r->pullOffsetMs + r->windowMs;
                span.colour = overPage(T::RefSeries, 0.85f);
                m->refWindowSpans.push_back(span);
            }
            if (y && r) {
                const int32_t later = y->pullOffsetMs - r->pullOffsetMs;
                w.laterBy = awlui::format::formatSigned(later / 1000.0, "s");
                w.laterColour = later >= kLateMs ? T::DeltaWorse : later <= -kEarlyMs ? T::DeltaBetter : T::TextSecondary;
                awlui::TrackLink link;
                link.fromMs = r->pullOffsetMs;
                link.toMs = y->pullOffsetMs;
                link.colour = later >= kLateMs ? T::DeltaWorse : T::TextMuted;
                m->windowLinks.push_back(link);
            }
            const double delta = static_cast<double>((y ? y->damageInWindow : 0) - (r ? r->damageInWindow : 0));
            w.loss = delta;
            w.diff = awlui::format::formatSignedAmount(delta);
            if (r && r->damageInWindow > 0) {
                w.diffPercent = awlui::format::formatSignedPercent(delta, static_cast<double>(r->damageInWindow));
            }
            w.diffColour = awlui::DeltaColour(delta, true);
            if (delta < worst) {
                worst = delta;
                m->largestLoss = static_cast<int>(i);
            }
            // What was pressed less, fewest first; every spell whose count differs
            std::map<uint32_t, int> counts;
            for (uint32_t id : w.youCasts) ++counts[id];
            for (uint32_t id : w.refCasts) --counts[id];
            for (const auto& [id, more] : counts) {
                if (more != 0) w.fewer.push_back({id, name(id), more});
            }
            std::sort(w.fewer.begin(), w.fewer.end(), [](const auto& a, const auto& b) { return a.delta < b.delta; });
            // Buffs up in either window, leaving out ones ruled not worth showing
            std::map<uint32_t, benchmark::WindowBuffPair> byBuff;
            if (y) for (const auto& b : y->buffs) byBuff[b.spellId].youMs += b.overlapMs;
            if (r) for (const auto& b : r->buffs) byBuff[b.spellId].refMs += b.overlapMs;
            std::vector<benchmark::WindowBuffPair> buffs;
            for (auto& [id, up] : byBuff) {
                const auto* aura = classes ? classes->findAura(id) : nullptr;
                if (aura && aura->confirmed && aura->role == benchmark::AuraRole::Unimportant) continue;
                if (up.onlyRef() && up.onlyYou()) continue;
                up.spellId = id;
                buffs.push_back(up);
            }
            benchmark::orderWindowBuffs(buffs, classes);
            for (const auto& up : buffs) {
                if (!w.buffs.empty()) w.buffs += "  \xC2\xB7  ";
                w.buffs += name(up.spellId) + " " + awlui::format::formatSeconds(std::max(up.youMs, up.refMs));
                if (up.onlyRef()) w.buffs += L("benchmark.cd_buff_only_ref");
                if (up.onlyYou()) w.buffs += L("benchmark.cd_buff_only_you");
            }
            w.tip = w.name;
            m->windows.push_back(std::move(w));
        }
        m->youWindowsTotal = std::to_string(youCount) + " \xC2\xB7 " + awlui::format::formatDuration(coveredMs(m->youWindowSpans));
        m->refWindowsTotal = std::to_string(refCount) + " \xC2\xB7 " + awlui::format::formatDuration(coveredMs(m->refWindowSpans));

        // Defensives, by spell
        std::map<uint32_t, std::pair<std::vector<const benchmark::ProfileDefensiveUse*>,
                                     std::vector<const benchmark::ProfileDefensiveUse*>>> defensives;
        for (const auto& use : you.defensiveUses) defensives[use.spellId].first.push_back(&use);
        for (const auto& use : ref.defensiveUses) defensives[use.spellId].second.push_back(&use);
        for (const auto& [id, uses] : defensives) {
            CardModel::Defensive d;
            d.spellId = id;
            d.name = name(id);
            int64_t youTook = 0;
            int64_t refTook = 0;
            for (const auto* use : uses.first) {
                youTook += use->damageTakenInWindow;
                d.youTimes += (d.youTimes.empty() ? "" : ", ") + awlui::format::formatDuration(use->pullOffsetMs);
            }
            for (const auto* use : uses.second) {
                refTook += use->damageTakenInWindow;
                d.refTimes += (d.refTimes.empty() ? "" : ", ") + awlui::format::formatDuration(use->pullOffsetMs);
            }
            d.youUses = std::to_string(uses.first.size());
            d.refUses = std::to_string(uses.second.size());
            d.youTook = awlui::format::formatRounded(static_cast<double>(youTook));
            d.refTook = awlui::format::formatRounded(static_cast<double>(refTook));
            d.diff = awlui::format::formatSignedAmount(static_cast<double>(youTook - refTook));
            d.diffColour = awlui::DeltaColour(static_cast<double>(youTook - refTook), false);
            m->defensives.push_back(std::move(d));
        }
    }

    // --- Damage: one table per breakdown, worst first ------------------------------
    {
        const auto section = [&](const char* captionKey, std::map<uint32_t, std::pair<double, double>> values,
                                 bool higherIsBetter, bool spells, const std::map<uint32_t, std::pair<int, int>>* casts,
                                 const auto& label) {
            CardModel::DamageSection out;
            out.captionKey = captionKey;
            out.higherIsBetter = higherIsBetter;
            out.withCasts = casts != nullptr;
            out.icons = spells;
            double total = 0.0;
            for (const auto& [id, pair] : values) {
                CardModel::DamageRow row;
                row.id = id;
                row.spell = spells;
                row.name = label(id);
                row.delta = pair.first - pair.second;
                row.amount = pair.first;
                row.you = awlui::format::formatRounded(pair.first);
                row.ref = awlui::format::formatRounded(pair.second);
                row.diff = awlui::format::formatSignedAmount(row.delta);
                row.diffColour = awlui::DeltaColour(row.delta, higherIsBetter);
                if (casts) {
                    auto it = casts->find(id);
                    const int yc = it != casts->end() ? it->second.first : 0;
                    const int rc = it != casts->end() ? it->second.second : 0;
                    row.youCasts = yc > 0 ? std::to_string(yc) : awlui::format::kNone;
                    row.refCasts = rc > 0 ? std::to_string(rc) : awlui::format::kNone;
                    if (yc > 0 && rc > 0) {
                        row.tip = row.name + "\n" + LF("benchmark.damage_spell_you", yc, awlui::format::formatRounded(pair.first / yc).c_str()) +
                                  "\n" + LF("benchmark.damage_spell_ref", refName.c_str(), rc,
                                            awlui::format::formatRounded(pair.second / rc).c_str());
                        if (yc < rc) {
                            const std::string about = awlui::format::formatRounded(pair.second / rc * (rc - yc));
                            row.tip += "\n" + (rc - yc == 1 ? LF("benchmark.damage_cast_fewer_one", about.c_str())
                                                            : LF("benchmark.damage_cast_fewer", rc - yc, about.c_str()));
                        }
                    }
                }
                out.scale = std::max(out.scale, std::abs(row.delta));
                total += row.delta;
                out.rows.push_back(std::move(row));
            }
            // Worst first: the biggest loss, or for damage taken the most extra
            // ties (a pull against itself) by the larger amount
            std::sort(out.rows.begin(), out.rows.end(), [higherIsBetter](const auto& a, const auto& b) {
                if (a.delta != b.delta) return higherIsBetter ? a.delta < b.delta : a.delta > b.delta;
                return a.amount > b.amount;
            });
            if (!out.rows.empty()) {
                double topThree = 0.0;
                for (size_t i = 0; i < std::min<size_t>(3, out.rows.size()); ++i) topThree += out.rows[i].delta;
                out.state = LF("benchmark.damage_total", awlui::format::formatSignedAmount(total).c_str(),
                               awlui::format::formatSignedAmount(topThree).c_str());
            }
            return out;
        };

        std::map<uint32_t, std::pair<double, double>> bySpell;
        std::map<uint32_t, std::pair<int, int>> casts;
        for (const auto& phase : you.phases) {
            for (const auto& d : phase.damageBySpell) bySpell[d.spellId].first += static_cast<double>(d.total);
            for (const auto& c : phase.spells) casts[c.spellId].first += c.casts;
        }
        for (const auto& phase : ref.phases) {
            for (const auto& d : phase.damageBySpell) bySpell[d.spellId].second += static_cast<double>(d.total);
            for (const auto& c : phase.spells) casts[c.spellId].second += c.casts;
        }
        m->damage.push_back(section("benchmark.section.by_spell", bySpell, true, true, &casts, name));

        std::map<uint32_t, std::pair<double, double>> byTarget;
        for (const auto& phase : you.phases) {
            for (const auto& d : phase.damageDone) byTarget[d.npcId].first += static_cast<double>(d.total);
        }
        for (const auto& phase : ref.phases) {
            for (const auto& d : phase.damageDone) byTarget[d.npcId].second += static_cast<double>(d.total);
        }
        auto& weights = MobWeightSettings::instance();
        if (byTarget.size() > 1) {
            m->damage.push_back(section("benchmark.section.targets", byTarget, true, false, nullptr,
                                        [&](uint32_t npcId) {
                                            std::string label = npcName(context, npcId);
                                            const float weight = weights.weightFor(npcId);
                                            if (weight < 0.999f) {
                                                label += "  \xC3\x97" + std::to_string(std::lround(weight * 100.0f)) + "%";
                                            }
                                            return label;
                                        }));
        }
        // Weights only matter here when they changed what counts
        if (you.rawDamageDone > 0 && you.weightedDamageDone != you.rawDamageDone) {
            std::string parts;
            for (const auto& [npcId, pair] : byTarget) {
                const float weight = weights.weightFor(npcId);
                if (weight >= 0.999f) continue;
                if (!parts.empty()) parts += ", ";
                parts += LF("benchmark.damage_weight_part", npcName(context, npcId).c_str(),
                            static_cast<int>(std::lround(weight * 100.0f)));
            }
            m->counting = LF("benchmark.damage_counting", awlui::format::formatRounded(static_cast<double>(you.weightedDamageDone)).c_str(),
                             awlui::format::formatRounded(static_cast<double>(you.rawDamageDone)).c_str(), parts.c_str());
        }

        if (you.phases.size() > 1 || ref.phases.size() > 1) {
            CardModel::DamageSection phases;
            phases.captionKey = "benchmark.section.phases";
            phases.youKey = "benchmark.col_your_dps";
            const size_t count = std::max(you.phases.size(), ref.phases.size());
            const auto dpsOf = [](const benchmark::ProfilePhase& p) {
                return p.durationMs > 0 ? static_cast<double>(p.totalDamageDone) * 1000.0 / p.durationMs : 0.0;
            };
            for (size_t i = 0; i < count; ++i) {
                const auto* yp = i < you.phases.size() ? &you.phases[i] : nullptr;
                const auto* rp = i < ref.phases.size() ? &ref.phases[i] : nullptr;
                CardModel::DamageRow row;
                row.spell = false;
                row.name = yp && !yp->label.empty() ? yp->label : rp && !rp->label.empty() ? rp->label
                                                                                           : "P" + std::to_string(i + 1);
                row.youCasts = yp ? awlui::format::formatDuration(yp->durationMs) : std::string(L("benchmark.phase_not_reached"));
                row.refCasts = rp ? awlui::format::formatDuration(rp->durationMs) : std::string(L("benchmark.phase_not_reached"));
                row.notReached = !yp || !rp;
                const double yd = yp ? dpsOf(*yp) : 0.0;
                const double rd = rp ? dpsOf(*rp) : 0.0;
                row.you = awlui::format::formatRounded(yd);
                row.ref = awlui::format::formatRounded(rd);
                row.delta = yd - rd;
                row.diff = awlui::format::formatSignedAmount(row.delta);
                row.diffColour = awlui::DeltaColour(row.delta, true);
                phases.scale = std::max(phases.scale, std::abs(row.delta));
                phases.rows.push_back(std::move(row));
            }
            phases.withCasts = true;
            m->damage.push_back(std::move(phases));
        }

        std::map<uint32_t, std::pair<double, double>> taken;
        std::map<uint32_t, std::pair<int, int>> hits;
        for (const auto& phase : you.phases) {
            for (const auto& t : phase.damageTaken) {
                taken[t.spellId].first += static_cast<double>(t.total);
                hits[t.spellId].first += t.hits;
            }
        }
        for (const auto& phase : ref.phases) {
            for (const auto& t : phase.damageTaken) {
                taken[t.spellId].second += static_cast<double>(t.total);
                hits[t.spellId].second += t.hits;
            }
        }
        if (!taken.empty()) {
            auto section_ = section("benchmark.section.taken_by_spell", taken, false, true, &hits, name);
            for (auto& row : section_.rows) row.tip.clear();
            section_.youKey = "benchmark.col_your_hits";
            m->damage.push_back(std::move(section_));
        }
    }

    // --- Over time: the running gap, and what each of you was doing -----------------
    {
        const int32_t bucket = std::max(ref.bucketMs, 1);
        const size_t count = std::max(you.timeline.size(), ref.timeline.size());
        double youSum = 0.0;
        double refSum = 0.0;
        for (size_t i = 0; i < count; ++i) {
            if (i < you.timeline.size()) youSum += static_cast<double>(you.timeline[i].damageDone);
            if (i < ref.timeline.size()) refSum += static_cast<double>(ref.timeline[i].damageDone);
            m->gapTimes.push_back(std::min(static_cast<int32_t>((i + 1) * bucket), m->lengthMs));
            m->gapValues.push_back(youSum - refSum);
        }
        double low = 0.0, high = 0.0;
        for (double v : m->gapValues) {
            low = std::min(low, v);
            high = std::max(high, v);
        }
        m->gapStep = awlui::GapGridStep(low, high);
        const double end = m->gapValues.empty() ? 0.0 : m->gapValues.back();
        m->gapEnd = awlui::format::formatSignedAmount(end);
        m->gapEndColour = awlui::DeltaColour(end, true);

        // Where it grew fastest: the 20s it fell most
        const size_t span = std::min<size_t>(4, std::max<size_t>(count, 1));
        double steepest = 0.0;
        for (size_t i = 0; i + span <= count; ++i) {
            const double before = i > 0 ? m->gapValues[i - 1] : 0.0;
            const double drop = m->gapValues[i + span - 1] - before;
            if (drop < steepest) {
                steepest = drop;
                m->fastestFrom = static_cast<int32_t>(i * bucket);
                m->fastestTo = m->gapTimes[i + span - 1];
            }
        }

        const auto idleSpans = [&](const MentorProfile& p, ImVec4 colour, std::string& total) {
            std::vector<awlui::TrackSpan> out;
            int32_t sum = 0;
            for (const auto& gap : p.downtimeGaps) {
                if (gap.durationMs < 1000) continue;
                awlui::TrackSpan span;
                span.startMs = gap.startMs;
                span.endMs = gap.startMs + gap.durationMs;
                span.colour = gap.inCooldown ? T::DeltaWorse : overPage(colour, 0.65f);
                out.push_back(span);
                sum += gap.durationMs;
            }
            total = awlui::format::formatDuration(sum);
            return out;
        };
        m->youIdle = idleSpans(you, userColour_, m->youIdleTotal);
        m->refIdle = idleSpans(ref, T::RefSeries, m->refIdleTotal);

        const auto movingSpans = [&](const MentorProfile& p, ImVec4 colour, std::string& total, std::string& tip,
                                     bool& has) {
            std::vector<awlui::TrackSpan> out;
            has = p.positions.size() > 1;
            if (!has) {
                total = awlui::format::kNone;
                return out;
            }
            float distance = 0.0f;
            double fromBoss = 0.0;
            int bossSamples = 0;
            int32_t runStart = -1;
            int32_t movingMs = 0;
            const auto close = [&](int32_t endMs) {
                // Runs shorter than 2s are strafing in place
                if (runStart >= 0 && endMs - runStart >= 2000) {
                    awlui::TrackSpan span;
                    span.startMs = runStart;
                    span.endMs = endMs;
                    span.colour = overPage(colour, 0.8f);
                    out.push_back(span);
                    movingMs += endMs - runStart;
                }
                runStart = -1;
            };
            for (size_t i = 1; i < p.positions.size(); ++i) {
                const auto& a = p.positions[i - 1];
                const auto& b = p.positions[i];
                const float step = std::hypot(b.x - a.x, b.y - a.y);
                distance += step;
                const float perSecond = step * 1000.0f / static_cast<float>(std::max(b.timeMs - a.timeMs, 1));
                if (perSecond >= kMovingYardsPerSecond) {
                    if (runStart < 0) runStart = a.timeMs;
                } else {
                    close(a.timeMs);
                }
                if (b.hasBoss) {
                    fromBoss += std::hypot(b.x - b.bossX, b.y - b.bossY);
                    ++bossSamples;
                }
            }
            close(p.positions.back().timeMs);
            total = awlui::format::formatDuration(movingMs);
            tip = LF("benchmark.moving_tip", static_cast<int>(std::lround(distance)), total.c_str(),
                     awlui::format::formatDuration(p.pullDurationMs).c_str(),
                     bossSamples > 0 ? fromBoss / bossSamples : 0.0);
            return out;
        };
        m->youMoving = movingSpans(you, userColour_, m->youMovingTotal, m->youMovingTip, m->youHasPositions);
        m->refMoving = movingSpans(ref, T::RefSeries, m->refMovingTotal, m->refMovingTip, m->refHasPositions);

        // The answer in one sentence
        const double refTotal = std::max(refSum, 1.0);
        double widest = 0.0;
        for (double v : m->gapValues) widest = std::max(widest, std::abs(v));
        if (widest < 0.005 * refTotal) {
            m->answer = LF("benchmark.gap_level", awlui::format::formatRounded(0.005 * refTotal).c_str());
        } else if (low >= 0.0) {
            m->answer = LF("benchmark.gap_ahead", awlui::format::formatDuration(0).c_str());
        } else if (m->fastestFrom >= 0) {
            const std::string from = awlui::format::formatDuration(m->fastestFrom);
            const std::string to = awlui::format::formatDuration(m->fastestTo);
            const std::string lost = awlui::format::formatSignedAmount(steepest);
            std::string why;
            const auto covered = [&](const std::vector<awlui::TrackSpan>& spans) {
                int32_t sum = 0;
                for (const auto& s : spans) sum += overlapMs(s.startMs, s.endMs, m->fastestFrom, m->fastestTo);
                return sum;
            };
            const ProfileCooldownUse* refWindow = nullptr;
            for (const auto& use : ref.cooldownUses) {
                if (overlapMs(use.pullOffsetMs, use.pullOffsetMs + use.windowMs, m->fastestFrom, m->fastestTo) > 0) {
                    refWindow = &use;
                    break;
                }
            }
            if (refWindow && covered(m->youWindowSpans) == 0) {
                why = LF("benchmark.gap_why_ref_cd", refName.c_str(), name(refWindow->spellId).c_str());
            } else if (covered(m->youIdle) >= 3000) {
                why = LF("benchmark.gap_why_idle", awlui::format::formatSeconds(covered(m->youIdle)).c_str());
            } else if (covered(m->youMoving) >= 3000) {
                why = LF("benchmark.gap_why_moving", awlui::format::formatSeconds(covered(m->youMoving)).c_str());
            }
            m->answer = why.empty() ? LF("benchmark.gap_fastest_plain", from.c_str(), to.c_str(), lost.c_str())
                                    : LF("benchmark.gap_fastest", from.c_str(), to.c_str(), lost.c_str(), why.c_str());
        }

        // Your gaps in casting, longest first as stored
        int32_t youGapTime = 0;
        int youGapCount = 0;
        for (const auto& gap : you.downtimeGaps) {
            if (gap.durationMs < 1000) continue;
            CardModel::Gap g;
            g.startMs = gap.startMs;
            g.at = awlui::format::formatDuration(gap.startMs);
            g.length = awlui::format::formatSeconds(gap.durationMs);
            g.where = L(gap.inCooldown ? "benchmark.gap_in_cd" : "benchmark.gap_between");
            g.whereColour = gap.inCooldown ? T::DeltaWorse : T::TextSecondary;
            if (gap.cancelledCast) g.where += ", " + LF("benchmark.downtime_cancelled", name(gap.cancelledSpellId).c_str());
            g.lastId = gap.beforeSpellId != 0 ? gap.beforeSpellId : gap.leadIn.empty() ? 0 : gap.leadIn.back().spellId;
            g.nextId = gap.afterSpellId;
            g.last = g.lastId ? name(g.lastId) : std::string();
            g.next = g.nextId ? name(g.nextId) : std::string();
            for (uint32_t id : gap.debuffSpellIds) g.onYou += (g.onYou.empty() ? "" : ", ") + name(id);
            youGapTime += gap.durationMs;
            ++youGapCount;
            m->gaps.push_back(std::move(g));
        }
        int32_t refGapTime = 0;
        int refGapCount = 0;
        for (const auto& gap : ref.downtimeGaps) {
            if (gap.durationMs < 1000) continue;
            refGapTime += gap.durationMs;
            ++refGapCount;
        }
        m->gapsTotals = LF("benchmark.gaps_totals", awlui::format::formatDuration(youGapTime).c_str(), youGapCount,
                           refName.c_str(), awlui::format::formatDuration(refGapTime).c_str(), refGapCount);
    }

    // The icons the tabs draw, mapped once
    if (context.iconLoader) {
        std::unordered_set<uint32_t> ids;
        for (const auto& w : m->windows) {
            ids.insert(w.spellIds.begin(), w.spellIds.end());
            ids.insert(w.youCasts.begin(), w.youCasts.end());
            ids.insert(w.refCasts.begin(), w.refCasts.end());
            for (const auto& f : w.fewer) ids.insert(f.spellId);
        }
        for (const auto& d : m->defensives) ids.insert(d.spellId);
        for (const auto& section : m->damage) {
            if (!section.icons) continue;
            for (const auto& row : section.rows) ids.insert(row.id);
        }
        for (const auto& g : m->gaps) {
            ids.insert(g.lastId);
            ids.insert(g.nextId);
        }
        ids.erase(0);
        context.iconLoader->loadMappingsForIds(ids);
    }
    if (windowCursor_ < 0 || windowCursor_ >= static_cast<int>(m->windows.size())) windowCursor_ = m->largestLoss;
    model_ = std::move(m);
}

// --- Cooldowns ------------------------------------------------------------------------

void UIBenchmarkReportCard::renderCooldowns(const ReportContext& context, float width) {
    const float s = awlui::Scale();
    const CardModel& m = *model_;
    const ImVec2 origin = awlui::Cursor();
    const auto icon = [&](uint32_t id) {
        return context.iconLoader && id ? context.iconLoader->getSpellIcon(id) : ImTextureID{};
    };
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));

    if (m.windows.empty()) {
        const awlui::RowState row = awlui::BeginRow("##none", width, 40.0f * s);
        awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Body, L("benchmark.no_cooldowns"), T::TextSecondary);
        const float x = 12.0f * s + awlui::TextWidth(TextRole::Body, L("benchmark.no_cooldowns")) + 12.0f * s;
        awlui::MoveTo(ImVec2(row.min.x + x, row.min.y + 9.0f * s));
        if (awlui::Button(L("common.change_spell_roles"), awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) {
            pendingAction_ = ReportAction::ReviewClasses;
        }
        awlui::EndRow();
    } else {
        // When: your windows over the reference's, matched pairs joined
        awlui::SectionCaption(L("benchmark.cd_when"), L("benchmark.cd_totals"), T::TextMuted, width);
        const float laneH = 26.0f * s;
        awlui::PullAxis axis;
        axis.x0 = origin.x + 124.0f * s;
        axis.x1 = origin.x + width - 132.0f * s;
        axis.lengthMs = m.lengthMs;
        const float lanesTop = awlui::Cursor().y;
        int hoveredWindow = -1;
        const auto lane = [&](const char* who, const std::vector<awlui::TrackSpan>& spans, const std::string& total,
                              ImVec4 totalColour) {
            const awlui::RowState row = awlui::BeginRow(who, width, laneH);
            awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Caption, who, T::TextMuted);
            const int over = awlui::TrackSpans(axis, row.min.y, laneH, spans.data(), static_cast<int>(spans.size()),
                                               12.0f * s);
            awlui::CellFigure(row, width - 12.0f * s, total.c_str(), totalColour);
            awlui::EndRow();
            return over;
        };
        const int overYou = lane(L("common.you"), m.youWindowSpans, m.youWindowsTotal, T::TextPrimary);
        const int overRef = lane(L("benchmark.who_ref"), m.refWindowSpans, m.refWindowsTotal, T::TextSecondary);
        awlui::TrackLinks(axis, lanesTop + laneH + 7.0f * s, lanesTop + laneH - 7.0f * s, m.windowLinks.data(),
                          static_cast<int>(m.windowLinks.size()));
        // A bar under the mouse names its window and puts the cursor on it
        const auto windowAt = [&](bool youSide, int index) {
            int seen = -1;
            for (size_t i = 0; i < m.windows.size(); ++i) {
                if ((youSide ? m.windows[i].youStartMs : m.windows[i].refStartMs) >= 0 && ++seen == index) {
                    return static_cast<int>(i);
                }
            }
            return -1;
        };
        if (overYou >= 0) hoveredWindow = windowAt(true, overYou);
        if (overRef >= 0) hoveredWindow = windowAt(false, overRef);
        if (hoveredWindow >= 0) {
            windowCursor_ = hoveredWindow;
            awlui::ShowTooltip(m.windows[hoveredWindow].tip.c_str());
            if (awlui::MouseIn(ImVec2(axis.x0, lanesTop), ImVec2(axis.x1, lanesTop + laneH * 2.0f)) &&
                awlui::MouseClicked()) {
                openWindow_ = openWindow_ == hoveredWindow ? -1 : hoveredWindow;
            }
        }
        awlui::TimeAxis(axis, awlui::Cursor().y, 22.0f * s, -1);
        awlui::Reserve(ImVec2(width, 22.0f * s + 12.0f * s));

        // One line per window
        const float diffW = 128.0f * s;
        const float goW = 24.0f * s;
        const float diffR = width - goW;
        const float refDmgR = diffR - diffW - 16.0f * s;
        const float youDmgR = refDmgR - 112.0f * s;
        const float laterR = youDmgR - 112.0f * s;
        const float refOpenR = laterR - 96.0f * s;
        const float youOpenR = refOpenR - 88.0f * s;
        const awlui::ColumnLabel labels[] = {
            {"#", 12.0f * s, false},
            {L("common.window"), 40.0f * s, false},
            {L("benchmark.col_you_opened"), youOpenR, true},
            {L("benchmark.who_ref"), refOpenR, true},
            {L("benchmark.col_later_by"), laterR, true},
            {L("benchmark.col_your_damage"), youDmgR, true},
            {L("benchmark.who_ref"), refDmgR, true},
            {L("common.difference"), diffR, true},
        };
        awlui::ColumnLabels(labels, 8, width, 28.0f * s);
        if (awlui::KeysFree()) {
            const int n = static_cast<int>(m.windows.size());
            if (awlui::KeyPressed(ImGuiKey_DownArrow)) windowCursor_ = std::min(windowCursor_ + 1, n - 1);
            if (awlui::KeyPressed(ImGuiKey_UpArrow)) windowCursor_ = std::max(windowCursor_ - 1, 0);
            if (awlui::EnterPressed() && windowCursor_ >= 0) {
                openWindow_ = openWindow_ == windowCursor_ ? -1 : windowCursor_;
            }
        }
        for (size_t i = 0; i < m.windows.size(); ++i) {
            const CardModel::Window& w = m.windows[i];
            const bool open = openWindow_ == static_cast<int>(i);
            awlui::PushId(static_cast<int>(i));
            const awlui::RowState row = awlui::BeginRow("##window", width, 40.0f * s, windowCursor_ == static_cast<int>(i));
            if (row.clicked) openWindow_ = open ? -1 : static_cast<int>(i);
            if (row.hovered) windowCursor_ = static_cast<int>(i);
            const float midY = (row.min.y + row.max.y) * 0.5f;
            awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Caption, w.number.c_str(), T::TextMuted);
            std::vector<ImTextureID> icons;
            for (uint32_t id : w.spellIds) icons.push_back(icon(id));
            const float iconsW = awlui::IconRunWidth(static_cast<int>(icons.size()), 20.0f * s);
            awlui::IconRun(ImVec2(row.min.x + 40.0f * s, midY), icons.data(), static_cast<int>(icons.size()),
                           iconsW, 20.0f * s);
            const float nameX = 40.0f * s + iconsW + 10.0f * s;
            awlui::CellText(row, nameX, youOpenR - 80.0f * s - nameX, open ? TextRole::Subheading : TextRole::Body,
                            w.name.c_str());
            if (w.youStartMs >= 0) {
                awlui::CellFigure(row, youOpenR, w.youOpened.c_str());
            } else {
                awlui::CellText(row, youOpenR - awlui::TextWidth(TextRole::Body, w.youOpened.c_str()), 0.0f,
                                TextRole::Body, w.youOpened.c_str(), T::TextMuted);
            }
            awlui::CellFigure(row, refOpenR, w.refOpened.c_str(), T::TextSecondary);
            awlui::CellFigure(row, laterR, w.laterBy.c_str(), w.laterColour);
            awlui::CellFigure(row, youDmgR, w.youDamage.c_str());
            awlui::CellFigure(row, refDmgR, w.refDamage.c_str(), T::TextSecondary);
            const float pctW = w.diffPercent.empty() ? 0.0f : awlui::TextWidth(TextRole::NumberSmall, w.diffPercent.c_str()) + 6.0f * s;
            awlui::CellFigure(row, diffR - pctW, w.diff.c_str(), w.diffColour);
            if (pctW > 0.0f) {
                awlui::CellText(row, diffR - pctW + 6.0f * s, 0.0f, TextRole::NumberSmall, w.diffPercent.c_str(),
                                overPage(w.diffColour, 0.75f));
            }
            const float size = 12.0f * s;
            awlui::DrawIcon(open ? awlui::icons::ChevronDown : awlui::icons::ChevronRight,
                            ImVec2(row.min.x + width - 6.0f * s - size, midY - size * 0.5f), size,
                            row.hovered || open ? T::TextPrimary : T::TextDisabled);
            awlui::EndRow();

            if (open) {
                awlui::BeginInset("##detail", width);
                const auto runLine = [&](const char* who, const std::vector<uint32_t>& casts, ImVec4 figureColour) {
                    const awlui::RowState line = awlui::BeginRow(who, width, 32.0f * s);
                    awlui::CellText(line, 40.0f * s, 0.0f, TextRole::Caption, who, T::TextMuted);
                    std::vector<ImTextureID> run;
                    for (uint32_t id : casts) run.push_back(icon(id));
                    const std::string figure = LF("benchmark.cd_casts", static_cast<int>(casts.size()));
                    awlui::IconRun(ImVec2(line.min.x + 140.0f * s, (line.min.y + line.max.y) * 0.5f), run.data(),
                                   static_cast<int>(run.size()), width - 140.0f * s - 120.0f * s, 20.0f * s);
                    awlui::CellFigure(line, width - 12.0f * s, figure.c_str(), figureColour);
                    awlui::EndRow();
                };
                runLine(L("common.you"), w.youCasts, T::TextPrimary);
                runLine(L("benchmark.who_ref"), w.refCasts, T::TextSecondary);
                {
                    const awlui::RowState line = awlui::BeginRow("##fewer", width, 28.0f * s);
                    const bool onlyFewer = std::ranges::all_of(w.fewer, [](const auto& f) { return f.delta < 0; });
                    awlui::CellText(line, 40.0f * s, 0.0f, TextRole::Caption,
                                    onlyFewer ? L("benchmark.cd_fewer") : L("common.difference"), T::TextMuted);
                    if (w.fewer.empty()) {
                        awlui::CellText(line, 140.0f * s, 0.0f, TextRole::Body, L("benchmark.cd_same_casts"), T::TextMuted);
                    }
                    float x = 140.0f * s;
                    for (const auto& f : w.fewer) {
                        awlui::CellIcon(line, x, icon(f.spellId), 16.0f * s);
                        x += 22.0f * s;
                        awlui::CellText(line, x, 0.0f, TextRole::Body, f.name.c_str(), T::TextSecondary);
                        x += awlui::TextWidth(TextRole::Body, f.name.c_str()) + 6.0f * s;
                        const std::string count = awlui::format::formatSignedWhole(f.delta);
                        awlui::CellText(line, x, 0.0f, TextRole::Number, count.c_str(),
                                        f.delta < 0 ? T::DeltaWorse : T::TextSecondary);
                        x += awlui::TextWidth(TextRole::Number, count.c_str()) + 24.0f * s;
                        if (x > width - 160.0f * s) break;
                    }
                    awlui::EndRow();
                }
                {
                    const awlui::RowState line = awlui::BeginRow("##buffs", width, 28.0f * s);
                    awlui::CellText(line, 40.0f * s, 0.0f, TextRole::Caption, L("common.buffs"), T::TextMuted);
                    awlui::CellText(line, 140.0f * s, width - 152.0f * s, TextRole::Body,
                                    w.buffs.empty() ? awlui::format::kNone : w.buffs.c_str(), T::TextSecondary);
                    if (line.hovered && awlui::TextWidth(TextRole::Body, w.buffs.c_str()) > width - 152.0f * s) {
                        awlui::ShowTooltip(w.buffs.c_str());
                    }
                    awlui::EndRow();
                }
                awlui::EndInset();
            }
            awlui::PopId();
        }
    }

    // Defensives
    awlui::Reserve(ImVec2(width, 20.0f * s));
    awlui::SectionCaption(L("benchmark.cd_defensives"), L("benchmark.cd_defensives_state"), T::TextMuted, width);
    if (m.defensives.empty()) {
        const awlui::RowState row = awlui::BeginRow("##nodefensives", width, 36.0f * s);
        awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Body, L("benchmark.cd_no_defensives"), T::TextMuted);
        awlui::EndRow();
    } else {
        const float diffR = width - 28.0f * s;
        const float refTookR = diffR - 128.0f * s;
        const float youTookR = refTookR - 104.0f * s;
        const float refUsesR = youTookR - 104.0f * s;
        const float youUsesR = refUsesR - 72.0f * s;
        const awlui::ColumnLabel labels[] = {
            {L("common.spell"), 44.0f * s, false},
            {L("benchmark.col_your_uses"), youUsesR, true},
            {L("benchmark.who_ref"), refUsesR, true},
            {L("benchmark.col_you_took"), youTookR, true},
            {L("benchmark.who_ref"), refTookR, true},
            {L("common.difference"), diffR, true},
        };
        awlui::ColumnLabels(labels, 6, width, 28.0f * s);
        for (size_t i = 0; i < m.defensives.size(); ++i) {
            const auto& d = m.defensives[i];
            awlui::PushId(static_cast<int>(i));
            const awlui::RowState row = awlui::BeginRow("##defensive", width, 36.0f * s);
            awlui::CellIcon(row, 12.0f * s, icon(d.spellId), 20.0f * s);
            awlui::CellText(row, 44.0f * s, youUsesR - 88.0f * s - 44.0f * s, TextRole::Body, d.name.c_str());
            awlui::CellFigure(row, youUsesR, d.youUses.c_str());
            awlui::CellFigure(row, refUsesR, d.refUses.c_str(), T::TextSecondary);
            awlui::CellFigure(row, youTookR, d.youTook.c_str());
            awlui::CellFigure(row, refTookR, d.refTook.c_str(), T::TextSecondary);
            awlui::CellFigure(row, diffR, d.diff.c_str(), d.diffColour);
            if (row.hovered) {
                const std::string tip = std::string(L("common.you")) + ": " + (d.youTimes.empty() ? awlui::format::kNone : d.youTimes) +
                                        "\n" + L("benchmark.who_ref") + ": " + (d.refTimes.empty() ? awlui::format::kNone : d.refTimes);
                awlui::ShowTooltip(tip.c_str());
            }
            awlui::EndRow();
            awlui::PopId();
        }
    }
    awlui::PopSpacing();
}

// --- Damage ------------------------------------------------------------------------------

void UIBenchmarkReportCard::renderDamage(const ReportContext& context, float width) {
    const float s = awlui::Scale();
    const CardModel& m = *model_;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (!m.counting.empty()) {
        const awlui::RowState row = awlui::BeginRow("##counting", width, 30.0f * s);
        awlui::CellText(row, 12.0f * s, width - 24.0f * s, TextRole::Body, m.counting.c_str(), T::TextMuted);
        awlui::EndRow();
        awlui::Reserve(ImVec2(width, 8.0f * s));
    }
    const bool showBar = width / s >= 1200.0f;
    const float barW = (width / s >= 1400.0f ? 200.0f : 160.0f) * s;
    for (size_t si = 0; si < m.damage.size(); ++si) {
        const CardModel::DamageSection& section = m.damage[si];
        if (section.rows.empty()) continue;
        awlui::PushId(static_cast<int>(si));
        if (si > 0) awlui::Reserve(ImVec2(width, 20.0f * s));
        awlui::SectionCaption(L(section.captionKey), section.state.c_str(), T::TextMuted, width);
        const float barR = width - 12.0f * s;
        const float diffR = showBar ? barR - barW - 24.0f * s : barR;
        const float refR = diffR - 120.0f * s;
        const float youR = refR - 112.0f * s;
        const float refCastsR = youR - 112.0f * s;
        const float youCastsR = refCastsR - 80.0f * s;
        const bool phases = section.captionKey == std::string("benchmark.section.phases");
        const bool taken = section.captionKey == std::string("benchmark.section.taken_by_spell");
        const float nameX = section.icons ? 44.0f * s : 12.0f * s;
        const awlui::ColumnLabel labels[] = {
            {L(phases ? "common.phase" : taken ? "common.ability" : section.icons ? "common.spell"
                                                                                                 : "common.target"),
             nameX, false},
            {section.withCasts ? L(phases ? "benchmark.col_your_length" : taken ? "benchmark.col_your_hits"
                                                                                : "benchmark.col_your_casts")
                               : nullptr,
             youCastsR, true},
            {section.withCasts ? L("benchmark.who_ref") : nullptr, refCastsR, true},
            {L(phases ? "benchmark.col_your_dps" : taken ? "benchmark.col_you_took" : "benchmark.col_your_damage"), youR,
             true},
            {L("benchmark.who_ref"), refR, true},
            {L("common.difference"), diffR, true},
            {showBar ? L(section.higherIsBetter ? "benchmark.col_lost" : "benchmark.col_less") : nullptr,
             barR - barW, false},
            {showBar ? L(section.higherIsBetter ? "benchmark.col_gained" : "common.more") : nullptr, barR, true},
        };
        awlui::ColumnLabels(labels, 8, width, 28.0f * s);
        for (size_t i = 0; i < section.rows.size(); ++i) {
            const auto& r = section.rows[i];
            awlui::PushId(static_cast<int>(i));
            const awlui::RowState row = awlui::BeginRow("##damage", width, 36.0f * s,
                                                        damageCursor_.first == static_cast<int>(si) &&
                                                            damageCursor_.second == static_cast<int>(i));
            if (section.icons && context.iconLoader) {
                awlui::CellIcon(row, 12.0f * s, context.iconLoader->getSpellIcon(r.id), 20.0f * s);
            }
            const float nameRight = section.withCasts ? youCastsR - 72.0f * s : youR - 104.0f * s;
            awlui::CellText(row, nameX, nameRight - nameX, TextRole::Body, r.name.c_str());
            if (section.withCasts) {
                awlui::CellFigure(row, youCastsR, r.youCasts.c_str(), r.notReached ? T::Warn : T::TextPrimary);
                awlui::CellFigure(row, refCastsR, r.refCasts.c_str(), T::TextSecondary);
            }
            awlui::CellFigure(row, youR, r.you.c_str());
            awlui::CellFigure(row, refR, r.ref.c_str(), T::TextSecondary);
            awlui::CellFigure(row, diffR, r.diff.c_str(), r.diffColour);
            if (showBar) {
                awlui::DeltaBar(ImVec2(row.min.x + barR - barW, row.min.y), ImVec2(row.min.x + barR, row.max.y), r.delta,
                                section.scale, section.higherIsBetter);
            }
            if (row.hovered && !r.tip.empty()) awlui::ShowTooltip(r.tip.c_str());
            awlui::EndRow();
            awlui::PopId();
        }
        awlui::PopId();
    }
    if (m.damage.empty() || std::all_of(m.damage.begin(), m.damage.end(), [](const auto& d) { return d.rows.empty(); })) {
        awlui::Muted(L("benchmark.no_sources"));
    }
    awlui::PopSpacing();
}

// --- Over time ---------------------------------------------------------------------------

void UIBenchmarkReportCard::renderOverTime(const ReportContext& context, float width) {
    const float s = awlui::Scale();
    const CardModel& m = *model_;
    const ImVec2 origin = awlui::Cursor();
    const bool compact = awlui::PageSize().y / s < 800.0f;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));

    // The answer, then the gap and the lanes on one axis
    {
        const awlui::RowState row = awlui::BeginRow("##answer", width, 32.0f * s);
        awlui::CellText(row, 12.0f * s, width - 24.0f * s, TextRole::Body, m.answer.c_str(), T::TextSecondary);
        awlui::EndRow();
    }
    awlui::Reserve(ImVec2(width, 8.0f * s));
    awlui::PullAxis axis;
    axis.x0 = origin.x + 196.0f * s;
    axis.x1 = origin.x + width - 132.0f * s;
    axis.lengthMs = m.lengthMs;
    const float chartTop = awlui::Cursor().y;
    const float chartH = (compact ? 150.0f : 190.0f) * s;
    awlui::GapSeries series;
    series.timesMs = m.gapTimes.data();
    series.values = m.gapValues.data();
    series.count = static_cast<int>(m.gapValues.size());
    series.gridStep = m.gapStep;
    series.bandFromMs = m.fastestFrom;
    series.bandToMs = m.fastestTo;
    awlui::TrackGap(axis, chartTop, chartH, series);
    awlui::TextAt(ImVec2(origin.x + 12.0f * s, chartTop + 6.0f * s), TextRole::Caption, L("benchmark.gap_caption"), 0.0f,
                  T::TextSecondary);
    awlui::TextAt(ImVec2(origin.x + 12.0f * s, chartTop + 6.0f * s + awlui::LineHeight(TextRole::Caption) + 2.0f * s),
                  TextRole::Caption, LF("benchmark.gap_sub", awlui::format::playerName(context.mentorName).c_str()).c_str(),
                  0.0f, T::TextMuted);
    const float endW = awlui::TextWidth(TextRole::Number, m.gapEnd.c_str());
    awlui::TextAt(ImVec2(origin.x + width - 12.0f * s - endW, chartTop + 6.0f * s), TextRole::Number, m.gapEnd.c_str(),
                  0.0f, m.gapEndColour);
    const float endCapW = awlui::TextWidth(TextRole::Caption, L("benchmark.gap_end"));
    awlui::TextAt(ImVec2(origin.x + width - 12.0f * s - endCapW,
                         chartTop + 6.0f * s + awlui::LineHeight(TextRole::Number) + 2.0f * s),
                  TextRole::Caption, L("benchmark.gap_end"), 0.0f, T::TextMuted);
    awlui::Reserve(ImVec2(width, chartH));

    const float laneH = (compact ? 20.0f : 24.0f) * s;
    const std::string refName = awlui::format::playerName(context.mentorName);
    const auto lane = [&](const char* id, const char* group, bool you, const std::vector<awlui::TrackSpan>& spans,
                          const std::string& total, bool hasData, const std::string& tip) {
        const awlui::RowState row = awlui::BeginRow(id, width, laneH);
        if (group) awlui::CellText(row, 12.0f * s, 96.0f * s, TextRole::Caption, group, T::TextSecondary);
        awlui::CellText(row, 112.0f * s, 76.0f * s, TextRole::Caption, you ? L("common.you") : refName.c_str(),
                        you ? userColour_ : T::RefSeries);
        if (hasData) {
            awlui::TrackSpans(axis, row.min.y, laneH, spans.data(), static_cast<int>(spans.size()), 10.0f * s);
        } else {
            awlui::CellText(row, axis.x0 - row.min.x + 8.0f * s, 0.0f, TextRole::Caption, L("benchmark.lane_no_data"),
                            T::TextMuted);
        }
        awlui::CellFigure(row, width - 12.0f * s, total.c_str(), you ? T::TextPrimary : T::TextSecondary);
        if (!tip.empty() && awlui::MouseIn(ImVec2(row.min.x + width - 120.0f * s, row.min.y), row.max)) {
            awlui::ShowTooltip(tip.c_str());
        }
        awlui::EndRow();
    };
    lane("##cdyou", L("common.cooldowns"), true, m.youWindowSpans, m.youWindowsTotal, true, {});
    lane("##cdref", nullptr, false, m.refWindowSpans, m.refWindowsTotal, true, {});
    lane("##idleyou", L("common.not_casting"), true, m.youIdle, m.youIdleTotal, true, {});
    lane("##idleref", nullptr, false, m.refIdle, m.refIdleTotal, true, {});
    lane("##moveyou", L("benchmark.lane_moving"), true, m.youMoving, m.youMovingTotal, m.youHasPositions, m.youMovingTip);
    lane("##moveref", nullptr, false, m.refMoving, m.refMovingTotal, m.refHasPositions, m.refMovingTip);
    const float lanesBottom = awlui::Cursor().y;
    awlui::TimeAxis(axis, lanesBottom, 20.0f * s, -1);
    awlui::Reserve(ImVec2(width, 20.0f * s));

    // The hairline through the chart and every lane, and what was going on then
    int32_t at = awlui::TrackHoverMs(axis, chartTop, lanesBottom);
    if (at >= 0 && awlui::MouseClicked()) pinnedMs_ = at;
    if (pinnedMs_ >= 0 && awlui::KeysFree()) {
        const int32_t step = std::max(context.mentorProfile->bucketMs, 1000);
        if (awlui::KeyPressed(ImGuiKey_LeftArrow)) pinnedMs_ = std::max(pinnedMs_ - step, 0);
        if (awlui::KeyPressed(ImGuiKey_RightArrow)) pinnedMs_ = std::min(pinnedMs_ + step, m.lengthMs);
    }
    const bool hovering = at >= 0;
    if (!hovering) at = pinnedMs_;
    if (at >= 0) {
        awlui::TrackCursor(axis, chartTop, lanesBottom, at);
        if (hovering && awlui::BeginRichTooltipNow()) {
            awlui::Subheading(awlui::format::formatDuration(at).c_str());
            // The gap at that moment
            double gap = 0.0;
            for (size_t i = 0; i < m.gapTimes.size(); ++i) {
                if (m.gapTimes[i] > at) break;
                gap = m.gapValues[i];
            }
            const std::string amountText = awlui::format::formatRounded(std::abs(gap));
            awlui::TextIn(TextRole::Body, awlui::DeltaColour(gap, true),
                          LF(gap < 0.0 ? "benchmark.hair_behind" : "benchmark.hair_ahead", amountText.c_str()).c_str());
            const auto upAt = [&](const MentorProfile& p, const char* who) {
                for (const auto& use : p.cooldownUses) {
                    if (at >= use.pullOffsetMs && at < use.pullOffsetMs + use.windowMs) {
                        awlui::TextIn(TextRole::Body, T::TextSecondary,
                                      LF("benchmark.hair_up_since", who, spellName(context, use.spellId).c_str(),
                                         awlui::format::formatDuration(use.pullOffsetMs).c_str()).c_str());
                    }
                }
            };
            upAt(*context.mentorProfile, refName.c_str());
            upAt(*context.userProfile, L("common.you"));
            const auto inside = [at](const std::vector<awlui::TrackSpan>& spans) {
                return std::any_of(spans.begin(), spans.end(), [at](const auto& sp) { return at >= sp.startMs && at < sp.endMs; });
            };
            if (inside(m.youMoving)) awlui::Muted(L("benchmark.hair_moving"));
            if (inside(m.youIdle)) awlui::Muted(L("benchmark.hair_idle"));
            awlui::EndRichTooltip();
        }
    }

    // Your gaps in casting
    awlui::Reserve(ImVec2(width, 20.0f * s));
    awlui::SectionCaption(L("benchmark.section.gaps"), m.gapsTotals.c_str(), T::TextMuted, width);
    if (awlui::LastItemHovered()) awlui::ItemTooltip(L("benchmark.downtime_caveat"));
    if (m.gaps.empty()) {
        const awlui::RowState row = awlui::BeginRow("##nogaps", width, 32.0f * s);
        awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Body, L("benchmark.downtime_none"), T::TextSecondary);
        awlui::EndRow();
    } else {
        const float atR = 64.0f * s;
        const float lengthR = atR + 64.0f * s;
        const float whereX = lengthR + 24.0f * s;
        const float lastX = whereX + 180.0f * s;
        const float nextX = lastX + 220.0f * s;
        const float onYouX = nextX + 220.0f * s;
        const awlui::ColumnLabel labels[] = {
            {L("benchmark.col_at"), atR, true},
            {L("common.length"), lengthR, true},
            {L("benchmark.col_where"), whereX, false},
            {L("common.last_cast"), lastX, false},
            {L("common.next_cast"), nextX, false},
            {L("benchmark.col_on_you"), onYouX, false},
        };
        awlui::ColumnLabels(labels, 6, width, 28.0f * s);
        for (size_t i = 0; i < m.gaps.size(); ++i) {
            const auto& g = m.gaps[i];
            awlui::PushId(static_cast<int>(i));
            const awlui::RowState row = awlui::BeginRow("##gap", width, 32.0f * s);
            if (row.hovered) pinnedMs_ = g.startMs;
            awlui::CellFigure(row, atR, g.at.c_str(), T::TextSecondary);
            awlui::CellFigure(row, lengthR, g.length.c_str());
            awlui::CellText(row, whereX, lastX - whereX - 12.0f * s, TextRole::Body, g.where.c_str(), g.whereColour);
            const auto cast = [&](float x, uint32_t id, const std::string& text, float w) {
                if (!id) return;
                if (context.iconLoader) awlui::CellIcon(row, x, context.iconLoader->getSpellIcon(id), 18.0f * s);
                awlui::CellText(row, x + 24.0f * s, w - 36.0f * s, TextRole::Body, text.c_str());
            };
            cast(lastX, g.lastId, g.last, nextX - lastX);
            cast(nextX, g.nextId, g.next, onYouX - nextX);
            awlui::CellText(row, onYouX, width - 12.0f * s - onYouX, TextRole::Body, g.onYou.c_str(), T::TextSecondary);
            awlui::EndRow();
            awlui::PopId();
        }
    }
    awlui::PopSpacing();
}

}  // namespace benchmark_ui
