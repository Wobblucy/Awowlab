// The part of an open plan that is about the mouse on the map: picking people, moving them, and what is drawn for whoever
// is picked
#include "Planner/PlanView.h"
#include "Core/Plan/PlanCharacters.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Camera/Camera3D.h"
#include "Core/LocalizationManager.h"
#include "Input/MouseRaycaster.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"

#include <algorithm>
#include <cmath>
#include <numbers>

using awlui::MouseButton;
using fight_plan::Role;
using fight_plan::Shape;
using fight_plan::SheetJob;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kDragFrom = 4.0f;        // pixels the mouse moves before a click is a drag
constexpr float kOthersInPart = 0.28f;   // how strong everybody else is while one player's part is shown
constexpr float kOffFloor = 1.1f;        // yards, when the map is seen from the side
constexpr double kExplainAfter = 0.7;    // seconds over somebody who is picked already
constexpr double kHandleOut = 3.0, kLineHandleOut = 3.5;   // yards past the formation
constexpr double kSmallest = 0.5, kBiggest = 60;
constexpr ImVec4 kPick(0.95f, 0.96f, 0.98f, 1.0f);
constexpr ImVec4 kGhost(0.72f, 0.74f, 0.79f, 0.75f);

struct Plot {
    ImVec2 min, max;

    bool touches(const Plot& o) const { return min.x < o.max.x && max.x > o.min.x && min.y < o.max.y && max.y > o.min.y; }
};

float apart(ImVec2 a, ImVec2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

double yardsApart(fight_plan::Spot a, fight_plan::Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }

}  // namespace

std::optional<fight_plan::Spot> PlanView::floorUnder(Camera3D& camera, ImVec2 mouse) const {
    const ImVec2 display = awlui::DisplaySize();
    float view[16], projection[16];
    camera.getViewMatrix(view);
    camera.getProjectionMatrix(projection, display.x / display.y);
    MouseRaycaster ray;
    ray.updateMatrices(view, projection);
    ray.setViewport(display.x, display.y);
    const auto hit = ray.raycastToFloor(mouse.x, mouse.y, 0.0f);
    if (!hit) return std::nullopt;
    const Spot spot{plan_->middleY - hit->worldY, hit->worldX - plan_->middleX};
    if (!(std::abs(spot.east) < 500 && std::abs(spot.north) < 500)) return std::nullopt;   // the horizon
    return spot;
}

void PlanView::pick(Picked picked) {
    field_.clear();
    aim_ = Aim::None;
    desk_->picked = std::move(picked);
}

PlanView::Names PlanView::pickedIds() const {
    if (picked_.kind != Picked::Kind::People) return {};
    return fight_plan::membersOf(*plan_, picked_.who, t_);
}

std::optional<size_t> PlanView::pickedFrame() const {
    if (picked_.kind != Picked::Kind::People) return std::nullopt;
    return fight_plan::frameAt(*plan_, *sheet_, picked_.who, t_);
}

std::string PlanView::pickedTitle() const {
    return picked_.kind == Picked::Kind::People ? sheet_->titleOf(picked_.who) : std::string();
}

bool PlanView::standsStill(const std::string& id) const {
    const fight_plan::Enemy* enemy = fight_plan::enemyCalled(*plan_, id);
    if (!enemy || sheet_->doing(id, t_ + 1e-4)) return false;
    // Whoever has only just come is put where they come in; later on they walk, as everybody else does
    constexpr double kJustCame = 10;
    const double comes = fight_plan::secondsOf(*plan_, enemy->from);
    return t_ < 0.05 || (comes > 0 && t_ < comes + kJustCame);
}

// ---- What is where --------------------------------------------------------------------------------------------------

void PlanView::placeMarks(const Inputs& in) {
    const float s = awlui::Scale(), height = camera_.orthographicMode ? 0.0f : kOffFloor;
    marks_.clear();
    rings_ = fight_plan::ringsOf(*plan_, *sheet_);
    for (const size_t i : fight_plan::markersAt(*plan_, t_)) {
        const Seen seen = see(in.camera, plan_->markers[i].spot);
        if (seen.visible) marks_.push_back({Mark::Is::Marker, i, "marker " + std::to_string(i), seen.at, markerRadius(seen.perYard)});
    }
    for (size_t i = 0; i < plan_->enemies.size(); ++i) {
        const fight_plan::Enemy& enemy = plan_->enemies[i];
        if (!sheet_->isThere(enemy.id, t_)) continue;
        const Seen seen = see(in.camera, sheet_->whereIs(enemy.id, t_));
        if (seen.visible) marks_.push_back({Mark::Is::Enemy, i, enemy.id, seen.at, std::clamp(seen.perYard * (enemy.boss ? 2.6f : 1.6f), 14.0f * s, 48.0f * s)});
    }
    for (size_t j = 0; j < sheet_->jobs().size(); ++j) {
        const SheetJob& job = sheet_->jobs()[j];
        if (!job.people.empty() || !job.enemy.empty() || job.job->does == fight_plan::Does::Kick || !sheet_->jobOn(j, t_)) continue;
        const Seen seen = see(in.camera, sheet_->where(sheet_->placeOf(j, t_), t_));
        if (seen.visible) marks_.push_back({Mark::Is::OpenJob, j, job.job->id, seen.at, 13.0f * s});
    }
    placeSpots(in);
    std::vector<char> named(plan_->players.size()), example(plan_->players.size());
    for (const size_t p : sheet_->busy(t_)) named[p] = 1;
    for (size_t j = 0; j < sheet_->jobs().size(); ++j) {
        const SheetJob& job = sheet_->jobs()[j];
        if (job.job->whoever.empty() || !sheet_->jobOn(j, t_)) continue;
        for (const size_t p : job.people) named[p] = example[p] = 1;
    }
    for (size_t p = 0; p < plan_->players.size(); ++p) {
        const fight_plan::Player& player = plan_->players[p];
        const bool there = sheet_->isThere(player.id, t_);
        const Seen seen = see(in.camera, sheet_->whereIs(player.id, t_), there ? height : 0.0f);
        if (!seen.visible) continue;
        marks_.push_back({there ? Mark::Is::Player : Mark::Is::Dead, p, player.id, seen.at, there ? std::clamp(seen.perYard * kPlayerYards, 9.0f * s, 17.0f * s) : 9.0f * s,
                          named[p] != 0, example[p] != 0});
    }
    // Whoever stands further down is in front
    std::ranges::stable_sort(marks_, [](const Mark& a, const Mark& b) {
        const bool livesA = a.is == Mark::Is::Player, livesB = b.is == Mark::Is::Player;
        return livesA != livesB ? livesB : a.at.y < b.at.y;
    });
    // Whoever is picked lies on top, also to the mouse
    const Names ids = pickedIds();
    std::ranges::stable_partition(marks_, [&](const Mark& mark) { return mark.is != Mark::Is::Player || !std::ranges::contains(ids, mark.id); });
}

const PlanView::Mark* PlanView::markAt(ImVec2 mouse) const {
    const float s = awlui::Scale();
    const Mark* best = nullptr;
    float nearest = 1e9f;
    for (const Mark& mark : marks_) {
        // People and jobs before the boss they stand in, and all of them before a marker
        const float d = apart(mark.at, mouse) + (mark.is == Mark::Is::Enemy ? 30.0f * s : mark.is == Mark::Is::Marker ? 80.0f * s : 0.0f);
        if (apart(mark.at, mouse) > mark.radius + 6.0f * s || d > nearest) continue;
        nearest = d;
        best = &mark;
    }
    return best;
}

// ---- Drawing --------------------------------------------------------------------------------------------------------

void PlanView::drawLinks(const Inputs& in, ImDrawList* draw, std::optional<size_t> me) {
    // What lies half outside the picture is still drawn whole
    const ImVec2 display = canvas();
    const auto seen = [&](Spot spot) {
        const auto at = in.camera.worldToScreen(static_cast<float>(plan_->middleX + spot.north), static_cast<float>(plan_->middleY - spot.east), 0.0f, display.x, display.y);
        return at.inFront ? std::optional(ImVec2(at.x, at.y)) : std::nullopt;
    };
    const auto alpha = [&](const fight_plan::Ring& ring) {
        const bool mine = !me || std::ranges::any_of(ring.jobs, [&](size_t j) { return std::ranges::contains(sheet_->jobs()[j].people, *me); });
        return mine ? 1.0f : kOthersInPart;
    };
    drawMarkers(draw, *plan_, t_, seen, me ? kOthersInPart : 1.0f);
    drawAreas(draw, *plan_, *sheet_, t_, seen);
    drawCrowds(draw, *plan_, *sheet_, t_, seen);
    drawRings(draw, *plan_, *sheet_, rings_, t_, seen, alpha);
}

void PlanView::drawPeople(const Inputs& in) {
    const float s = awlui::Scale();
    ImDrawList* draw = canvas_ ? canvas_ : awlui::SceneDrawList();
    const std::optional<size_t> me = only();
    const Names ids = pickedIds();
    const auto isPicked = [&](const Mark& mark) { return std::ranges::contains(ids, mark.id) || (picked_.kind == Picked::Kind::People && std::ranges::contains(picked_.who, mark.id)); };

    // A place from a log that nobody has looked at yet has the timeline's sign for it
    const auto roughSign = [&](const Mark& mark, float out, float alpha) {
        if (canvas_) return;
        std::optional<size_t> frame;
        if (mark.is != Mark::Is::OpenJob && mark.is != Mark::Is::Spot) frame = sheet_->doing(mark.id, t_ + 1e-4);
        else if (const auto its = fight_plan::frameAt(*plan_, *sheet_, {mark.id}, t_)) frame = its;
        if (!frame || !plan_->moves[*frame].rough) return;
        ImVec4 colour = kPick;
        colour.w = alpha;
        drawRoughSign(draw, ImVec2(mark.at.x + out * 0.75f, mark.at.y - out * 0.75f), 4.5f * s, colour);
    };

    drawLinks(in, draw, me);
    if (!canvas_) drawWhereTheyWere(in, draw);
    std::vector<Plot> taken;
    for (const Mark& mark : marks_) {
        if (mark.is == Mark::Is::Marker) continue;       // under everything else
        const float r = mark.radius;
        const auto keep = [&](float half) { taken.push_back({ImVec2(mark.at.x - half, mark.at.y - half), ImVec2(mark.at.x + half, mark.at.y + half)}); };
        const float alpha = me && (mark.is == Mark::Is::OpenJob || mark.is == Mark::Is::Enemy || *me != mark.index) ? kOthersInPart : 1.0f;
        if (mark.is == Mark::Is::Enemy) {
            // Some models are small, or dark on a dark floor
            draw->AddCircle(mark.at, r, faded(T::Danger, 0.8f * alpha), 0, 2.0f * s);
            if (isPicked(mark)) draw->AddCircle(mark.at, r + 3.0f * s, awlui::ToU32(kPick), 0, 2.0f * s);
            // Its model comes after when it is dropped
            if (isPicked(mark) && press_.on == Press::On::People && press_.moved) {
                drawMapText(draw, mark.at, plan_->enemies[mark.index].name.c_str(), T::TextPrimary);
            }
            roughSign(mark, r, alpha);
            keep(r);
            continue;
        }
        if (mark.is == Mark::Is::OpenJob) {
            const SheetJob& job = sheet_->jobs()[mark.index];
            drawOpenSpot(draw, mark.at, r, job.number > 0 ? std::to_string(job.number).c_str() : "?", alpha);
            if (isPicked(mark)) draw->AddCircle(mark.at, r + 4.0f * s, awlui::ToU32(kPick), 0, 2.0f * s);
            roughSign(mark, r + 2.0f * s, alpha);
            keep(r);
            continue;
        }
        if (mark.is == Mark::Is::Spot) {
            const SheetJob& job = sheet_->jobs()[mark.index];
            drawOpenSpot(draw, mark.at, r, job.number > 0 ? std::to_string(job.number).c_str() : "");
            if (mark.named) {
                const std::string title = sheet_->kindTitle(mark.index);
                const ImVec2 at(mark.at.x, mark.at.y + r + 11.0f * s), half(mapTextWidth(title.c_str()) * 0.5f, 7.0f * s);
                drawMapText(draw, at, title.c_str(), T::Accent);
                taken.push_back({ImVec2(at.x - half.x, at.y - half.y), ImVec2(at.x + half.x, at.y + half.y)});
            }
            if (isPicked(mark)) draw->AddCircle(mark.at, r + 4.0f * s, awlui::ToU32(kPick), 0, 2.0f * s);
            keep(r);
            continue;
        }
        if (mark.is == Mark::Is::Dead) {
            ImVec4 gone = T::DeltaWorse;
            gone.w = me && *me != mark.index ? 0.2f : 0.55f;
            const ImU32 colour = awlui::ToU32(gone);
            const float x = 4.0f * s;
            draw->AddCircle(mark.at, r, colour, 0, 2.0f * s);
            draw->AddLine(ImVec2(mark.at.x - x, mark.at.y - x), ImVec2(mark.at.x + x, mark.at.y + x), colour, 2.0f * s);
            draw->AddLine(ImVec2(mark.at.x + x, mark.at.y - x), ImVec2(mark.at.x - x, mark.at.y + x), colour, 2.0f * s);
            continue;
        }
        if (!camera_.orthographicMode) {
            const Seen foot = see(in.camera, sheet_->whereIs(mark.id, t_));
            if (foot.visible) draw->AddEllipseFilled(foot.at, ImVec2(r * 0.9f, r * 0.45f), IM_COL32(0, 0, 0, static_cast<int>(115 * alpha)));
        }
        drawPlayer(draw, mark.at, r, plan_->players[mark.index].spec, alpha);
        if (isPicked(mark)) draw->AddCircle(mark.at, r + 2.5f * s, awlui::ToU32(kPick), 0, 2.0f * s);
        if (mark.example && !me) drawDashedRing(draw, mark.at, r + (isPicked(mark) ? 7.0f : 4.0f) * s, T::Accent, 2.0f * s);
        roughSign(mark, r + 3.0f * s, alpha);
        keep(11.0f * s);
    }

    // Names where there is room: under, above, then beside. Those who matter most get one in any case
    if (shows() == NamesShown::None) return;
    const float half = 7.0f * s;
    for (const bool rest : {false, true})
    for (const Mark& mark : marks_) {
        const bool boss = mark.is == Mark::Is::Enemy && plan_->enemies[mark.index].boss && !(isPicked(mark) && press_.on == Press::On::People && press_.moved);
        if (mark.is != Mark::Is::Player && !boss) continue;
        const fight_plan::Player* player = boss ? nullptr : &plan_->players[mark.index];
        const bool tank = boss || fight_plan::roleOf(player->spec) == Role::Tank;
        const bool alone = isPicked(mark) && ids.size() == 1;
        // Everybody else after them, where there is room left. A video of the whole raid would be all names.
        const bool matters = boss || (me ? *me == mark.index : mark.named || tank || alone);
        if (matters == rest || (rest && (me || canvas_))) continue;
        const std::string says = boss ? plan_->enemies[mark.index].name : mark.example && !me ? LF("planner.eg_fmt", player->name.c_str()) : player->name;
        const float width = mapTextWidth(says.c_str());
        const ImVec2 at = mark.at;
        const float down = mark.radius + 11.0f * s, aside = mark.radius + 7.0f * s + width * 0.5f;
        std::vector<ImVec2> tries = {ImVec2(at.x, at.y + down), ImVec2(at.x, at.y - down)};
        if (tank || mark.example || me || alone) {
            for (const ImVec2 q : {ImVec2(at.x + aside, at.y), ImVec2(at.x - aside, at.y), ImVec2(at.x, at.y + down + 15.0f * s), ImVec2(at.x, at.y - down - 15.0f * s)}) tries.push_back(q);
        }
        const auto plotOf = [&](ImVec2 q) { return Plot{ImVec2(q.x - width * 0.5f, q.y - half), ImVec2(q.x + width * 0.5f, q.y + half)}; };
        const auto free = std::ranges::find_if(tries, [&](ImVec2 q) { return std::ranges::none_of(taken, [&](const Plot& b) { return b.touches(plotOf(q)); }); });
        if (free == tries.end() && !me && !alone) continue;
        const ImVec2 place = free == tries.end() ? tries.front() : *free;
        taken.push_back(plotOf(place));
        ImVec4 colour = boss ? T::TextPrimary : nameColour(player->spec);
        if (rest) colour.w *= 0.9f;
        drawMapText(draw, place, says.c_str(), colour);
    }
}

std::optional<PlanView::Seen> PlanView::sizeHandle(Camera3D& camera) const {
    const auto frame = pickedFrame();
    if (!frame) return std::nullopt;
    const fight_plan::Move& move = plan_->moves[*frame];
    if (!move.places.empty() || move.thrown > 0 || sheet_->frame(*frame).people.size() < 2) return std::nullopt;
    const Spot middle = sheet_->where(move.to, t_);
    const double turn = move.shape == Shape::Line || move.shape == Shape::Ring ? move.turn * std::numbers::pi / 180 : std::numbers::pi / 2;
    const double out = move.shape == Shape::Line ? move.size / 2 + kLineHandleOut : move.size + kHandleOut;
    const Seen seen = see(camera, {middle.east + out * std::sin(turn), middle.north + out * std::cos(turn)});
    return seen.visible ? std::optional(seen) : std::nullopt;
}

PlanView::Spot PlanView::pickedMiddle() const {
    if (const Names jobs = fight_plan::assignment(*plan_, picked_.who); !jobs.empty()) return fight_plan::middleOf(*plan_, *sheet_, jobs);
    const auto frame = pickedFrame();
    return frame ? sheet_->where(plan_->moves[*frame].to, t_) : Spot{};
}

std::optional<PlanView::Seen> PlanView::spinHandle(Camera3D& camera) const {
    if (picked_.kind != Picked::Kind::People) return std::nullopt;
    const Names ids = pickedIds();
    const bool several = picked_.who.size() > 1 && !fight_plan::assignment(*plan_, picked_.who).empty();
    const auto frame = pickedFrame();
    if (!several && (!frame || ids.size() < 2 || plan_->moves[*frame].places.empty() || plan_->moves[*frame].thrown > 0)) return std::nullopt;
    const Spot middle = pickedMiddle();
    double out = 0;
    for (const std::string& id : ids) out = (std::max)(out, yardsApart(middle, sheet_->whereIs(id, t_)));
    const double turn = press_.on == Press::On::Spin ? press_.turn * std::numbers::pi / 180 : 0;
    out = std::clamp(out, 3.0, 40.0) + kHandleOut;
    const Seen seen = see(camera, {middle.east + out * std::sin(turn), middle.north + out * std::cos(turn)});
    return seen.visible ? std::optional(seen) : std::nullopt;
}

// Where whoever is picked comes from and goes to, and the handles
void PlanView::drawPicked(const Inputs& in) {
    const float s = awlui::Scale();
    ImDrawList* draw = awlui::SceneDrawList();
    if (picked_.kind == Picked::Kind::Cast) {
        const fight_plan::Cast* cast = fight_plan::castCalled(*plan_, picked_.who.front());
        if (!cast) return;
        const Seen from = see(in.camera, sheet_->whereIs(cast->by, t_));
        for (const fight_plan::Place& target : cast->targets) {
            const Seen to = see(in.camera, sheet_->aimedAt(target, t_).at);
            if (!to.visible) continue;
            if (from.visible) drawWay(draw, from.at, to.at, T::Accent);
            if (!target.unit.empty()) continue;
            const float r = 11.0f * s;
            draw->AddCircleFilled(to.at, r, faded(T::Surface0, 0.7f));
            draw->AddCircle(to.at, r, awlui::ToU32(T::Accent), 0, 2.0f * s);
            draw->AddLine(ImVec2(to.at.x - r - 4.0f * s, to.at.y), ImVec2(to.at.x + r + 4.0f * s, to.at.y), awlui::ToU32(T::Accent), 1.5f * s);
            draw->AddLine(ImVec2(to.at.x, to.at.y - r - 4.0f * s), ImVec2(to.at.x, to.at.y + r + 4.0f * s), awlui::ToU32(T::Accent), 1.5f * s);
        }
        return;
    }
    if (picked_.kind == Picked::Kind::Marker) {
        const auto mark = std::ranges::find_if(marks_, [&](const Mark& m) { return m.is == Mark::Is::Marker && m.index == picked_.markerIndex(); });
        if (mark != marks_.end()) draw->AddCircle(mark->at, mark->radius + 3.0f * s, awlui::ToU32(kPick), 0, 2.0f * s);
        return;
    }
    if (picked_.kind != Picked::Kind::People) return;
    const Names ids = pickedIds();
    const auto middleOf = [&](const Names& who, double t) {
        Spot middle;
        for (const std::string& id : who) {
            const Spot at = sheet_->whereIs(id, t);
            middle.east += at.east / static_cast<double>(who.size());
            middle.north += at.north / static_cast<double>(who.size());
        }
        return middle;
    };
    const auto frame = pickedFrame();
    const fight_plan::Job* job = fight_plan::onlyJob(*plan_, picked_.who);
    if (frame && plan_->moves[*frame].thrown > 0) {
        // Each one's own way, from where the knock finds them to where they land
        const fight_plan::SheetFrame& hit = sheet_->frame(*frame);
        const double lands = hit.until.value_or(hit.at + fight_plan::kFlies);
        const Seen from = see(in.camera, sheet_->where(plan_->moves[*frame].to, hit.at));
        if (from.visible) drawDashedRing(draw, from.at, 12.0f * s, T::Accent, 2.0f * s);
        for (const std::string& id : ids) {
            const Seen a = see(in.camera, sheet_->whereIs(id, (std::max)(0.0, hit.at - 0.05))), b = see(in.camera, sheet_->whereIs(id, (std::min)(plan_->seconds, lands)));
            if (a.visible && b.visible) drawWay(draw, a.at, b.at, T::Accent);
        }
        return;
    }
    if (frame && !ids.empty()) {
        const fight_plan::Move& move = plan_->moves[*frame];
        const fight_plan::SheetFrame& walked = sheet_->frame(*frame);
        const Spot to = sheet_->where(move.to, t_), from = middleOf(ids, (std::max)(0.0, walked.walk.leaves - 0.05));
        if (walked.at > 0.05 && yardsApart(from, to) > 1.5 && fight_plan::roomAt(*plan_, walked.walk.leaves) == fight_plan::roomAt(*plan_, walked.at)) {
            const Seen a = see(in.camera, from), b = see(in.camera, to);
            if (a.visible && b.visible) {
                drawWay(draw, a.at, b.at, T::Accent);
                draw->AddCircle(a.at, 6.0f * s, awlui::ToU32(kGhost), 0, 1.5f * s);
                drawMapText(draw, ImVec2(a.at.x, a.at.y + 16.0f * s), LF("planner.sets_off_fmt", clockOf(walked.walk.leaves).c_str()).c_str(), kGhost);
            }
        }
        if (walked.until && move.back) {
            const Spot back = middleOf(ids, (std::min)(plan_->seconds, *walked.until + 5));
            const Seen a = see(in.camera, to), b = see(in.camera, back);
            if (yardsApart(to, back) > 1.5 && a.visible && b.visible) {
                drawWay(draw, a.at, b.at, kGhost);
                drawMapText(draw, ImVec2(b.at.x, b.at.y - 14.0f * s), LF("planner.back_from_fmt", clockOf(*walked.until).c_str()).c_str(), kGhost);
            }
        }
        // Where the plan wants whoever can't be there
        for (size_t k = 0; k < ids.size(); ++k) {
            const Spot place = fight_plan::placeIn(move, k, ids.size()), wanted{to.east + place.east, to.north + place.north};
            if (t_ < walked.at - 0.05 && !(press_.on == Press::On::People && press_.moved)) break;
            if (yardsApart(wanted, sheet_->whereIs(ids[k], t_)) < 0.7) continue;
            if (const Seen seen = see(in.camera, wanted); seen.visible) draw->AddCircle(seen.at, std::clamp(seen.perYard * kPlayerYards, 9.0f * s, 17.0f * s), awlui::ToU32(T::Accent), 0, 1.5f * s);
        }
    }
    // Where they go next
    const fight_plan::SheetFrame* next = nullptr;
    for (const fight_plan::SheetRow& row : sheet_->rows()) {
        for (const fight_plan::SheetFrame& f : row.frames) {
            if (f.at <= t_ + 0.05 || (frame && f.move == *frame) || !fight_plan::sameNames(plan_->moves[f.move].who, picked_.who)) continue;
            if (!next || f.at < next->at) next = &f;
        }
    }
    if (next && fight_plan::roomAt(*plan_, next->at) == fight_plan::roomAt(*plan_, t_)) {
        const Spot here = frame ? sheet_->where(plan_->moves[*frame].to, t_) : !ids.empty() ? middleOf(ids, t_) : job ? sheet_->where(sheet_->placeOf(job - plan_->jobs.data(), t_), t_) : Spot{};
        const Spot there = sheet_->where(plan_->moves[next->move].to, next->at);
        const Seen a = see(in.camera, here), b = see(in.camera, there);
        if (yardsApart(here, there) > 1.5 && a.visible && b.visible) {
            drawDashedLine(draw, a.at, b.at, ImVec4(kGhost.x, kGhost.y, kGhost.z, 0.45f), 1.5f * s);
            drawDashedRing(draw, b.at, 9.0f * s, kGhost, 1.5f * s);
            drawMapText(draw, ImVec2(b.at.x, b.at.y + 18.0f * s), LF("planner.next_at_fmt", clockOf(next->at).c_str()).c_str(), kGhost);
        }
    }
    if (const auto handle = spinHandle(in.camera)) {
        const bool on = press_.on == Press::On::Spin || (press_.on == Press::On::Nothing && !awlui::MouseOnUi() && apart(awlui::MousePos(), handle->at) < 12.0f * s);
        const Seen middle = see(in.camera, pickedMiddle());
        const float r = (on ? 10.0f : 8.5f) * s;
        if (middle.visible) drawDashedLine(draw, middle.at, handle->at, ImVec4(kGhost.x, kGhost.y, kGhost.z, 0.6f), 1.5f * s);
        draw->AddCircleFilled(handle->at, r + 1.5f * s, awlui::ToU32(T::Surface0));
        draw->AddCircleFilled(handle->at, r, awlui::ToU32(T::Accent));
        awlui::icons::Redo(draw, ImVec2(handle->at.x - r * 0.7f, handle->at.y - r * 0.7f), r * 1.4f, awlui::ToU32(T::Surface0));
        if (press_.on == Press::On::Spin) drawMapText(draw, ImVec2(handle->at.x, handle->at.y - 20.0f * s), LF("planner.degrees_fmt", static_cast<int>(std::lround(press_.turn))).c_str(), T::TextPrimary);
    }
    if (const auto handle = sizeHandle(in.camera)) {
        const bool on = press_.on == Press::On::Size || (press_.on == Press::On::Nothing && !awlui::MouseOnUi() && apart(awlui::MousePos(), handle->at) < 11.0f * s);
        const float r = (on ? 7.5f : 6.0f) * s;
        draw->AddCircleFilled(handle->at, r + 1.5f * s, awlui::ToU32(T::Surface0));
        draw->AddCircleFilled(handle->at, r, awlui::ToU32(T::Accent));
    }
}

void PlanView::drawUnderMouse(const Inputs& in) {
    const float s = awlui::Scale();
    ImDrawList* draw = awlui::SceneDrawList();
    const ImVec2 mouse = awlui::MousePos();
    if (press_.on == Press::On::Box && press_.moved) {
        const ImVec2 min((std::min)(press_.from.x, mouse.x), (std::min)(press_.from.y, mouse.y)), max((std::max)(press_.from.x, mouse.x), (std::max)(press_.from.y, mouse.y));
        draw->AddRectFilled(min, max, faded(kPick, 0.08f));
        draw->AddRect(min, max, faded(kPick, 0.8f), 0, 0, 1.5f * s);
        return;
    }
    if (press_.on == Press::On::People && press_.moved) {
        // What letting go would do
        const auto frame = pickedFrame();
        std::string says;
        if (!frame) {
            says = LF("planner.stands_fmt", pickedTitle().c_str());
        } else {
            const fight_plan::SheetFrame& walked = sheet_->frame(*frame);
            const bool fresh = *frame >= desk_->before().plan.moves.size();
            says = LF(fresh ? "planner.new_frame_fmt" : "planner.key_frame_at_fmt", clockOf(walked.at).c_str());
            if (walked.walk.late) says += ". " + LF("planner.too_far_fmt", clockOf(walked.walk.there).c_str());
            else if (walked.at > 0.05) says += ", " + LF(walked.people.size() > 1 ? "planner.first_leaves_fmt" : "planner.leaves_fmt", clockOf(walked.walk.leaves).c_str());
        }
        // Over everybody who is moved
        const Names ids = pickedIds();
        float top = mouse.y;
        for (const Mark& mark : marks_) {
            if (std::ranges::contains(ids, mark.id)) top = (std::min)(top, mark.at.y - mark.radius);
        }
        drawPlate(draw, ImVec2(mouse.x, (std::max)(seenTop_ + 20.0f * s, top - 26.0f * s)), says.c_str(), frame && sheet_->frame(*frame).walk.late ? T::Danger : T::TextPrimary);
        return;
    }
    if (press_.on != Press::On::Nothing || awlui::MouseOnUi()) return;
    const Mark* mark = markAt(mouse);
    if (!mark) {
        const auto floor = floorUnder(in.camera, mouse);
        readBook(in);
        const fight_plan::SheetCast* cast = floor && aim_ == Aim::None && !in.playback.isPlaying() ? castAt(*floor) : nullptr;
        if (cast) castTip(in, *cast);
        toldCast_ = cast != nullptr;
        return;
    }
    draw->AddCircle(mark->at, mark->radius + 3.0f * s, faded(kPick, 0.55f), 0, 1.5f * s);
    std::string says;
    switch (mark->is) {
        case Mark::Is::Player:
        case Mark::Is::Dead: says = plan_->players[mark->index].name; break;
        case Mark::Is::Enemy: says = plan_->enemies[mark->index].name; break;
        case Mark::Is::Marker: says = markerName(plan_->markers[mark->index].is); break;
        case Mark::Is::Spot: says = sheet_->titleOf({mark->id}) + "\n" + L("planner.drag_spot"); break;
        case Mark::Is::OpenJob: says = sheet_->titleOf({mark->id}) + ", " + L("planner.nobody_yet"); break;
    }
    if (mark->is == Mark::Is::Player && aim_ == Aim::None) {
        const Names alone = fight_plan::justThis(*plan_, *sheet_, mark->id, t_);
        if (alone != Names{mark->id}) says += "\n" + sheet_->titleOf(alone);
        if (awlui::Now() - hoveredSince_ > kExplainAfter) {
            const bool picked = std::ranges::contains(pickedIds(), mark->id);
            const Names around = fight_plan::groupAround(*plan_, *sheet_, mark->id, t_);
            const std::string group = LF("planner.moves_with_fmt", sheet_->titleOf(around).c_str(), static_cast<int>(fight_plan::membersOf(*plan_, around, t_).size()));
            if (picked && picked_.who != alone) says += "\n" + LF("planner.click_again_fmt", plan_->players[mark->index].name.c_str());
            else if (around != alone) says += "\n" + LF(picked ? "planner.click_all_fmt" : "planner.click_twice_fmt", group.c_str());
        }
    }
    if (const auto frame = mark->is == Mark::Is::Player || mark->is == Mark::Is::Enemy ? sheet_->doing(mark->id, t_ + 1e-4) : std::nullopt; frame && plan_->moves[*frame].rough) {
        says += "\n" + std::string(L("planner.rough"));
    }
    awlui::ShowTooltip(says.c_str());
}

// ---- The mouse ------------------------------------------------------------------------------------------------------

// Works out the plan as it would be if the mouse were let go here. A long fight takes a while, so not for every picture
void PlanView::tryDrag(const Inputs& in, bool last) {
    const double now = awlui::Now();
    if (!last && now - tried_ < tryTook_ * 2) return;
    const auto floor = floorUnder(in.camera, awlui::MousePos());
    if (!floor) return;
    const Spot by{floor->east - press_.spot.east, floor->north - press_.spot.north};
    const fight_plan::PlanSheet& before = *desk_->before().sheet;
    const Picked who = desk_->picked;
    if (press_.on == Press::On::People) {
        const bool stands = who.who.size() == 1 && standsStill(who.who.front());
        desk_->attempt([&](fight_plan::FightPlan& plan) {
            if (stands && !fight_plan::frameAt(desk_->before().plan, before, who.who, press_.t)) {
                const Spot at = before.whereIs(who.who.front(), press_.t);
                fight_plan::standAt(plan, who.who.front(), {at.east + by.east, at.north + by.north});
            } else if (who.who.size() > 1 && !fight_plan::assignment(plan, who.who).empty()) {
                fight_plan::moveAssignment(plan, before, who.who, by, 0);
            } else {
                fight_plan::moveBy(plan.moves[fight_plan::frameFor(plan, before, who.who, press_.t)], by);
            }
        });
    } else if (press_.on == Press::On::Marker) {
        const Spot was = desk_->before().plan.markers[who.markerIndex()].spot;
        desk_->attempt([&](fight_plan::FightPlan& plan) { plan.markers[who.markerIndex()].spot = {fight_plan::tenth(was.east + by.east), fight_plan::tenth(was.north + by.north)}; });
    } else if (press_.on == Press::On::Target) {
        desk_->attempt([&](fight_plan::FightPlan& plan) { fight_plan::aimAtFloor(plan, who.who.front(), *floor); });
    } else if (press_.on == Press::On::Spin) {
        const fight_plan::FightPlan& was = desk_->before().plan;
        const Names jobs = fight_plan::assignment(was, who.who);
        const auto frame = fight_plan::frameAt(was, before, who.who, press_.t);
        if (jobs.empty() && !frame) return;
        const Spot middle = jobs.empty() ? before.where(was.moves[*frame].to, press_.t) : fight_plan::middleOf(was, before, jobs);
        const double turn = std::round(std::atan2(floor->east - middle.east, floor->north - middle.north) * 180 / std::numbers::pi / 5) * 5;
        press_.turn = turn;
        desk_->attempt([&](fight_plan::FightPlan& plan) {
            if (jobs.empty()) fight_plan::turnBy(plan.moves[*frame], before.frame(*frame).people.size(), turn);
            else fight_plan::moveAssignment(plan, before, jobs, {}, turn);
        });
    } else if (press_.on == Press::On::Size) {
        const auto frame = fight_plan::frameAt(desk_->before().plan, before, who.who, press_.t);
        if (!frame) return;
        const Spot middle = before.where(desk_->before().plan.moves[*frame].to, press_.t);
        const double east = floor->east - middle.east, north = floor->north - middle.north, reach = std::hypot(east, north);
        desk_->attempt([&](fight_plan::FightPlan& plan) {
            fight_plan::Move& move = plan.moves[*frame];
            const bool line = move.shape == Shape::Line;
            const double size = line ? (reach - kLineHandleOut) * 2 : reach - kHandleOut;
            move.size = std::clamp(std::round(size * 2) / 2, kSmallest, kBiggest);
            if (!line && move.shape != Shape::Ring) return;
            const double turn = std::round(std::atan2(east, north) * 180 / std::numbers::pi / 5) * 5;
            move.turn = turn < 0 ? turn + 360 : turn;
        });
    }
    tried_ = now;
    tryTook_ = awlui::Now() - now;
}

void PlanView::usePointer(const Inputs& in) {
    const float s = awlui::Scale();
    const ImVec2 mouse = awlui::MousePos();
    const bool onMap = !awlui::MouseOnUi();
    const Mark* under = onMap ? markAt(mouse) : nullptr;
    if (const std::string id = under ? under->id : std::string(); id != hovered_) {
        hovered_ = id;
        hoveredSince_ = awlui::Now();
    }

    if (press_.on == Press::On::Nothing && onMap && awlui::MouseClicked(MouseButton::Left)) {
        press_ = {};
        press_.from = mouse;
        press_.t = t_;
        if (aim_ != Aim::None) {
            press_.on = Press::On::Aim;
            return;
        }
        press_.on = Press::On::Floor;
        if (const auto floor = floorUnder(in.camera, mouse)) press_.spot = *floor;
        const auto handle = sizeHandle(in.camera);
        const fight_plan::Cast* cast = picked_.kind == Picked::Kind::Cast ? fight_plan::castCalled(*plan_, picked_.who.front()) : nullptr;
        const bool onTarget = cast && std::ranges::any_of(cast->targets, [&](const fight_plan::Place& target) {
            return target.unit.empty() && apart(see(in.camera, target.spot).at, mouse) < 14.0f * s;
        });
        const auto spin = spinHandle(in.camera);
        if (spin && apart(spin->at, mouse) < 12.0f * s) {
            press_.on = Press::On::Spin;
        } else if (handle && apart(handle->at, mouse) < 11.0f * s) {
            press_.on = Press::On::Size;
        } else if (onTarget) {
            press_.on = Press::On::Target;
        } else if (awlui::ShiftHeld() && !(under && under->is == Mark::Is::Enemy)) {
            // A box around some, or with a click one more or one less
            press_.on = Press::On::Box;
            if (under && under->is == Mark::Is::Player) press_.id = under->id;
        } else if (under && under->is == Mark::Is::Dead) {
            pick(Picked::death(under->id));
            press_.on = Press::On::Nothing;
        } else if (under && under->is == Mark::Is::Marker) {
            pick(Picked::marker(under->index));
            press_.on = Press::On::Marker;
        } else if (under && under->is == Mark::Is::Spot) {
            // Where they go, and so when they are there
            const auto move = std::ranges::find(plan_->moves, Names{under->id}, &fight_plan::Move::who);
            press_.on = Press::On::People;
            press_.id = under->id;
            press_.t = sheet_->frame(static_cast<size_t>(move - plan_->moves.begin())).at;
            in.playback.pause();
            goToSoon(press_.t);
            pick(Picked::people({under->id}));
        } else if (under) {
            press_.id = under->id;
            const Names ids = pickedIds();
            press_.wasPicked = picked_.kind == Picked::Kind::People && (std::ranges::contains(ids, under->id) || std::ranges::contains(picked_.who, under->id));
            press_.on = Press::On::People;
            if (!press_.wasPicked) pick(Picked::people(fight_plan::justThis(*plan_, *sheet_, under->id, t_)));
        }
        return;
    }
    if (press_.on == Press::On::Nothing || press_.on == Press::On::Turn || press_.on == Press::On::Pan) return;

    if (awlui::KeyPressed(ImGuiKey_Escape)) {
        desk_->cancel();
        press_ = {};
        return;
    }
    const bool held = awlui::MouseDown(MouseButton::Left);
    // Nothing of the plan is held: the floor, to move the map, or a box
    const bool map = press_.on == Press::On::Floor || press_.on == Press::On::Aim, onPlan = !map && press_.on != Press::On::Box;
    if (!press_.moved && apart(mouse, press_.from) > kDragFrom * s) {
        press_.moved = true;
        if (onPlan) {
            in.playback.pause();
            desk_->begin(press_.on == Press::On::People ? Did::Move : press_.on == Press::On::Size || press_.on == Press::On::Spin ? Did::Shape : press_.on == Press::On::Marker ? Did::Marker : Did::Aim, press_.t);
        }
    }
    if (press_.moved && onPlan) tryDrag(in, !held);
    if (press_.moved && map && held) dragMap(in.camera);
    if (held) return;

    if (press_.on == Press::On::Aim) {
        if (!press_.moved) clickFor(in);
    } else if (press_.on == Press::On::Floor) {
        if (!press_.moved) pick({});
    } else if (press_.on == Press::On::Box) {
        if (!press_.moved) {
            if (!press_.id.empty()) {
                Names some = pickedIds();
                if (std::erase(some, press_.id) == 0) some.push_back(press_.id);
                std::erase_if(some, [&](const std::string& id) { return !fight_plan::playerCalled(*plan_, id); });
                pick(some.empty() ? Picked{} : Picked::people(fight_plan::asGroup(*plan_, some, t_)));
            }
        } else {
            const ImVec2 min((std::min)(press_.from.x, mouse.x), (std::min)(press_.from.y, mouse.y)), max((std::max)(press_.from.x, mouse.x), (std::max)(press_.from.y, mouse.y));
            Names some = pickedIds();
            std::erase_if(some, [&](const std::string& id) { return !fight_plan::playerCalled(*plan_, id); });
            for (const fight_plan::Player& player : plan_->players) {
                const auto mark = std::ranges::find(marks_, player.id, &Mark::id);
                if (mark == marks_.end() || mark->is != Mark::Is::Player || std::ranges::contains(some, player.id)) continue;
                if (mark->at.x >= min.x && mark->at.x <= max.x && mark->at.y >= min.y && mark->at.y <= max.y) some.push_back(player.id);
            }
            pick(some.empty() ? Picked{} : Picked::people(fight_plan::asGroup(*plan_, some, t_)));
        }
    } else if (press_.moved) {
        desk_->finish();
        // The first key frame of a job is when the cast needs it, which may be another time than now
        const auto& made = *desk_->now();
        const fight_plan::Job* job = desk_->picked.kind == Picked::Kind::People ? fight_plan::onlyJob(made.plan, desk_->picked.who) : nullptr;
        if (job && !fight_plan::frameAt(made.plan, *made.sheet, desk_->picked.who, t_)) goToSoon(fight_plan::secondsOf(made.plan, fight_plan::dueFor(made.plan, *job)));
        if (std::string why = desk_->takeRefusal(); !why.empty()) say(LF("planner.refused_fmt", why.c_str()));
    } else if (press_.on == Press::On::People && press_.wasPicked) {
        // Clicked again: whoever is around them, and then them alone again
        const Names alone = fight_plan::justThis(*plan_, *sheet_, press_.id, t_);
        pick(Picked::people(picked_.who == alone ? fight_plan::groupAround(*plan_, *sheet_, press_.id, t_) : alone));
    }
    press_ = {};
}

// ---- Clicking for something else ------------------------------------------------------------------------------------

void PlanView::clickFor(const Inputs& in) {
    const Mark* under = markAt(awlui::MousePos());
    const bool person = under && (under->is == Mark::Is::Player || under->is == Mark::Is::Dead);
    const auto floor = floorUnder(in.camera, awlui::MousePos());
    if (aim_ == Aim::Job) {
        if (!person) return;
        const std::string who = under->id;
        change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::giveJob(plan, aimAt_, {who}); });
        aim_ = Aim::None;
        return;
    }
    if (aim_ == Aim::Place) {
        if (floor) placeAt(*floor);
        return;
    }
    // The floor is meant even where somebody stands
    if (floor) {
        if (aim_ == Aim::NewMarker) {
            size_t made = 0;
            const auto is = static_cast<fight_plan::WorldMarker::Is>(std::stoul(aimAt_));
            if (change(Did::Marker, [&](fight_plan::FightPlan& plan) { made = fight_plan::putMarker(plan, is, *floor, t_); })) pick(Picked::marker(made));
        }
        else if (aim_ == Aim::Marker) {
            size_t made = 0;
            if (change(Did::Marker, [&](fight_plan::FightPlan& plan) { made = fight_plan::moveMarkerFrom(plan, std::stoul(aimAt_), *floor, t_); })) pick(Picked::marker(made));
        }
        else if (aim_ == Aim::OneMore) change(Did::Aim, [&](fight_plan::FightPlan& plan) { fight_plan::aimAtFloorToo(plan, aimAt_, *floor); });
        else if (aim_ == Aim::Target) change(Did::Aim, [&](fight_plan::FightPlan& plan) { fight_plan::aimAtFloor(plan, aimAt_, *floor); });
        else if (aim_ == Aim::Drift) change(Did::Aim, [&](fight_plan::FightPlan& plan) { std::ranges::find(plan.casts, aimAt_, &fight_plan::Cast::id)->drifts = Spot{fight_plan::tenth(floor->east), fight_plan::tenth(floor->north)}; });
        else change(Did::Caster, [&](fight_plan::FightPlan& plan) { fight_plan::castByCopy(plan, aimAt_, *floor); });
    }
    aim_ = Aim::None;
}

void PlanView::drawAim(float top) {
    if (aim_ == Aim::None) return;
    const bool there = aim_ == Aim::Place ? !fight_plan::membersOf(*plan_, placing_.who, t_).empty() || fight_plan::jobCalled(*plan_, placing_.who.front()) : aim_ == Aim::NewMarker || (aim_ == Aim::Marker ? std::stoul(aimAt_) < plan_->markers.size() : aim_ == Aim::Job ? fight_plan::jobCalled(*plan_, aimAt_) != nullptr : fight_plan::castCalled(*plan_, aimAt_) != nullptr);
    if (!there) {
        aim_ = Aim::None;
        return;
    }
    const float s = awlui::Scale();
    const std::string places = aim_ == Aim::Place ? LF("planner.click_place_fmt", sheet_->titleOf(placing_.who).c_str()) : std::string();
    const char* says = aim_ == Aim::Place ? places.c_str() : L(aim_ == Aim::NewMarker ? "planner.click_new_marker" : aim_ == Aim::Marker ? "planner.click_marker" : aim_ == Aim::Job ? "planner.click_who" : aim_ == Aim::Copy ? "planner.click_copy" : aim_ == Aim::Drift ? "planner.click_drift" : "planner.click_target");
    const float width = awlui::TextWidth(awlui::TextRole::Body, says), button = T::ControlHeight * s;
    const float middle = awlui::DisplaySize().x * 0.5f;
    const ImVec2 min(middle - width * 0.5f - 26.0f * s, top + 14.0f * s), max(middle + width * 0.5f + 26.0f * s, top + 58.0f * s);
    awlui::BeginSceneBox("##PlanAim", min, max);
    awlui::TextAt(ImVec2(min.x + 14.0f * s, (min.y + max.y - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f), awlui::TextRole::Body, says);
    awlui::MoveTo(ImVec2(max.x - button - 6.0f * s, (min.y + max.y - button) * 0.5f));
    if (awlui::IconButton("##stop", awlui::icons::Close, L("planner.stop_tip"), false)) aim_ = Aim::None;
    awlui::EndSceneBox();
}

// ---- The menu on the map --------------------------------------------------------------------------------------------

void PlanView::drawMapTools(const Inputs& in, float top, float beside) {
    const float s = awlui::Scale(), cell = 32.0f * s, gap = 6.0f * s, width = cell + 2 * gap;
    const bool signs = !only();              // one player's part is only looked at
    const ImVec2 min(beside + 12.0f * s, top + 14.0f * s), max(min.x + width, min.y + (signs ? 9 : 1) * cell + 2 * gap + (signs ? 9.0f * s : 0.0f));
    if (max.y > awlui::DisplaySize().y - timeline_.height() - 8.0f * s) return;      // the window is too low for them
    awlui::BeginSceneBox("##PlanTools", min, max);
    // North turns with the map, and a click turns the map back
    const ImVec2 centre(min.x + width * 0.5f, min.y + gap + cell * 0.5f);
    awlui::MoveTo(ImVec2(min.x + gap, min.y + gap));
    const bool turnBack = awlui::HitArea("##north", ImVec2(cell, cell)), overNorth = awlui::LastItemHovered();
    awlui::ItemTooltip(L("planner.north_tip"));
    if (turnBack) in.camera.rotate(std::numbers::pi_v<float> - in.camera.getYaw(), 0.0f);
    if (overNorth) awlui::FillRect(ImVec2(min.x + gap, min.y + gap), ImVec2(min.x + gap + cell, min.y + gap + cell), T::Surface3, 4.0f * s);
    const float turned = in.camera.getYaw() - std::numbers::pi_v<float>;
    const ImVec2 up(-std::sin(turned), -std::cos(turned)), side(-up.y, up.x);
    const auto at = [&](float along, float across) { return ImVec2(centre.x + (up.x * along + side.x * across) * s, centre.y + (up.y * along + side.y * across) * s); };
    const ImVec2 tip = at(14, 0), left = at(2, -5), right = at(2, 5);
    awlui::DrawList()->AddTriangleFilled(tip, right, left, awlui::ToU32(T::Accent));
    const float letter = awlui::TextWidth(awlui::TextRole::Caption, "N");
    const ImVec2 name = at(-6, 0);
    awlui::TextAt(ImVec2(name.x - letter * 0.5f, name.y - awlui::LineHeight(awlui::TextRole::Caption) * 0.5f), awlui::TextRole::Caption, "N", 0.0f, T::TextPrimary);
    if (signs) {
        awlui::LineH(ImVec2(min.x + gap, min.y + gap + cell + 4.0f * s), cell);
        const std::vector<size_t> down = fight_plan::markersAt(*plan_, t_);
        for (size_t i = 0; i < fight_plan::WorldMarker::kKinds; ++i) {
            const auto is = static_cast<fight_plan::WorldMarker::Is>(i);
            const ImVec2 from(min.x + gap, min.y + gap + cell * static_cast<float>(i + 1) + 9.0f * s);
            const bool there = std::ranges::any_of(down, [&](size_t m) { return plan_->markers[m].is == is; });
            const bool aimed = aim_ == Aim::NewMarker && aimAt_ == std::to_string(i);
            awlui::PushId(static_cast<int>(i));
            awlui::MoveTo(from);
            if (awlui::HitArea("##sign", ImVec2(cell, cell))) {
                aim_ = aimed ? Aim::None : Aim::NewMarker;
                aimAt_ = std::to_string(i);
            }
            const bool over = awlui::LastItemHovered();
            awlui::ItemTooltip(LF(there ? "planner.marker_again_tip_fmt" : "planner.marker_tip_fmt", markerName(is)).c_str());
            awlui::PopId();
            const ImVec2 to(from.x + cell, from.y + cell);
            if (over || aimed) awlui::FillRect(from, to, T::Surface3, 4.0f * s);
            if (aimed) awlui::StrokeRect(from, to, T::Accent, 4.0f * s);
            awlui::MarkerGlyphFn(awlui::DrawList(), ImVec2((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f), 18.0f * s, static_cast<int>(i), IM_COL32_WHITE);
            if (there) awlui::DrawList()->AddCircleFilled(ImVec2(to.x - 5.0f * s, to.y - 5.0f * s), 2.5f * s, awlui::ToU32(T::TextPrimary));
        }
    }
    awlui::EndSceneBox();
}

void PlanView::markerRow() {
    awlui::MenuSeparator();
    awlui::MenuCaption(L("planner.marker_here"));
    const char* names[fight_plan::WorldMarker::kKinds];
    for (size_t i = 0; i < std::size(names); ++i) names[i] = markerName(static_cast<fight_plan::WorldMarker::Is>(i));
    const int chosen = awlui::MenuGlyphRow("##markers", awlui::MarkerGlyphFn, static_cast<int>(std::size(names)), names);
    if (chosen < 0) return;
    size_t made = 0;
    if (change(Did::Marker, [&](fight_plan::FightPlan& plan) { made = fight_plan::putMarker(plan, static_cast<fight_plan::WorldMarker::Is>(chosen), menuSpot_, t_); })) pick(Picked::marker(made));
}

void PlanView::drawSceneMenu(const Inputs& in) {
    if (!awlui::BeginContextMenu("##plan_map")) return;
    const bool people = picked_.kind == Picked::Kind::People;
    const auto mark = std::ranges::find(marks_, menuOn_, &Mark::id);
    const auto bring = [&] {
        if (!people || !awlui::MenuItem(LF("planner.bring_here_fmt", pickedTitle().c_str()).c_str())) return;
        const Names who = picked_.who;
        const Spot spot{fight_plan::tenth(menuSpot_.east), fight_plan::tenth(menuSpot_.north)};
        const bool stands = who.size() == 1 && standsStill(who.front());
        change(Did::Move, [&](fight_plan::FightPlan& plan) {
            if (stands) fight_plan::standAt(plan, who.front(), spot);
            else plan.moves[fight_plan::frameFor(plan, *sheet_, who, t_)].to = {{}, spot};
        });
    };
    if (menuOn_.empty() || mark == marks_.end()) {
        if (awlui::MenuItem(L("planner.add_cast_here"), "C")) addCast_ = true;
        if (awlui::BeginSubMenu(L("planner.bring_in"))) {
            bringRows(in, menuSpot_);
            awlui::EndSubMenu();
        }
        bring();
        markerRow();
        awlui::EndContextMenu();
        return;
    }
    if (mark->is == Mark::Is::Marker) {
        const size_t index = mark->index;
        const auto kind = static_cast<int>(plan_->markers[index].is);
        awlui::MenuSubject({.name = markerName(plan_->markers[index].is), .glyph = awlui::MarkerGlyphFn, .glyphKind = kind});
        if (t_ > 0.05 && awlui::MenuItem(LF("planner.marker_from_fmt", clockOf(t_).c_str()).c_str())) {
            aim_ = Aim::Marker;
            aimAt_ = std::to_string(index);
        }
        if (awlui::MenuItem(L("planner.remove_marker"))) {
            if (change(Did::Marker, [&](fight_plan::FightPlan& plan) { plan.markers.erase(plan.markers.begin() + static_cast<std::ptrdiff_t>(index)); })) pick({});
        }
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("planner.add_cast_here"), "C")) addCast_ = true;
        bring();
        awlui::EndContextMenu();
        return;
    }
    if (mark->is == Mark::Is::Player || mark->is == Mark::Is::Dead) {
        const size_t index = mark->index;
        const fight_plan::Player& player = plan_->players[index];
        const ImVec4 colour = nameColour(player.spec);
        awlui::MenuSubject({.name = player.name.c_str(), .colour = &colour});
        if (mark->is == Mark::Is::Player) {
            const Names with = fight_plan::whoMovesWith(*plan_, *sheet_, player.id, t_);
            if (with != Names{player.id} && awlui::MenuItem(LF("planner.pick_fmt", sheet_->titleOf(with).c_str()).c_str())) pick(Picked::people(with));
            if (awlui::MenuItem(LF("planner.pick_alone_fmt", player.name.c_str()).c_str())) pick(Picked::people({player.id}));
        }
        if (only() != std::optional(index)) {
            if (awlui::MenuItem(LF("planner.show_part_fmt", player.name.c_str()).c_str())) showOnly(in.camera, index);
        } else if (awlui::MenuItem(L("planner.show_everybody"), "Esc")) {
            showOnly(in.camera, std::nullopt);
        }
        const auto doing = sheet_->doing(player.id, t_ + 1e-4);
        if (mark->is == Mark::Is::Player && doing && plan_->moves[*doing].who == Names{player.id} && sheet_->frame(*doing).at < t_ - 0.05) {
            if (awlui::MenuItem(L("planner.back_now"))) {
                change(Did::Back, [&](fight_plan::FightPlan& plan) {
                    plan.moves[*doing].until = fight_plan::atSeconds(plan, plan.moves[*doing].at, t_);
                    plan.moves[*doing].back = true;
                });
            }
        }
        if (mark->is == Mark::Is::Player && awlui::MenuItem(L("planner.put_effect"))) askEffect(people && std::ranges::contains(pickedIds(), player.id) ? picked_.who : Names{player.id});
        if (mark->is == Mark::Is::Player && t_ > 0.05) {
            if (awlui::MenuItem(L("planner.dies_here"))) {
                if (change(Did::Death, [&](fight_plan::FightPlan& plan) { fight_plan::setDeath(plan, player.id, t_); })) pick(Picked::death(player.id));
            }
        }
        if (mark->is == Mark::Is::Dead && awlui::MenuItem(L("planner.does_not_die"))) {
            change(Did::Death, [&](fight_plan::FightPlan& plan) { fight_plan::removeDeath(plan, player.id); });
        }
    } else if (mark->is == Mark::Is::OpenJob || mark->is == Mark::Is::Spot) {
        awlui::MenuSubject({.name = sheet_->titleOf({mark->id}).c_str()});
        if (awlui::MenuItem(L("planner.click_them"))) {
            aim_ = Aim::Job;
            aimAt_ = mark->id;
        }
        if (awlui::MenuItem(L("planner.pick_job"))) pick(Picked::people({mark->id}));
    } else {
        const std::string& name = plan_->enemies[mark->index].name;
        awlui::MenuSubject({.name = name.c_str()});
        if (awlui::MenuItem(LF("planner.pick_fmt", name.c_str()).c_str())) pick(Picked::people({mark->id}));
        if (awlui::MenuItem(L("planner.add_cast_here"), "C")) addCast_ = true;
        if (awlui::MenuItem(L("planner.put_effect"))) askEffect({mark->id});
        if (awlui::BeginSubMenu((t_ > 0.05 ? LF("planner.body_from_fmt", clockOf(t_).c_str()) : std::string(L("planner.body"))).c_str())) {
            lookRows(mark->id);
            awlui::EndSubMenu();
        }
    }
    if (mark->is != Mark::Is::Player) bring();
    awlui::EndContextMenu();
}

void PlanView::removePicked() {
    const Picked who = picked_;
    if (who.kind == Picked::Kind::Cast) {
        change(Did::RemoveCast, [&](fight_plan::FightPlan& plan) { fight_plan::removeCast(plan, who.who.front()); });
    } else if (who.kind == Picked::Kind::Death) {
        change(Did::Death, [&](fight_plan::FightPlan& plan) { fight_plan::removeDeath(plan, who.who.front()); });
    } else if (who.kind == Picked::Kind::Marker) {
        if (change(Did::Marker, [&](fight_plan::FightPlan& plan) { plan.markers.erase(plan.markers.begin() + static_cast<std::ptrdiff_t>(who.markerIndex())); })) pick({});
    } else if (const auto frame = pickedFrame()) {
        change(Did::RemoveMove, [&](fight_plan::FightPlan& plan) { fight_plan::removeMove(plan, *frame); });
    }
}

}  // namespace planner
