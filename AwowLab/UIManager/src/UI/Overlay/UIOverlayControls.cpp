#include "UI/Overlay/UIOverlayControls.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"

bool UIOverlayControls::renderLockToggle(bool isLocked, std::function<void(bool)> onToggle,
                                          int outScreenRect[4]) {
    // Locked = mouse passes through to WoW; we highlight this as the
    // "danger" state because it's how the user makes the overlay
    // unclickable. Unlocked = Ghost (subtle) since it's the default.
    const char* label = isLocked ? L("overlay.locked") : L("overlay.unlocked");
    const auto variant = isLocked
        ? awlui::ButtonVariant::Danger
        : awlui::ButtonVariant::Ghost;
    bool clicked = awlui::Button(label, variant, awlui::ButtonSize::Sm);

    if (outScreenRect) {
        // Overlay coords - caller adds window position for
        // screen-absolute WM_NCHITTEST math.
        ImVec2 rmin = awlui::LastItemMin();
        ImVec2 rmax = awlui::LastItemMax();
        outScreenRect[0] = static_cast<int>(rmin.x);
        outScreenRect[1] = static_cast<int>(rmin.y);
        outScreenRect[2] = static_cast<int>(rmax.x);
        outScreenRect[3] = static_cast<int>(rmax.y);
    }

    awlui::ItemTooltip(isLocked ? L("overlay.locked_tip") : L("overlay.unlocked_tip"));

    if (clicked && onToggle) {
        onToggle(!isLocked);
    }
    return clicked;
}
