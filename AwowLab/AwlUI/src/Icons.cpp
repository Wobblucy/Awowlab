#include "AwlUI/Icons.h"
#include "AwlUI/Theme.h"

#include <cmath>
#include <initializer_list>
#include <utility>

namespace awlui { namespace icons {

namespace {

constexpr float kPi = 3.14159265f;

// Maps a point on the 20px design grid into the icon's box
struct Grid {
    ImVec2 origin;
    float unit;
    ImVec2 operator()(float x, float y) const {
        return ImVec2(origin.x + x * unit, origin.y + y * unit);
    }
    float operator()(float length) const { return length * unit; }
};

Grid grid(ImVec2 topLeft, float size) {
    return Grid{topLeft, size / 20.0f};
}

// Stroke width that stays readable at small sizes
float stroke(const Grid& g) {
    return std::fmax(1.2f, g(1.6f));
}

}  // namespace

void Folder(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddRectFilled(g(2, 4), g(9, 8), colour, g(1.5f));
    draw->AddRectFilled(g(2, 6), g(18, 16), colour, g(1.5f));
}

void Link(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    // Two rounded links overlapping in the middle
    draw->AddRect(g(1.5f, 6.5f), g(10.5f, 13.5f), colour, g(3.5f), 0, w);
    draw->AddRect(g(9.5f, 6.5f), g(18.5f, 13.5f), colour, g(3.5f), 0, w);
}

void Snapshot(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddRect(g(3, 3), g(17, 17), colour, g(2), 0, stroke(g));
    draw->AddTriangleFilled(g(8, 6.5f), g(8, 13.5f), g(13.5f, 10), colour);
}

void Clock(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    draw->AddCircle(g(10, 10), g(7.5f), colour, 0, w);
    draw->AddLine(g(10, 10), g(10, 5.5f), colour, w);
    draw->AddLine(g(10, 10), g(13, 12), colour, w);
}

void Play(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddCircle(g(10, 10), g(8), colour, 0, stroke(g));
    draw->AddTriangleFilled(g(8, 6.5f), g(8, 13.5f), g(14, 10), colour);
}

void Compare(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddRectFilled(g(3, 9), g(6.5f, 17), colour, g(0.8f));
    draw->AddRectFilled(g(8.5f, 3), g(12, 17), colour, g(0.8f));
    draw->AddRectFilled(g(14, 6.5f), g(17.5f, 17), colour, g(0.8f));
}

void Monitor(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    draw->AddRect(g(2, 3.5f), g(18, 13.5f), colour, g(1.5f), 0, w);
    draw->AddLine(g(10, 13.5f), g(10, 16.5f), colour, w);
    draw->AddLine(g(6, 16.5f), g(14, 16.5f), colour, w);
}

void Box(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddRect(g(3, 6), g(17, 17), colour, g(1.5f), 0, stroke(g));
    draw->AddRectFilled(g(2, 3), g(18, 7), colour, g(1.5f));
    draw->AddLine(g(8, 10), g(12, 10), colour, stroke(g));
}

void Globe(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.0f, g(1.3f));
    draw->AddCircle(g(10, 10), g(7.5f), colour, 0, w);
    draw->AddEllipse(g(10, 10), ImVec2(g(3.2f), g(7.5f)), colour, 0.0f, 0, w);
    draw->AddLine(g(2.5f, 10), g(17.5f, 10), colour, w);
}

// A ring with eight teeth and a hub
void Gear(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.0f, g(1.6f));
    const ImVec2 centre = g(10, 10);
    draw->AddCircle(centre, g(5.2f), colour, 0, w);
    draw->AddCircle(centre, g(2.0f), colour, 0, w);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * 3.14159265f / 4.0f;
        const ImVec2 dir(std::cos(a), std::sin(a));
        draw->AddLine(ImVec2(centre.x + dir.x * g(5.2f), centre.y + dir.y * g(5.2f)),
                      ImVec2(centre.x + dir.x * g(8.0f), centre.y + dir.y * g(8.0f)), colour, std::fmax(1.2f, g(2.4f)));
    }
}

void External(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.2f, g(2.0f));
    draw->AddLine(g(4, 16), g(15, 5), colour, w);
    const ImVec2 corner[3] = {g(7, 5), g(15, 5), g(15, 13)};
    draw->AddPolyline(corner, 3, colour, 0, w);
}

void ChevronDown(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[3] = {g(5, 8), g(10, 13), g(15, 8)};
    draw->AddPolyline(points, 3, colour, 0, std::fmax(1.2f, g(2.0f)));
}

void ChevronUp(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[3] = {g(5, 12), g(10, 7), g(15, 12)};
    draw->AddPolyline(points, 3, colour, 0, std::fmax(1.2f, g(2.0f)));
}

// An x, for closing
void Close(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.2f, g(1.8f));
    draw->AddLine(g(6, 6), g(14, 14), colour, w);
    draw->AddLine(g(14, 6), g(6, 14), colour, w);
}

void ChevronRight(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[3] = {g(8, 5), g(13, 10), g(8, 15)};
    draw->AddPolyline(points, 3, colour, 0, std::fmax(1.2f, g(2.0f)));
}

void ChevronLeft(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[3] = {g(12, 5), g(7, 10), g(12, 15)};
    draw->AddPolyline(points, 3, colour, 0, std::fmax(1.2f, g(2.0f)));
}

void More(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    for (float x : {4.5f, 10.0f, 15.5f}) {
        draw->AddCircleFilled(g(x, 10), g(1.8f), colour);
    }
}

void Check(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[3] = {g(4.5f, 10.5f), g(8.5f, 14.5f), g(15.5f, 6)};
    draw->AddPolyline(points, 3, colour, 0, std::fmax(1.2f, g(2.2f)));
}

void Copy(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.2f, g(1.4f));
    // The copy behind, open where the front one covers it, then the front one
    const ImVec2 back[4] = {g(7.5f, 4.5f), g(15.5f, 4.5f), g(15.5f, 12.5f), g(13.5f, 12.5f)};
    draw->AddPolyline(back, 4, colour, 0, w);
    draw->AddLine(g(7.5f, 4.5f), g(7.5f, 6.5f), colour, w);
    draw->AddRect(g(4.5f, 7.5f), g(12.5f, 15.5f), colour, g(1.5f), 0, w);
}

void Filter(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const ImVec2 points[6] = {g(3, 4), g(17, 4), g(11.5f, 10.5f), g(11.5f, 16.5f), g(8.5f, 15), g(8.5f, 10.5f)};
    draw->AddPolyline(points, 6, colour, ImDrawFlags_Closed, stroke(g));
}

void Plus(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = std::fmax(1.2f, g(1.8f));
    draw->AddLine(g(10, 4), g(10, 16), colour, w);
    draw->AddLine(g(4, 10), g(16, 10), colour, w);
}

void Edit(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    // The pencil's body from top right to the point at bottom left
    const ImVec2 body[5] = {g(13, 3.5f), g(16.5f, 7), g(7, 16.5f), g(3.5f, 16.5f), g(3.5f, 13)};
    draw->AddPolyline(body, 5, colour, ImDrawFlags_Closed, w);
    draw->AddLine(g(11, 5.5f), g(14.5f, 9), colour, w);
}

void Trash(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    draw->AddLine(g(3.5f, 5.5f), g(16.5f, 5.5f), colour, w);
    const ImVec2 handle[4] = {g(7.5f, 5.5f), g(7.5f, 3), g(12.5f, 3), g(12.5f, 5.5f)};
    draw->AddPolyline(handle, 4, colour, 0, w);
    const ImVec2 bin[4] = {g(5, 5.5f), g(6, 17), g(14, 17), g(15, 5.5f)};
    draw->AddPolyline(bin, 4, colour, 0, w);
    draw->AddLine(g(8.5f, 8.5f), g(8.75f, 14), colour, w * 0.8f);
    draw->AddLine(g(11.5f, 8.5f), g(11.25f, 14), colour, w * 0.8f);
}

namespace {

void turnArrow(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour, bool forward) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    const auto at = [&](float x, float y) { return forward ? g(20.0f - x, y) : g(x, y); };
    const ImVec2 head[3] = {at(7, 3.5f), at(3.5f, 7), at(7, 10.5f)};
    draw->AddPolyline(head, 3, colour, 0, w);
    const ImVec2 line[7] = {at(3.5f, 7), at(12, 7), at(14.8f, 8.2f), at(16.3f, 11), at(14.8f, 13.8f), at(12, 15), at(7, 15)};
    draw->AddPolyline(line, 7, colour, 0, w);
}

}  // namespace

void Undo(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) { turnArrow(draw, topLeft, size, colour, false); }
void Redo(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) { turnArrow(draw, topLeft, size, colour, true); }

namespace {

// The ten corners of a five-pointed star around `centre`, the inner ones at
// `inner` of the outer radius, the first point straight up
void starPoints(ImVec2 centre, float radius, float inner, ImVec2* out) {
    for (int i = 0; i < 10; ++i) {
        const float a = -kPi * 0.5f + static_cast<float>(i) * kPi / 5.0f;
        const float r = (i % 2 == 0) ? radius : radius * inner;
        out[i] = ImVec2(centre.x + std::cos(a) * r, centre.y + std::sin(a) * r);
    }
}

}  // namespace

void Star(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    ImVec2 points[10];
    starPoints(g(10, 10.6f), g(8), 0.45f, points);
    draw->AddPolyline(points, 10, colour, ImDrawFlags_Closed, std::fmax(1.0f, g(1.4f)));
}

void StarFilled(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    ImVec2 points[10];
    starPoints(g(10, 10.6f), g(8), 0.45f, points);
    draw->AddConcavePolyFilled(points, 10, colour);
    draw->AddPolyline(points, 10, colour, ImDrawFlags_Closed, std::fmax(1.0f, g(1.0f)));
}

void Grip(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    for (float y : {5.0f, 10.0f, 15.0f}) {
        draw->AddCircleFilled(g(7.5f, y), g(1.6f), colour);
        draw->AddCircleFilled(g(12.5f, y), g(1.6f), colour);
    }
}

void Weights(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    // A post with a beam across it and a pan hanging from each end
    draw->AddLine(g(10, 3), g(10, 16.5f), colour, w);
    draw->AddLine(g(6.5f, 16.5f), g(13.5f, 16.5f), colour, w);
    draw->AddLine(g(3.5f, 5.5f), g(16.5f, 5.5f), colour, w);
    for (float x : {3.5f, 16.5f}) {
        const ImVec2 pan[3] = {g(x - 2.5f, 11), g(x, 5.5f), g(x + 2.5f, 11)};
        draw->AddPolyline(pan, 3, colour, 0, w * 0.8f);
        draw->PathArcTo(g(x, 11), g(2.5f), 0.0f, kPi, 10);
        draw->PathFillConvex(colour);
    }
}

void Phases(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    draw->AddRectFilled(g(2, 9), g(6.5f, 11), colour, g(0.5f));
    draw->AddRectFilled(g(8, 9), g(12, 11), colour, g(0.5f));
    draw->AddRectFilled(g(13.5f, 9), g(18, 11), colour, g(0.5f));
    draw->AddLine(g(7.25f, 5), g(7.25f, 15), colour, w);
    draw->AddLine(g(12.75f, 5), g(12.75f, 15), colour, w);
}

void Pin(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    const float w = stroke(g);
    // A round head, a collar, and the point under it
    draw->AddCircle(g(10, 6.5f), g(3.5f), colour, 0, w);
    draw->AddLine(g(5.5f, 11), g(14.5f, 11), colour, w);
    draw->AddLine(g(10, 11), g(10, 17.5f), colour, w);
}

void Mark(ImVec2 centre, float radius, ImVec4 colour) {
    Mark(ImGui::GetWindowDrawList(), centre, radius, ImGui::GetColorU32(colour));
}

void Mark(ImDrawList* draw, ImVec2 centre, float radius, ImU32 colour) {
    // Pointy-top hexagon; vertex 0 at the top, going clockwise
    ImVec2 vertices[6];
    for (int i = 0; i < 6; ++i) {
        const float angle = -kPi * 0.5f + static_cast<float>(i) * kPi / 3.0f;
        vertices[i] = ImVec2(centre.x + std::cos(angle) * radius,
                             centre.y + std::sin(angle) * radius);
    }
    const float width = radius * 2.0f / 11.0f;
    draw->AddPolyline(vertices, 6, colour, ImDrawFlags_Closed, width);
    // Spokes to the top, lower-right and lower-left corners: a cube seen
    // from one corner
    for (int i : {0, 2, 4}) {
        draw->AddLine(centre, vertices[i], colour, width);
    }
    draw->AddCircleFilled(centre, radius * 0.2f, colour);
}

namespace {

// The colours the game gives its roles
constexpr ImU32 kTankBlue = IM_COL32(86, 140, 230, 255);
constexpr ImU32 kHealerGreen = IM_COL32(80, 200, 140, 255);
constexpr ImU32 kDamageRed = IM_COL32(220, 80, 70, 255);
constexpr ImU32 kMultiSpecGrey = IM_COL32(170, 160, 200, 255);

void tankSign(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    // A heater shield: flat top, sides curving to a point
    const ImVec2 shield[] = {g(3.5f, 3), g(16.5f, 3), g(16.5f, 9), g(14.5f, 13.5f), g(10, 17.5f),
                             g(5.5f, 13.5f), g(3.5f, 9)};
    draw->AddConvexPolyFilled(shield, 7, colour);
}

void healerSign(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddRectFilled(g(7.5f, 2.5f), g(12.5f, 17.5f), colour, g(0.8f));
    draw->AddRectFilled(g(2.5f, 7.5f), g(17.5f, 12.5f), colour, g(0.8f));
}

void meleeSign(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    // A sword point up and to the right: blade, crossguard, grip
    const float w = std::fmax(1.4f, g(2.4f));
    draw->AddLine(g(7, 13), g(17, 3), colour, w);
    draw->AddLine(g(4.5f, 10.5f), g(9.5f, 15.5f), colour, w);
    draw->AddLine(g(6.5f, 13.5f), g(3, 17), colour, w);
}

void rangedSign(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    // An arrow in flight, up and to the right
    const float w = std::fmax(1.4f, g(2.0f));
    draw->AddLine(g(3.5f, 16.5f), g(14, 6), colour, w);
    draw->AddTriangleFilled(g(17, 3), g(11, 5), g(15, 9), colour);
    draw->AddLine(g(3.5f, 16.5f), g(3, 12.5f), colour, w);
    draw->AddLine(g(3.5f, 16.5f), g(7.5f, 17), colour, w);
}

}  // namespace

void RoleTank(ImDrawList* draw, ImVec2 topLeft, float size, ImU32) { tankSign(draw, topLeft, size, kTankBlue); }
void RoleHealer(ImDrawList* draw, ImVec2 topLeft, float size, ImU32) { healerSign(draw, topLeft, size, kHealerGreen); }
void RoleMelee(ImDrawList* draw, ImVec2 topLeft, float size, ImU32) { meleeSign(draw, topLeft, size, kDamageRed); }
void RoleRanged(ImDrawList* draw, ImVec2 topLeft, float size, ImU32) { rangedSign(draw, topLeft, size, kDamageRed); }

void RoleSign(ImDrawList* draw, RoleKind role, ImVec2 topLeft, float size, ImU32 colour) {
    switch (role) {
        case RoleKind::Tank: return tankSign(draw, topLeft, size, colour);
        case RoleKind::Healer: return healerSign(draw, topLeft, size, colour);
        case RoleKind::Melee: return meleeSign(draw, topLeft, size, colour);
        case RoleKind::Ranged: return rangedSign(draw, topLeft, size, colour);
    }
}

void RoleMultiSpec(ImDrawList* draw, ImVec2 topLeft, float size, ImU32) {
    const Grid g = grid(topLeft, size);
    // Two arrows passing each other: one player, more than one spec
    const float w = std::fmax(1.4f, g(2.0f));
    draw->AddLine(g(3, 7), g(14, 7), kMultiSpecGrey, w);
    draw->AddTriangleFilled(g(17.5f, 7), g(13, 3.5f), g(13, 10.5f), kMultiSpecGrey);
    draw->AddLine(g(6, 13), g(17, 13), kMultiSpecGrey, w);
    draw->AddTriangleFilled(g(2.5f, 13), g(7, 9.5f), g(7, 16.5f), kMultiSpecGrey);
}


// --- Raid markers and map shapes ---------------------------------------------------

namespace {

// The outline under a glyph, at least a pixel wide
float glyphEdge(float size) {
    return std::fmax(1.0f, size / 18.0f);
}

// A filled polygon with the dark glyph edge round it
void outlinedPoly(ImDrawList* draw, const ImVec2* points, int count, ImU32 fill, float edge, bool convex) {
    if (convex) draw->AddConvexPolyFilled(points, count, fill);
    else draw->AddConcavePolyFilled(points, count, fill);
    draw->AddPolyline(points, count, ImGui::GetColorU32(theme::GlyphOutline), ImDrawFlags_Closed, edge);
}

// The crescent on a unit circle: the outer circle's arc that lies outside a
// smaller circle set up and to the right, then back along the smaller
// circle's arc inside it. Built once; drawn scaled.
struct MoonPath {
    ImVec2 points[96];
    int count = 0;
};

const MoonPath& moonPath() {
    static const MoonPath path = [] {
        MoonPath p;
        const float outerR = 0.88f;
        const float innerR = 0.72f;
        const ImVec2 outerC(-0.06f, 0.0f);
        const ImVec2 innerC(0.38f, -0.16f);
        const auto dist = [](ImVec2 a, ImVec2 b) {
            return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
        };
        // The outer arc, starting just past where it leaves the inner circle,
        // so the points run in one piece round the left side
        int start = 0;
        for (int i = 0; i < 72; ++i) {
            const float a = static_cast<float>(i) * kPi / 36.0f;
            const float b = static_cast<float>((i + 71) % 72) * kPi / 36.0f;
            const ImVec2 here(outerC.x + outerR * std::cos(a), outerC.y + outerR * std::sin(a));
            const ImVec2 before(outerC.x + outerR * std::cos(b), outerC.y + outerR * std::sin(b));
            if (dist(here, innerC) > innerR && dist(before, innerC) <= innerR) {
                start = i;
                break;
            }
        }
        for (int k = 0; k < 72 && p.count < 48; ++k) {
            const float a = static_cast<float>((start + k) % 72) * kPi / 36.0f;
            const ImVec2 at(outerC.x + outerR * std::cos(a), outerC.y + outerR * std::sin(a));
            if (dist(at, innerC) <= innerR) break;
            p.points[p.count++] = at;
        }
        // Back along the inner arc, from where the outer one ended
        int innerStart = 0;
        float best = 1e9f;
        const ImVec2 last = p.points[p.count - 1];
        for (int i = 0; i < 72; ++i) {
            const float a = static_cast<float>(i) * kPi / 36.0f;
            const ImVec2 at(innerC.x + innerR * std::cos(a), innerC.y + innerR * std::sin(a));
            if (dist(at, last) < best) {
                best = dist(at, last);
                innerStart = i;
            }
        }
        for (int k = 0; k < 72 && p.count < 96; ++k) {
            const float a = static_cast<float>((innerStart - k + 72) % 72) * kPi / 36.0f;
            const ImVec2 at(innerC.x + innerR * std::cos(a), innerC.y + innerR * std::sin(a));
            if (dist(at, outerC) >= outerR) {
                if (k > 0) break;
                continue;
            }
            p.points[p.count++] = at;
        }
        return p;
    }();
    return path;
}

}  // namespace

static std::function<ImTextureID(theme::MarkerKind)> markerPictures;

void SetMarkerPictures(std::function<ImTextureID(theme::MarkerKind)> pictures) { markerPictures = std::move(pictures); }

void MarkerGlyph(ImDrawList* draw, ImVec2 centre, float size, theme::MarkerKind kind) {
    const float r = size * 0.5f;
    if (const ImTextureID picture = markerPictures ? markerPictures(kind) : ImTextureID{}) {
        draw->AddImage(picture, ImVec2(centre.x - r, centre.y - r), ImVec2(centre.x + r, centre.y + r), ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(IM_COL32_WHITE));
        return;
    }
    const float edge = glyphEdge(size);
    const ImU32 fill = ImGui::GetColorU32(theme::MarkerColour(kind));
    const ImU32 outline = ImGui::GetColorU32(theme::GlyphOutline);
    const ImU32 dark = IM_COL32(24, 24, 28, 255);
    const float cx = centre.x;
    const float cy = centre.y;
    switch (kind) {
        case theme::MarkerKind::Star: {
            ImVec2 points[10];
            for (int i = 0; i < 10; ++i) {
                const float rr = i % 2 == 0 ? r : r * 0.45f;
                const float a = -kPi * 0.5f + static_cast<float>(i) * kPi / 5.0f;
                points[i] = ImVec2(cx + rr * std::cos(a), cy + r * 0.06f + rr * std::sin(a));
            }
            outlinedPoly(draw, points, 10, fill, edge, false);
            break;
        }
        case theme::MarkerKind::Circle:
            draw->AddCircleFilled(centre, r * 0.86f, fill);
            draw->AddCircle(centre, r * 0.86f, outline, 0, edge);
            break;
        case theme::MarkerKind::Diamond: {
            const ImVec2 points[4] = {{cx, cy - r}, {cx + r * 0.72f, cy}, {cx, cy + r}, {cx - r * 0.72f, cy}};
            outlinedPoly(draw, points, 4, fill, edge, true);
            break;
        }
        case theme::MarkerKind::Triangle: {
            const ImVec2 points[3] = {{cx, cy - r * 0.9f}, {cx + r * 0.95f, cy + r * 0.8f},
                                      {cx - r * 0.95f, cy + r * 0.8f}};
            outlinedPoly(draw, points, 3, fill, edge, true);
            break;
        }
        case theme::MarkerKind::Moon: {
            const MoonPath& path = moonPath();
            ImVec2 points[96];
            for (int i = 0; i < path.count; ++i) {
                points[i] = ImVec2(cx + path.points[i].x * r, cy + path.points[i].y * r);
            }
            outlinedPoly(draw, points, path.count, fill, edge, false);
            break;
        }
        case theme::MarkerKind::Square: {
            const float half = r * 0.78f;
            draw->AddRectFilled(ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half), fill, edge);
            draw->AddRect(ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half), outline, edge, 0, edge);
            break;
        }
        case theme::MarkerKind::Cross: {
            const float half = r * 0.72f;
            const float wide = size * 5.5f / 18.0f;
            const float narrow = size * 3.6f / 18.0f;
            draw->AddLine(ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half), outline, wide);
            draw->AddLine(ImVec2(cx - half, cy + half), ImVec2(cx + half, cy - half), outline, wide);
            draw->AddLine(ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half), fill, narrow);
            draw->AddLine(ImVec2(cx - half, cy + half), ImVec2(cx + half, cy - half), fill, narrow);
            break;
        }
        case theme::MarkerKind::Skull:
        default: {
            const ImVec2 head(cx, cy - r * 0.12f);
            draw->AddCircleFilled(head, r * 0.74f, fill);
            draw->AddCircle(head, r * 0.74f, outline, 0, edge);
            draw->AddRectFilled(ImVec2(cx - r * 0.42f, cy + r * 0.3f), ImVec2(cx + r * 0.42f, cy + r * 0.82f), fill,
                                edge * 1.5f);
            draw->AddCircleFilled(ImVec2(cx - r * 0.3f, cy - r * 0.1f), r * 0.2f, dark);
            draw->AddCircleFilled(ImVec2(cx + r * 0.3f, cy - r * 0.1f), r * 0.2f, dark);
            for (float dx : {-0.2f, 0.0f, 0.2f}) {
                const float x = cx + r * dx;
                draw->AddRectFilled(ImVec2(x - edge * 0.5f, cy + r * 0.48f), ImVec2(x + edge * 0.5f, cy + r * 0.8f),
                                    dark);
            }
            break;
        }
    }
}

void ShapeGlyph(ImDrawList* draw, ImVec2 centre, float size, ShapeKind kind, ImU32 colour) {
    const float r = size * 0.5f;
    const float w = std::fmax(1.0f, size * 1.5f / 20.0f);
    ImVec4 tint = ImGui::ColorConvertU32ToFloat4(colour);
    tint.w *= 0.22f;
    const ImU32 fill = ImGui::ColorConvertFloat4ToU32(tint);
    const float cx = centre.x;
    const float cy = centre.y;
    switch (kind) {
        case ShapeKind::Circle:
            draw->AddCircleFilled(centre, r * 0.85f, fill);
            draw->AddCircle(centre, r * 0.85f, colour, 0, w);
            break;
        case ShapeKind::Rectangle: {
            const ImVec2 min(cx - r * 0.95f, cy - r * 0.55f);
            const ImVec2 max(cx + r * 0.95f, cy + r * 0.55f);
            draw->AddRectFilled(min, max, fill, w);
            draw->AddRect(min, max, colour, w, 0, w);
            break;
        }
        case ShapeKind::Cone: {
            // A wedge opening to the right from a point at the left
            ImVec2 points[14];
            const ImVec2 tip(cx - r * 0.85f, cy + r * 0.1f);
            points[0] = tip;
            for (int i = 0; i < 13; ++i) {
                const float a = (-32.0f + static_cast<float>(i) * 64.0f / 12.0f) * kPi / 180.0f;
                points[i + 1] = ImVec2(tip.x + r * 1.75f * std::cos(a), tip.y + r * 1.75f * std::sin(a));
            }
            draw->AddConvexPolyFilled(points, 14, fill);
            draw->AddPolyline(points, 14, colour, ImDrawFlags_Closed, w);
            break;
        }
        case ShapeKind::Star: {
            // Rays out from the centre, a dot where they meet
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * kPi / 4.0f;
                const ImVec2 dir(std::cos(a), std::sin(a));
                draw->AddLine(ImVec2(cx + dir.x * r * 0.32f, cy + dir.y * r * 0.32f),
                              ImVec2(cx + dir.x * r * 0.9f, cy + dir.y * r * 0.9f), colour, w);
            }
            draw->AddCircleFilled(centre, r * 0.18f, colour);
            break;
        }
        case ShapeKind::Donut: {
            // The ring between two circles filled, both edges drawn
            const float outer = r * 0.88f;
            const float inner = r * 0.45f;
            const float band = outer - inner;
            draw->AddCircle(centre, (outer + inner) * 0.5f, fill, 0, band);
            draw->AddCircle(centre, outer, colour, 0, w);
            draw->AddCircle(centre, inner, colour, 0, w);
            break;
        }
        case ShapeKind::Line:
        default:
            draw->AddLine(ImVec2(cx - r * 0.85f, cy + r * 0.6f), ImVec2(cx + r * 0.6f, cy - r * 0.45f), colour,
                          w * 2.0f);
            draw->AddTriangleFilled(ImVec2(cx + r * 0.95f, cy - r * 0.72f), ImVec2(cx + r * 0.25f, cy - r * 0.62f),
                                    ImVec2(cx + r * 0.72f, cy - r * 0.05f), colour);
            break;
    }
}

void ActorShapeGlyph(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour) {
    const float r = size * 0.5f;
    const float w = std::fmax(1.0f, size * 1.5f / 20.0f);
    ImVec4 tint = ImGui::ColorConvertU32ToFloat4(colour);
    tint.w *= 0.22f;
    const ImU32 fill = ImGui::ColorConvertFloat4ToU32(tint);
    const float cx = centre.x;
    const float cy = centre.y;
    const auto at = [&](float x, float y) { return ImVec2(cx + r * x, cy + r * y); };
    const auto shape = [&](const ImVec2* points, int count, bool convex) {
        if (convex) draw->AddConvexPolyFilled(points, count, fill);
        else draw->AddConcavePolyFilled(points, count, fill);
        draw->AddPolyline(points, count, colour, ImDrawFlags_Closed, w);
    };
    switch (kind) {
        case 0: {   // sphere: a disc with a highlight curve
            draw->AddCircleFilled(centre, r * 0.82f, fill);
            draw->AddCircle(centre, r * 0.82f, colour, 0, w);
            draw->AddEllipse(centre, ImVec2(r * 0.82f, r * 0.3f), colour, 0.0f, 0, w * 0.7f);
            break;
        }
        case 1: {   // cube: a front square and its top and side faces
            const ImVec2 front[4] = {at(-0.75f, -0.4f), at(0.4f, -0.4f), at(0.4f, 0.75f), at(-0.75f, 0.75f)};
            shape(front, 4, true);
            const ImVec2 top[4] = {at(-0.75f, -0.4f), at(-0.35f, -0.8f), at(0.8f, -0.8f), at(0.4f, -0.4f)};
            draw->AddPolyline(top, 4, colour, 0, w);
            const ImVec2 side[3] = {at(0.8f, -0.8f), at(0.8f, 0.35f), at(0.4f, 0.75f)};
            draw->AddPolyline(side, 3, colour, 0, w);
            break;
        }
        case 2: {   // shield
            const ImVec2 points[7] = {at(-0.7f, -0.8f), at(0.7f, -0.8f), at(0.7f, -0.1f), at(0.45f, 0.4f),
                                      at(0.0f, 0.85f), at(-0.45f, 0.4f), at(-0.7f, -0.1f)};
            shape(points, 7, true);
            break;
        }
        case 3: {   // cross
            const float a = 0.28f;
            const ImVec2 points[12] = {at(-a, -0.85f), at(a, -0.85f), at(a, -a), at(0.85f, -a), at(0.85f, a), at(a, a),
                                       at(a, 0.85f), at(-a, 0.85f), at(-a, a), at(-0.85f, a), at(-0.85f, -a),
                                       at(-a, -a)};
            shape(points, 12, false);
            break;
        }
        case 4: {   // sword: blade up and to the right, a guard and a grip
            const ImVec2 blade[5] = {at(-0.21f, 0.39f), at(-0.39f, 0.21f), at(0.51f, -0.69f), at(0.85f, -0.85f),
                                     at(0.69f, -0.51f)};
            shape(blade, 5, true);
            draw->AddLine(at(-0.62f, -0.02f), at(0.02f, 0.62f), colour, w * 1.4f);
            draw->AddLine(at(-0.3f, 0.3f), at(-0.78f, 0.78f), colour, w * 1.4f);
            break;
        }
        case 5: {   // bow: an arc, its string and an arrow across
            draw->PathArcTo(at(-0.55f, 0.0f), r * 1.1f, -kPi * 0.33f, kPi * 0.33f, 16);
            draw->PathStroke(colour, 0, w * 1.3f);
            draw->AddLine(at(0.0f, -0.92f), at(0.0f, 0.92f), colour, w * 0.7f);
            draw->AddLine(at(-0.75f, 0.0f), at(0.8f, 0.0f), colour, w);
            draw->AddTriangleFilled(at(0.95f, 0.0f), at(0.6f, -0.2f), at(0.6f, 0.2f), colour);
            break;
        }
        case 6: {   // cone: a point at the top over an elliptical base
            const ImVec2 points[3] = {at(0.0f, -0.9f), at(0.75f, 0.6f), at(-0.75f, 0.6f)};
            shape(points, 3, true);
            draw->AddEllipse(at(0.0f, 0.6f), ImVec2(r * 0.75f, r * 0.22f), colour, 0.0f, 0, w);
            break;
        }
        case 7: {   // cylinder: two ellipses joined at their sides
            const ImVec2 body[4] = {at(-0.62f, -0.6f), at(0.62f, -0.6f), at(0.62f, 0.6f), at(-0.62f, 0.6f)};
            draw->AddConvexPolyFilled(body, 4, fill);
            draw->AddLine(body[0], body[3], colour, w);
            draw->AddLine(body[1], body[2], colour, w);
            draw->AddEllipse(at(0.0f, -0.6f), ImVec2(r * 0.62f, r * 0.24f), colour, 0.0f, 0, w);
            ImVec2 bottom[13];
            for (int i = 0; i <= 12; ++i) {
                const float a = static_cast<float>(i) * kPi / 12.0f;
                bottom[i] = ImVec2(cx + std::cos(a) * r * 0.62f, cy + r * 0.6f + std::sin(a) * r * 0.24f);
            }
            draw->AddPolyline(bottom, 13, colour, 0, w);
            break;
        }
        case 8: {   // diamond: two pyramids base to base
            const ImVec2 points[4] = {at(0.0f, -0.9f), at(0.7f, 0.0f), at(0.0f, 0.9f), at(-0.7f, 0.0f)};
            shape(points, 4, true);
            draw->AddLine(points[1], points[3], colour, w * 0.7f);
            break;
        }
        case 9: {   // pyramid: a triangle with its far edge
            const ImVec2 points[3] = {at(0.0f, -0.85f), at(0.85f, 0.7f), at(-0.85f, 0.7f)};
            shape(points, 3, true);
            draw->AddLine(points[0], at(0.2f, 0.7f), colour, w * 0.7f);
            break;
        }
        case 10: {  // star
            ImVec2 points[10];
            starPoints(at(0.0f, 0.06f), r * 0.92f, 0.45f, points);
            shape(points, 10, false);
            break;
        }
        case 11:
        default: {  // class icon: a disc with a smaller mark in it
            draw->AddCircleFilled(centre, r * 0.82f, fill);
            draw->AddCircle(centre, r * 0.82f, colour, 0, w);
            const ImVec2 mark[4] = {at(0.0f, -0.42f), at(0.36f, 0.0f), at(0.0f, 0.42f), at(-0.36f, 0.0f)};
            draw->AddConvexPolyFilled(mark, 4, colour);
            break;
        }
    }
}

// A warning triangle with a "!" cut into it
void Warning(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour) {
    const Grid g = grid(topLeft, size);
    draw->AddTriangleFilled(g(10, 2), g(19, 18), g(1, 18), colour);
    const ImU32 cut = IM_COL32(20, 20, 24, 255);
    draw->AddRectFilled(g(9, 7.5f), g(11, 13), cut, g(0.6f));
    draw->AddCircleFilled(g(10, 15.3f), g(1.2f), cut);
}

}}  // namespace awlui::icons
