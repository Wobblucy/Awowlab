#pragma once
#include "Core/Plan/FightPlan.h"
#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanLinks.h"
#include "AwlUI/Text.h"
#include "imgui.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// How the planner draws people: the same on the map, in its panel and on its start page
namespace planner {

inline constexpr float kPlayerYards = 1.35f;   // how big a disc is on the floor, where there is room
inline constexpr float kAround = 8.0f;         // yards of floor to see around everybody

// A disc in their class's colour with the sign of what their spec does
void drawPlayer(ImDrawList* draw, ImVec2 centre, float radius, uint16_t spec, float alpha = 1.0f);
// Where somebody goes whom nobody has picked yet
void drawTooFar(ImDrawList* draw, ImVec2 centre, float scale);   // somebody can't be there in time
void drawOpenSpot(ImDrawList* draw, ImVec2 centre, float radius, const char* number, float alpha = 1.0f);
// Around somebody who is only an example
void drawDashedRing(ImDrawList* draw, ImVec2 centre, float radius, ImVec4 colour, float thickness);
void drawDashedPill(ImDrawList* draw, ImVec2 min, ImVec2 max, ImVec4 colour, float thickness);
void drawDashedLine(ImDrawList* draw, ImVec2 from, ImVec2 to, ImVec4 colour, float thickness);
// The way somebody goes, dashed, with a head where it ends
void drawWay(ImDrawList* draw, ImVec2 from, ImVec2 to, ImVec4 colour);
// Text on a plate of its own, in the middle of `centre`
void drawPlate(ImDrawList* draw, ImVec2 centre, const char* text, ImVec4 colour);
// Text in the middle of `centre`, with a dark edge so it can be read on any floor
void drawMapText(ImDrawList* draw, ImVec2 centre, const char* text, ImVec4 colour);
float mapTextWidth(const char* text);
// An awlui::IconFn: people close together
void peopleSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour);

// Beside a place that comes from a log and nobody has looked at yet
void drawRoughSign(ImDrawList* draw, ImVec2 centre, float radius, ImVec4 colour);
const char* kindLabel(fight_plan::Does does);   // "Debuff"
const char* kindTip(fight_plan::Does does);     // when somebody has to be there

// The raid's markers on the floor at that moment, each as big as its circle is in the game where there is room
void drawMarkers(ImDrawList* draw, const fight_plan::FightPlan& plan, double seconds, const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen, float alpha = 1.0f);
void drawMarker(ImDrawList* draw, ImVec2 centre, float radius, fight_plan::WorldMarker::Is is, float alpha = 1.0f);
float markerRadius(float perYard);
const char* markerName(fight_plan::WorldMarker::Is is);

// The lines between linked people: red where two cross, blue where all is well. A cross marks each spot, for those who
// don't tell the colours apart. `seen`: where a place is on the screen, if it is.
void drawRings(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, const std::vector<fight_plan::Ring>& rings, double seconds,
               const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen, const std::function<float(const fight_plan::Ring&)>& alpha);

// The part of the floor that casts hit, green where it is the only safe one, and a ring around each player they hit
void drawAreas(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, double seconds,
               const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen);

// Who stands together while it matters, with how many they are: green when that number is fine, red when it isn't
void drawCrowds(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, double seconds,
                const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen);

// Over a pull: where the plan wants whoever has something to do now, and once it was due, whether they were there
void drawWanted(ImDrawList* draw, const fight_plan::FightPlan& plan, const fight_plan::PlanSheet& sheet, const fight_plan::PullSketch& pull, const fight_plan::PlanCheck& check,
                double seconds, const std::function<std::optional<ImVec2>(fight_plan::Spot)>& seen);

// Text in the middle of a row so high, cut to `most`
void textIn(ImVec2 at, float height, awlui::TextRole role, const char* text, ImVec4 colour, float most = 0.0f);

ImVec4 nameColour(uint16_t spec);        // of their class, light enough to read
ImU32 faded(ImVec4 colour, float alpha);
std::string clockOf(double seconds);     // "1:04.5"

}  // namespace planner
