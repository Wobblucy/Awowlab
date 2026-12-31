#include "Core/NoteIconOverlay.h"

#include "AnnotationManager/include/AnnotationManager.h"
#include "AnnotationManager/include/AnnotationMotionCalculator.h"
#include "AnnotationManager/include/NoteIconPlacement.h"
#include "AwlUI/Components.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "Camera/Camera3D.h"
#include "Core/SpellNameDatabase.h"
#include "Core/UnifiedSettings.h"
#include "UI/SpellIconLoader.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

constexpr float kIconSize = 26.0f;
constexpr float kCrowdedSize = 18.0f;
constexpr int kCrowd = 6;             // more notes of one spell than this and their icons shrink
constexpr float kFrame = 2.0f;

struct Mark {
    uint32_t spellId = 0;
    ImVec2 at;
    float fade = 1.0f;
};

std::optional<std::pair<float, float>> firstDrawn;

}  // namespace

bool NoteIconOverlay::shown() { return SettingsCache::instance().get().noteIcons; }

void NoteIconOverlay::setShown(bool shown) {
    auto& cache = SettingsCache::instance();
    if (cache.get().noteIcons == shown) return;
    cache.get().noteIcons = shown;
    cache.markDirty();
}

std::optional<std::pair<float, float>> NoteIconOverlay::pointForCapture() { return firstDrawn; }

void NoteIconOverlay::render(const AnnotationManager& notes, Camera3D& camera, SpellIconLoader& icons, int32_t now,
                             const std::function<void(uint32_t spell)>& tip) {
    firstDrawn.reset();
    if (!shown()) return;
    const std::vector<const Annotation*> visible = notes.getVisibleAnnotations(now);
    if (visible.empty()) return;

    // The way to the viewer along the floor: down the screen
    float view[16];
    camera.getViewMatrix(view);
    float towardX = -view[1];
    float towardY = -view[5];
    if (const float length = std::hypot(towardX, towardY); length > 0.001f) {
        towardX /= length;
        towardY /= length;
    } else {
        towardX = 0.0f;
        towardY = -1.0f;
    }

    const ImVec2 screen = awlui::DisplaySize();
    std::vector<Mark> marks;
    std::unordered_map<uint32_t, int> counts;
    for (const Annotation* note : visible) {
        if (note->spellId == 0) continue;
        const float fade = note->getFadeAtTime(now);
        const MotionState motion = AnnotationMotionCalculator::calculate(*note, now);
        if (fade < 0.05f || !motion.visible) continue;
        const auto [x, y] = map_notes::iconSpot(*note, motion, towardX, towardY);
        auto at = camera.worldToScreen(x, y, 0.0f, screen.x, screen.y);
        // Its near edge can be out of the picture while its middle isn't
        if (!at.visible) at = camera.worldToScreen(motion.posX, motion.posY, 0.0f, screen.x, screen.y);
        if (!at.visible) continue;
        marks.push_back({note->spellId, ImVec2(at.x, at.y), fade});
        ++counts[note->spellId];
    }

    ImDrawList* draw = awlui::SceneDrawList();
    const float s = awlui::Scale();
    std::vector<std::pair<const Mark*, float>> drawn;
    for (Mark& mark : marks) {
        const float size = (counts[mark.spellId] > kCrowd ? kCrowdedSize : kIconSize) * s;
        // Two of one spell on top of each other need one icon; another
        // spell's stands beside it
        bool same = false;
        for (int moves = 0; moves < 4; ++moves) {
            const auto hit = std::find_if(drawn.begin(), drawn.end(), [&](const auto& other) {
                const float apart = (size + other.second) * 0.5f;
                return std::abs(other.first->at.x - mark.at.x) < apart && std::abs(other.first->at.y - mark.at.y) < apart;
            });
            if (hit == drawn.end()) break;
            if (hit->first->spellId == mark.spellId) {
                same = true;
                break;
            }
            mark.at.x = hit->first->at.x + (size + hit->second) * 0.5f + 3.0f * s;
        }
        if (same) continue;
        drawn.emplace_back(&mark, size);
        if (!firstDrawn) firstDrawn = {mark.at.x, mark.at.y};

        const ImVec2 min(mark.at.x - size * 0.5f, mark.at.y - size * 0.5f);
        const ImVec2 max(min.x + size, min.y + size);
        const float frame = kFrame * s;
        draw->AddRectFilled(ImVec2(min.x - frame, min.y - frame), ImVec2(max.x + frame, max.y + frame),
                            IM_COL32(10, 10, 14, static_cast<int>(mark.fade * 255.0f)), 4.0f * s);
        const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(mark.fade * 255.0f));
        draw->AddImageRounded(icons.getSpellIcon(mark.spellId), min, max, ImVec2(0, 0), ImVec2(1, 1), tint, 3.0f * s);
    }

    // Last drawn is on top
    if (awlui::MouseOverAnyWindow()) return;
    const ImVec2 mouse = awlui::MousePos();
    for (auto it = drawn.rbegin(); it != drawn.rend(); ++it) {
        const float reach = it->second * 0.5f + kFrame * s;
        if (std::abs(mouse.x - it->first->at.x) > reach || std::abs(mouse.y - it->first->at.y) > reach) continue;
        if (tip) {
            tip(it->first->spellId);
            break;
        }
        const char* name = SPELL_NAME(it->first->spellId);
        awlui::ShowTooltip(name && name[0] ? name : std::to_string(it->first->spellId).c_str());
        break;
    }
}

void NoteIconOverlay::renderMarkers(const AnnotationManager& notes, Camera3D& camera, int32_t now, ImDrawList* draw, ImVec2 screen) {
    constexpr float kYards = 3.0f, kSmallest = 18.0f;
    float view[16];
    camera.getViewMatrix(view);
    struct Floating {
        const Annotation* note;
        ImVec2 at;
        float size;
    };
    std::vector<Floating> all;
    for (const Annotation* note : notes.getVisibleAnnotations(now)) {
        if (note->worldMarkerType == WorldMarkerType::None || note->drawnAsEffect) continue;
        const auto at = camera.worldToScreen(note->currentX, note->currentY, note->markerHeight, screen.x, screen.y);
        // A yard to the right, as the camera sees it
        const auto beside = camera.worldToScreen(note->currentX + view[0], note->currentY + view[4], note->markerHeight + view[8], screen.x, screen.y);
        if (!at.visible || !beside.inFront) continue;
        all.push_back({note, ImVec2(at.x, at.y), (std::max)(std::hypot(beside.x - at.x, beside.y - at.y) * kYards, kSmallest * awlui::Scale())});
    }
    // The nearer ones over those behind them
    std::ranges::stable_sort(all, {}, &Floating::size);
    for (const Floating& one : all) {
        awlui::icons::MarkerGlyph(draw, one.at, one.size, static_cast<awlui::theme::MarkerKind>(static_cast<int>(one.note->worldMarkerType) - 1));
    }
}
