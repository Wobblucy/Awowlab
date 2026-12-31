#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

class AnnotationManager;
class Camera3D;
class SpellIconLoader;

// The spell's icon on every automatic map note, so a shape says which ability
// it is. Pointing at one names it.
class NoteIconOverlay {
public:
    static bool shown();
    static void setShown(bool shown);

    static void render(const AnnotationManager& notes, Camera3D& camera, SpellIconLoader& icons, int32_t now,
                       const std::function<void(uint32_t spell)>& tip = {});   // instead of its name

    // The raid's markers, as the game shows them: floating over their spot
    static void renderMarkers(const AnnotationManager& notes, Camera3D& camera, int32_t now, ImDrawList* draw, ImVec2 screen);

    // Where the first icon was drawn last frame, for the UI captures
    static std::optional<std::pair<float, float>> pointForCapture();
};
