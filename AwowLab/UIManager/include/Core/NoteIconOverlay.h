#pragma once

#include <cstdint>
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

    static void render(const AnnotationManager& notes, Camera3D& camera, SpellIconLoader& icons, int32_t now);

    // Where the first icon was drawn last frame, for the UI captures
    static std::optional<std::pair<float, float>> pointForCapture();
};
