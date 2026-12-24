#include "AbilityPreview/NoteEffects.h"
#include "AbilityPreview/BossPreviewScreen.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "Camera/Camera3D.h"
#include "Core/CurrentEncounter.h"
#include "Core/ErrorLogger.h"
#include <algorithm>
#include <filesystem>

namespace ability_preview {

namespace {

constexpr size_t kMostAtOnce = 24;
// Warcraft Logs adds this to the encounters of a test realm or beta
constexpr uint32_t kTestRealmEncounters = 50000;

Camera cameraOf(Camera3D& from, float aspect) {
    Camera c;
    from.getViewMatrix(c.view.data());
    from.getProjectionMatrix(c.projection.data(), aspect);
    const Mat4& v = c.view;
    c.right = {v[0], v[4], v[8]};
    c.up = {v[1], v[5], v[9]};
    c.back = {v[2], v[6], v[10]};
    for (int k = 0; k < 3; ++k) c.eye[k] = -(c.right[k] * v[12] + c.up[k] * v[13] + c.back[k] * v[14]);
    return c;
}

}  // namespace

void NoteEffects::setUp(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, VkCommandPool commandPool,
                        VkRenderPass pass, bool srgbTarget) {
    physicalDevice_ = physicalDevice;
    device_ = device;
    queue_ = queue;
    commandPool_ = commandPool;
    pass_ = pass;
    srgbTarget_ = srgbTarget;
}

void NoteEffects::cleanup() {
    live_.clear();
    plays_.clear();
    planned_.clear();
    renderer_.cleanup();
    triedRenderer_ = rendererReady_ = false;
    device_ = VK_NULL_HANDLE;
}

void NoteEffects::letGo() {
    encounter_ = 0;
    live_.clear();
    plays_.clear();
    planned_.clear();
    if (rendererReady_) renderer_.clear();
    pack_ = PreviewPack{};
    havePack_ = false;
}

bool NoteEffects::loadPack() {
    uint32_t id = CurrentEncounter::instance().getId();
    if (id > kTestRealmEncounters) id -= kTestRealmEncounters;
    if (id == encounter_) return havePack_;
    letGo();
    encounter_ = id;
    if (id == 0) return false;

    const std::filesystem::path path = BossPreviewScreen::packFolder() / (std::to_string(id) + ".awap");
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return false;
    havePack_ = pack_.load(path.string());
    if (!havePack_) AWOW_LOG_ERROR("PREVIEW", "Could not read " + path.string());
    return havePack_;
}

bool NoteEffects::canPlay(const AutoAnnotationTrigger& note) {
    return device_ != VK_NULL_HANDLE && loadPack() && ability_preview::canPlay(pack_, note);
}

bool NoteEffects::readyToDraw() {
    if (!triedRenderer_) {
        triedRenderer_ = true;
        rendererReady_ = renderer_.initializeInto(physicalDevice_, device_, queue_, commandPool_, srgbTarget_, pass_);
    }
    return rendererReady_;
}

void NoteEffects::plan() {
    std::string now = std::to_string(notes_->cacheGeneration());
    for (const AutoAnnotationTrigger& note : notes_->getTriggers()) {
        now += ',' + std::to_string(note.id) + (note.enabled ? '+' : '-') + std::to_string(static_cast<int>(note.drawAs));
    }
    if (now == planned_) return;
    planned_ = std::move(now);
    live_.clear();
    plays_ = notePlays(pack_, notes_->getTriggers(), notes_->getCachedEvents());
}

void NoteEffects::draw(VkCommandBuffer cmd, VkExtent2D extent, Camera3D& camera, int32_t nowMs) {
    if (device_ == VK_NULL_HANDLE || extent.height == 0) return;
    const auto wanted = [](const AutoAnnotationTrigger& n) { return n.enabled && n.drawAs != NoteDrawAs::Shape; };
    if (!notes_ || !notes_->isCacheValid() || std::ranges::none_of(notes_->getTriggers(), wanted) || !loadPack() ||
        !readyToDraw()) {
        live_.clear();
        return;
    }
    plan();

    std::erase_if(live_, [&](const Live& l) { return nowMs < l.play->startMs || nowMs > l.play->endMs; });
    for (const NotePlay& play : plays_) {
        if (play.startMs > nowMs) break;
        if (play.endMs < nowMs || live_.size() >= kMostAtOnce) continue;
        if (std::ranges::any_of(live_, [&](const Live& l) { return l.play == &play; })) continue;
        Live l{&play, std::make_unique<EffectScene>()};
        // Kept even when empty, so it is only tried once
        if (l.scene->openOnMap(pack_, *play.ability, play.stage)) renderer_.prepare(pack_, *l.scene);
        live_.push_back(std::move(l));
    }
    if (live_.empty()) return;

    const Camera view = cameraOf(camera, static_cast<float>(extent.width) / static_cast<float>(extent.height));
    std::vector<const EffectScene*> scenes;
    for (const Live& l : live_) {
        if (l.scene->instances().empty()) continue;
        l.scene->seek(nowMs - l.play->startMs, view);
        scenes.push_back(l.scene.get());
    }
    // Two frames are in flight, and this runs at most once in each
    renderer_.recordInto(cmd, slot_++ % 2, extent, scenes, view);
}

}  // namespace ability_preview
