#include "Planner/PlanMarks.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCrowds.h"
#include "AwlUI/Format.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanSheet.h"
#include "UI/GroupRoster.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace planner {

namespace {

constexpr float kMapText = 13.5f;
constexpr ImVec4 kInk(0.063f, 0.067f, 0.078f, 1.0f);

// Dashes along a closed line
void dash(ImDrawList* draw, const std::vector<ImVec2>& line, ImU32 colour, float thickness, float on, float off) {
    float along = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const ImVec2 a = line[i], b = line[(i + 1) % line.size()];
        const float length = std::hypot(b.x - a.x, b.y - a.y);
        for (float at = 0; at < length;) {
            const float phase = std::fmod(along + at, on + off);
            const bool drawn = phase < on;
            const float to = (std::min)(length, at + (std::max)((drawn ? on : on + off) - phase, 0.01f));
            const auto point = [&](float d) { return ImVec2(a.x + (b.x - a.x) * d / length, a.y + (b.y - a.y) * d / length); };
            if (drawn) draw->AddLine(point(at), point(to), colour, thickness);
            at = to;
        }
        along += length;
    }
}

std::vector<ImVec2> takePath(ImDrawList* draw) {
    std::vector<ImVec2> line(draw->_Path.begin(), draw->_Path.end());
    draw->PathClear();
    return line;
}

}  // namespace

ImU32 faded(ImVec4 colour, float alpha) {
    colour.w *= alpha;
    return awlui::ToU32(colour);
}

std::string clockOf(double seconds) { return awlui::format::formatClockTenths(static_cast<int32_t>(std::lround(seconds * 1000))); }

void drawPlayer(ImDrawList* draw, ImVec2 centre, float radius, uint16_t spec, float alpha) {
    const float s = awlui::Scale();
    draw->AddCircleFilled(centre, radius + 1.0f * s, faded(kInk, alpha));
    draw->AddCircleFilled(centre, radius - 1.0f * s, faded(awlui::ToColour(specColour(spec)), alpha));
    const float size = radius * 1.35f;
    awlui::icons::RoleSign(draw, static_cast<awlui::icons::RoleKind>(fight_plan::roleOf(spec)), ImVec2(centre.x - size * 0.5f, centre.y - size * 0.5f), size,
                           faded(kInk, alpha));
}

void drawMarker(ImDrawList* draw, ImVec2 centre, float radius, fight_plan::WorldMarker::Is is, float alpha) {
    const int kind = static_cast<int>(is);
    const ImVec4 colour = awlui::theme::MarkerColour(static_cast<awlui::theme::MarkerKind>(kind));
    draw->AddCircleFilled(centre, radius, faded(ImVec4(kInk.x, kInk.y, kInk.z, 0.6f), alpha));
    draw->AddCircle(centre, radius, faded(ImVec4(colour.x, colour.y, colour.z, 0.85f), alpha), 0, 2.0f * awlui::Scale());
    if (alpha >= 1.0f) awlui::MarkerGlyphFn(draw, centre, radius * 1.4f, kind, awlui::ToU32(colour));
}

float markerRadius(float perYard) { return std::clamp(perYard * 2.0f, 13.0f * awlui::Scale(), 26.0f * awlui::Scale()); }

void drawMarkers(ImDrawList* draw, const fight_plan::FightPlan& plan, double seconds, const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen, float alpha) {
    for (const size_t i : fight_plan::markersAt(plan, seconds)) {
        const fight_plan::WorldMarker& marker = plan.markers[i];
        const auto at = seen(marker.spot);
        if (!at) continue;
        const auto east = seen({marker.spot.east + 1, marker.spot.north}), north = seen({marker.spot.east, marker.spot.north + 1});
        const auto far_ = [&](const std::optional<ImVec2>& other) { return other ? std::hypot(other->x - at->x, other->y - at->y) : 0.0f; };
        drawMarker(draw, *at, markerRadius((std::max)(far_(east), far_(north))), marker.is, alpha);
    }
}

const char* markerName(fight_plan::WorldMarker::Is is) {
    switch (is) {
        case fight_plan::WorldMarker::Is::Star: return L("ctx.marker.star");
        case fight_plan::WorldMarker::Is::Circle: return L("ctx.marker.circle");
        case fight_plan::WorldMarker::Is::Diamond: return L("ctx.marker.diamond");
        case fight_plan::WorldMarker::Is::Triangle: return L("ctx.marker.triangle");
        case fight_plan::WorldMarker::Is::Moon: return L("ctx.marker.moon");
        case fight_plan::WorldMarker::Is::Square: return L("ctx.marker.square");
        case fight_plan::WorldMarker::Is::Cross: return L("ctx.marker.cross");
        case fight_plan::WorldMarker::Is::Skull: break;
    }
    return L("ctx.marker.skull");
}

void drawTooFar(ImDrawList* draw, ImVec2 centre, float scale) {
    draw->AddCircleFilled(centre, 7.0f * scale, awlui::ToU32(awlui::theme::Danger));
    draw->AddLine(ImVec2(centre.x, centre.y - 3.8f * scale), ImVec2(centre.x, centre.y + 0.8f * scale), awlui::ToU32(awlui::theme::Surface0), 1.8f * scale);
    draw->AddCircleFilled(ImVec2(centre.x, centre.y + 3.4f * scale), 1.1f * scale, awlui::ToU32(awlui::theme::Surface0));
}

void drawOpenSpot(ImDrawList* draw, ImVec2 centre, float radius, const char* number, float alpha) {
    draw->AddCircleFilled(centre, radius, faded(ImVec4(kInk.x, kInk.y, kInk.z, 0.72f), alpha));
    draw->AddCircle(centre, radius, faded(awlui::theme::Accent, alpha), 0, 2.0f * awlui::Scale());
    if (number[0]) {
        const float size = radius * 1.1f;
        const float width = awlui::TextSize(number).x * size / awlui::TextLineHeight();
        draw->AddText(awlui::CurrentFont(), size, ImVec2(centre.x - width * 0.5f, centre.y - size * 0.5f), faded(awlui::theme::Accent, alpha), number);
    }
}

void drawDashedRing(ImDrawList* draw, ImVec2 centre, float radius, ImVec4 colour, float thickness) {
    const float s = awlui::Scale();
    draw->PathArcTo(centre, radius, 0.0f, 6.2832f * 47.0f / 48.0f, 47);
    dash(draw, takePath(draw), awlui::ToU32(colour), thickness, 5.0f * s, 4.0f * s);
}

void drawDashedPill(ImDrawList* draw, ImVec2 min, ImVec2 max, ImVec4 colour, float thickness) {
    const float s = awlui::Scale();
    draw->PathRect(min, max, (max.y - min.y) * 0.5f);
    dash(draw, takePath(draw), awlui::ToU32(colour), thickness, 3.0f * s, 3.0f * s);
}

void drawDashedLine(ImDrawList* draw, ImVec2 from, ImVec2 to, ImVec4 colour, float thickness) {
    const float s = awlui::Scale(), length = std::hypot(to.x - from.x, to.y - from.y), on = 7.0f * s, off = 5.0f * s;
    if (length < 1.0f) return;
    const ImVec2 way((to.x - from.x) / length, (to.y - from.y) / length);
    for (float at = 0; at < length; at += on + off) {
        const float end = (std::min)(length, at + on);
        draw->AddLine(ImVec2(from.x + way.x * at, from.y + way.y * at), ImVec2(from.x + way.x * end, from.y + way.y * end), awlui::ToU32(colour), thickness);
    }
}

void drawWay(ImDrawList* draw, ImVec2 from, ImVec2 to, ImVec4 colour) {
    const float s = awlui::Scale(), length = std::hypot(to.x - from.x, to.y - from.y), head = 9.0f * s;
    if (length < head) return;
    const ImVec2 way((to.x - from.x) / length, (to.y - from.y) / length);
    const ImVec2 neck(to.x - way.x * head, to.y - way.y * head);
    drawDashedLine(draw, from, neck, colour, 2.0f * s);
    draw->AddTriangleFilled(to, ImVec2(neck.x - way.y * head * 0.55f, neck.y + way.x * head * 0.55f), ImVec2(neck.x + way.y * head * 0.55f, neck.y - way.x * head * 0.55f),
                            awlui::ToU32(colour));
}

void drawPlate(ImDrawList* draw, ImVec2 centre, const char* text, ImVec4 colour) {
    const float s = awlui::Scale(), wide = mapTextWidth(text) * 0.5f + 9.0f * s, tall = 12.0f * s;
    const ImVec2 min(centre.x - wide, centre.y - tall), max(centre.x + wide, centre.y + tall);
    ImVec4 plate = awlui::theme::Surface0;
    plate.w = 0.92f;
    draw->AddRectFilled(min, max, awlui::ToU32(plate), 5.0f * s);
    draw->AddRect(min, max, awlui::ToU32(awlui::theme::BorderStrong), 5.0f * s);
    drawMapText(draw, centre, text, colour);
}

float mapTextWidth(const char* text) {
    return awlui::TextSize(text).x * kMapText * awlui::Scale() / awlui::TextLineHeight();
}

void drawMapText(ImDrawList* draw, ImVec2 centre, const char* text, ImVec4 colour) {
    const float size = kMapText * awlui::Scale();
    const ImVec2 at(std::round(centre.x - mapTextWidth(text) * 0.5f), std::round(centre.y - size * 0.5f));
    const ImU32 edge = IM_COL32(8, 9, 11, 235);
    for (const ImVec2 off : {ImVec2(-1, -1), ImVec2(0, -1), ImVec2(1, -1), ImVec2(-1, 0), ImVec2(1, 0), ImVec2(-1, 1), ImVec2(0, 1), ImVec2(1, 1)}) {
        draw->AddText(awlui::CurrentFont(), size, ImVec2(at.x + off.x, at.y + off.y), edge, text);
    }
    draw->AddText(awlui::CurrentFont(), size, at, awlui::ToU32(colour), text);
}

void peopleSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) {
    for (const ImVec2 p : {ImVec2(10, 10), ImVec2(6.6f, 8), ImVec2(13.4f, 8), ImVec2(8, 13.4f), ImVec2(12, 13.4f), ImVec2(10, 5.6f)}) {
        draw->AddCircleFilled(ImVec2(at.x + p.x * size / 20.0f, at.y + p.y * size / 20.0f), 2.3f * size / 20.0f, colour);
    }
}

void textIn(ImVec2 at, float height, awlui::TextRole role, const char* text, ImVec4 colour, float most) {
    awlui::TextAt(ImVec2(at.x, at.y + (height - awlui::LineHeight(role)) * 0.5f), role, text, most, colour);
}

void drawRoughSign(ImDrawList* draw, ImVec2 centre, float radius, ImVec4 colour) {
    const float s = awlui::Scale();
    const auto diamond = [&](float r) { return std::array{ImVec2(centre.x, centre.y - r), ImVec2(centre.x + r, centre.y), ImVec2(centre.x, centre.y + r), ImVec2(centre.x - r, centre.y)}; };
    const auto edge = diamond(radius + 1.5f * s), line = diamond(radius);
    draw->AddConvexPolyFilled(edge.data(), 4, awlui::ToU32(ImVec4(kInk.x, kInk.y, kInk.z, 0.92f * colour.w)));
    draw->AddPolyline(line.data(), 4, awlui::ToU32(colour), ImDrawFlags_Closed, 1.6f * s);
}

const char* kindLabel(fight_plan::Does does) {
    using fight_plan::Does;
    switch (does) {
        case Does::Debuff: return L("planner.kind_debuff");
        case Does::Bait: return L("planner.kind_bait");
        case Does::Soak: return L("planner.kind_soak");
        case Does::Linked: return L("planner.kind_linked");
        case Does::Boss: return L("planner.kind_boss");
        case Does::Add: return L("planner.an_add");
        case Does::Everyone: return L("planner.kind_everyone");
        case Does::Knock: return L("planner.kind_knock");
        case Does::Kick: return L("planner.kind_kick");
        case Does::Other: break;
    }
    return "";
}

const char* kindTip(fight_plan::Does does) {
    using fight_plan::Does;
    switch (does) {
        case Does::Debuff: return L("planner.kind_debuff_tip");
        case Does::Bait: return L("planner.kind_bait_tip");
        case Does::Soak: return L("planner.kind_soak_tip");
        case Does::Linked: return L("planner.kind_linked_tip");
        case Does::Boss: return L("planner.kind_boss_tip");
        case Does::Add: return L("planner.kind_add_tip");
        case Does::Everyone: return L("planner.kind_everyone_tip");
        case Does::Knock: return L("planner.kind_knock_tip");
        case Does::Kick: return L("planner.kind_kick_tip");
        case Does::Other: break;
    }
    return "";
}

void drawRings(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, const std::vector<fight_plan::Ring>& rings, double seconds,
               const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen, const std::function<float(const fight_plan::Ring&)>& alpha) {
    const float s = awlui::Scale();
    const ImVec4 bad = awlui::theme::Danger, good(0.36f, 0.68f, 1.0f, 1.0f);
    for (const fight_plan::Ring& ring : rings) {
        if (seconds < ring.from || seconds >= ring.until) continue;
        const std::vector<fight_plan::Spot> spots = fight_plan::spotsOf(plan, sheet, ring, seconds);
        const std::vector<fight_plan::Crossing> crossings = fight_plan::crossingsOf(spots);
        const float strength = alpha(ring);
        for (size_t i = 0; i < fight_plan::linesOf(spots.size()); ++i) {
            const auto from = seen(spots[i]), to = seen(spots[(i + 1) % spots.size()]);
            if (!from || !to) continue;
            const bool crossed = std::ranges::any_of(crossings, [&](const fight_plan::Crossing& c) { return c.a == i || c.b == i; });
            draw->AddLine(*from, *to, IM_COL32(0, 0, 0, static_cast<int>(130 * strength)), 5.5f * s);
            draw->AddLine(*from, *to, faded(crossed ? bad : good, 0.95f * strength), 3.0f * s);
        }
        for (const fight_plan::Crossing& crossing : crossings) {
            const auto at = seen(crossing.at);
            if (!at) continue;
            const float x = 5.0f * s;
            for (const auto& [colour, width] : {std::pair(IM_COL32(0, 0, 0, static_cast<int>(200 * strength)), 5.0f * s), std::pair(faded(awlui::theme::TextPrimary, strength), 2.0f * s)}) {
                draw->AddLine(ImVec2(at->x - x, at->y - x), ImVec2(at->x + x, at->y + x), colour, width);
                draw->AddLine(ImVec2(at->x + x, at->y - x), ImVec2(at->x - x, at->y + x), colour, width);
            }
        }
    }
}

void drawWanted(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, const fight_plan::PullSketch& pull, const fight_plan::PlanCheck& check,
                double seconds, const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen) {
    using fight_plan::Verdict;
    constexpr double kBefore = 4, kAfter = 2;    // seconds around the moment they had to be there
    const float s = awlui::Scale();
    std::vector<size_t> named;                   // everybody's place has its name once
    for (const Verdict& one : check.verdicts) {
        if (seconds < one.at - kBefore || seconds > one.at + kAfter || one.is == Verdict::Is::Dead) continue;
        const auto spot = seen(one.planned);
        if (!spot) continue;
        const bool due = seconds >= one.at;
        const ImVec4 colour = !due ? awlui::theme::Accent : one.missed() ? awlui::theme::Danger : one.is == Verdict::Is::There ? awlui::theme::Success : awlui::theme::TextMuted;
        // To them as they come; from then on it stays where they were
        const auto now = due ? std::nullopt : fight_plan::whereWas(pull.people[one.person].track, seconds);
        const std::optional<fight_plan::Spot> was = now ? std::optional(fight_plan::inPlan(plan, pull, *now)) : due && one.missed() ? one.was : std::nullopt;
        if (was) {
            if (const auto from = seen(*was)) drawDashedLine(draw, *from, *spot, colour, 2.0f * s);
        }
        drawDashedRing(draw, *spot, 16.0f * s, colour, 2.5f * s);
        if (std::ranges::contains(named, one.job)) continue;
        named.push_back(one.job);
        drawMapText(draw, ImVec2(spot->x, spot->y + 27.0f * s), sheet.titleOf({plan.jobs[one.job].id}).c_str(), awlui::theme::TextPrimary);
    }
}

void drawAreas(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, double seconds,
               const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen) {
    using fight_plan::Spot;
    constexpr float kFlash = 0.5f;               // seconds
    const float s = awlui::Scale();
    for (const fight_plan::Area& area : fight_plan::areasAt(plan, sheet, seconds)) {
        const ImVec4 colour = area.safe ? awlui::theme::Success : awlui::theme::Danger;
        // A warning at first. It flashes as it lands, and then leaves the floor to what the spell looks like.
        const float gone = area.landed() ? std::clamp(static_cast<float>(area.since) / kFlash, 0.0f, 1.0f) : 0.0f;
        const ImU32 fill = faded(colour, area.landed() ? std::lerp(0.26f, 0.05f, gone) : 0.14f), edge = faded(colour, std::lerp(0.85f, 0.45f, gone));
        // In pieces: a part of it may be behind the camera
        if (area.width > 0) {
            constexpr int kPieces = 16;
            const double east = area.to.east - area.from.east, north = area.to.north - area.from.north, length = std::hypot(east, north);
            const Spot aside{north / length * area.width / 2, -east / length * area.width / 2};
            std::optional<std::pair<ImVec2, ImVec2>> before;
            for (int i = 0; i <= kPieces; ++i) {
                const Spot at{area.from.east + east * i / kPieces, area.from.north + north * i / kPieces};
                const auto left = seen({at.east - aside.east, at.north - aside.north}), right = seen({at.east + aside.east, at.north + aside.north});
                if (left && right && before) {
                    draw->AddQuadFilled(before->first, *left, *right, before->second, fill);
                    draw->AddLine(before->first, *left, edge, 1.5f * s);
                    draw->AddLine(before->second, *right, edge, 1.5f * s);
                }
                before = left && right ? std::optional(std::pair(*left, *right)) : std::nullopt;
            }
        } else if (const auto middle = seen(area.from)) {
            constexpr int kPieces = 48;
            constexpr double kDegree = 6.283185307 / 360;
            const bool cone = area.arc > 0;
            const double all = cone ? area.arc * kDegree : 6.283185307;
            const double first = cone ? std::atan2(area.to.east - area.from.east, area.to.north - area.from.north) - all / 2 : 0;
            std::optional<ImVec2> before = cone ? middle : std::nullopt;
            for (int i = 0; i <= kPieces; ++i) {
                const double turn = first + all * i / kPieces;
                const auto at = seen({area.from.east + std::sin(turn) * area.radius, area.from.north + std::cos(turn) * area.radius});
                if (at && before) {
                    draw->AddTriangleFilled(*middle, *before, *at, fill);
                    draw->AddLine(*before, *at, edge, 1.5f * s);
                }
                before = at;
            }
            if (cone && before) draw->AddLine(*before, *middle, edge, 1.5f * s);
        }
        for (const size_t player : area.hits) {
            if (const auto at = seen(sheet.whereIs(plan.players[player].id, seconds))) draw->AddCircle(*at, 15.0f * s, faded(awlui::theme::Danger, 1.0f), 0, 2.5f * s);
        }
    }
}

void drawCrowds(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, double seconds,
                const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen) {
    constexpr int kPieces = 40;
    const float s = awlui::Scale();
    for (const fight_plan::CrowdCheck& check : fight_plan::crowdChecks(plan, sheet)) {
        if (seconds < check.from || seconds >= check.until) continue;
        for (const fight_plan::Huddle& huddle : fight_plan::huddlesOf(plan, sheet, check, seconds)) {
            const ImVec4 colour = huddle.right ? awlui::theme::Success : awlui::theme::Danger;
            const double out = huddle.radius + kPlayerYards * 1.4;
            std::optional<ImVec2> before;
            float top = 1e9f;
            for (int i = 0; i <= kPieces; ++i) {
                const double turn = 6.283185307 * i / kPieces;
                const auto at = seen({huddle.middle.east + std::sin(turn) * out, huddle.middle.north + std::cos(turn) * out});
                if (at && before) draw->AddLine(*before, *at, faded(colour, 0.9f), 2.5f * s);
                if (at) top = (std::min)(top, at->y);
                before = at;
            }
            // Somebody on their own needs no number when that is fine
            const auto middle = seen(huddle.middle);
            if (middle && top < 1e8f && (huddle.people.size() > 1 || !huddle.right)) drawPlate(draw, ImVec2(middle->x, top - 14.0f * s), std::to_string(huddle.people.size()).c_str(), colour);
        }
    }
}

ImVec4 nameColour(uint16_t spec) { return awlui::theme::ClassTextColour(awlui::ToColour(specColour(spec))); }

}  // namespace planner
