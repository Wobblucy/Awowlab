#pragma once

#include <functional>
#include <imgui.h>
#include "AwlUI/Theme.h"

// Small line icons drawn with the draw list, so they need no texture or font
// glyphs. Each draws inside a square of `size` pixels at `topLeft`, designed
// on a 20px grid and scaled from there.
namespace awlui {

using IconFn = void (*)(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);

namespace icons {

void Folder(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Link(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Snapshot(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Clock(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Play(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Compare(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Monitor(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Box(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Globe(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Gear(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void External(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void ChevronDown(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void ChevronUp(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Close(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void ChevronRight(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void ChevronLeft(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void More(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Check(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Filter(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// Two sheets, one over the other
void Copy(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Plus(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// A pencil, for editing
void Edit(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// A bin, for deleting
void Trash(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// An arrow turning back, and one turning forward
void Undo(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void Redo(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// A five-pointed star, outlined (not a favourite) and filled (a favourite)
void Star(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void StarFilled(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// Six dots in two columns, for a handle that moves a window
void Grip(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// A balance, for mob weights
void Weights(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// Three spans on a line split by ticks, for the phase editor
void Phases(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// A pin, for kept lists and saved slots
void Pin(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);

// The AwowLab mark: an outlined hexagon with three spokes, around `centre`
void Mark(ImDrawList* draw, ImVec2 centre, float radius, ImU32 colour);
// On the current window
void Mark(ImVec2 centre, float radius, ImVec4 colour);

// Group roles as the game's symbols in its role colours: a blue shield, a
// green cross, a red sword. They draw in their own colours; `colour` is
// ignored. Ranged (an arrow) splits the game's single damage symbol, and
// multi-spec (a player seen in more than one spec) has none in the game.
void RoleTank(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void RoleHealer(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void RoleMelee(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void RoleRanged(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
void RoleMultiSpec(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);
// The same signs in `colour`, for on top of another one such as a class's
enum class RoleKind : unsigned char { Tank, Healer, Melee, Ranged };
void RoleSign(ImDrawList* draw, RoleKind role, ImVec2 topLeft, float size, ImU32 colour);

// A triangle with "!" in it, for warnings
void Warning(ImDrawList* draw, ImVec2 topLeft, float size, ImU32 colour);

// A raid marker as the game shows it, `size` across, centred on `centre`,
// in its own colour with a dark edge
void MarkerGlyph(ImDrawList* draw, ImVec2 centre, float size, theme::MarkerKind kind);
// The game's own picture of a marker, or none while there isn't one: then it is drawn
void SetMarkerPictures(std::function<ImTextureID(theme::MarkerKind)> pictures);

// The shapes a map note can be, outlined in `colour` with a light fill; in
// the order of AnnotationShape
enum class ShapeKind : unsigned char { Circle, Rectangle, Cone, Line, Star, Donut, Count };
void ShapeGlyph(ImDrawList* draw, ImVec2 centre, float size, ShapeKind kind, ImU32 colour);

// The twelve shapes an actor can be drawn as, in ActorShape's order:
// sphere, cube, shield, cross, sword, bow, cone, cylinder, diamond, pyramid,
// star, and the class icon (a disc with a mark). Outlined in `colour` with a
// light fill, like ShapeGlyph.
inline constexpr int ActorShapeCount = 12;
void ActorShapeGlyph(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour);

}  // namespace icons
}  // namespace awlui
