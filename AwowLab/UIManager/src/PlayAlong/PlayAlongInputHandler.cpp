#include "PlayAlong/PlayAlongInputHandler.h"
#include "AwlUI/Layout.h"

namespace PlayAlong {

CloneInputState PlayAlongInputHandler::processInput() {
    CloneInputState state;
    // Typing, not "the UI has the keyboard": that stays set while any of the
    // replay's panels has focus
    const bool typing = awlui::Typing();
    const bool mouseOnUi = awlui::MouseOnUi();

    escapePressed_ = false;
    spacePressed_ = false;
    snapToPlayerPressed_ = false;
    cameraInput_ = CameraInput{};

    // Esc always works to exit, whatever has focus
    escapePressed_ = awlui::SceneKeyPressed(ImGuiKey_Escape);

    if (!typing) {
        // WASD movement (relative to camera direction)
        state.forward = awlui::SceneKeyHeld(ImGuiKey_W);
        state.backward = awlui::SceneKeyHeld(ImGuiKey_S);
        state.strafeLeft = awlui::SceneKeyHeld(ImGuiKey_A);
        state.strafeRight = awlui::SceneKeyHeld(ImGuiKey_D);

        spacePressed_ = awlui::SceneKeyPressed(ImGuiKey_Space);

        snapToPlayerPressed_ = awlui::SceneKeyPressed(ImGuiKey_RightShift);
    }

    if (!mouseOnUi) {
        if (awlui::MouseDown(awlui::MouseButton::Right)) {
            if (!rightMouseDown_) {
                rightMouseDown_ = true;
            }
            cameraInput_.isRotating = true;
            const ImVec2 moved = awlui::MouseMoved();
            cameraInput_.yawDelta = -moved.x * 0.005f;
            cameraInput_.pitchDelta = moved.y * 0.005f;  // Inverted for natural feel
        } else {
            rightMouseDown_ = false;
            cameraInput_.isRotating = false;
        }

        if (const float wheel = awlui::MouseWheel(); wheel != 0.0f) {
            cameraInput_.zoomDelta = -wheel * 5.0f;
        }
    }

    return state;
}

} // namespace PlayAlong
