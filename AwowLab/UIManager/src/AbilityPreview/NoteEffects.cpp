#include "AbilityPreview/NoteEffects.h"
#include "AbilityPreview/BossPreviewScreen.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "Camera/Camera3D.h"
#include "Core/CurrentEncounter.h"
#include "Core/ErrorLogger.h"
#include "GameFiles/ArtExtractor.h"
#include <algorithm>
#include <filesystem>
#include <iterator>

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
    bodies_.clear();
    live_.clear();
    plays_.clear();
    planned_.clear();
    renderer_.cleanup();
    triedRenderer_ = rendererReady_ = false;
    device_ = VK_NULL_HANDLE;
}

void NoteEffects::letGo() {
    encounter_ = 0;
    bodies_.clear();
    looks_ = {};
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
    pack_.enlarge([](uint32_t display) { return serverScales().of(display); });
    game_files::Recipe recipe;     // the one the pack was made from
    if (havePack_ && recipe.load(BossPreviewScreen::recipeFolder() / (std::to_string(id) + ".awrc"))) {
        looks_ = CreatureLooks(pack_, recipe.creatures());
    }
    return havePack_;
}

bool NoteEffects::placeEnemy(std::string_view plainModel, std::string_view name, float x, float y, float yaw,
                             float scale, float ofGameSize) {
    if (device_ == VK_NULL_HANDLE || !loadPack()) return false;
    const Caster* look = looks_.find(plainModel, name);
    if (!look || !readyToDraw()) return false;
    auto body = std::ranges::find_if(bodies_, [&](const Body& b) { return b.look == look && !b.placed; });
    if (body == bodies_.end()) {
        Body b{look, std::make_unique<EffectScene>()};
        if (!b.scene->openBody(pack_, *look) || !renderer_.prepare(pack_, *b.scene)) b.scene.reset();
        if (b.scene) b.size = plainSize(*pack_.model(look->model));
        bodies_.push_back(std::move(b));
        body = std::prev(bodies_.end());
    }
    if (!body->scene) return false;
    body->scene->moveBody({x, y, 0.0f}, yaw, ofGameSize > 0.0f ? look->scale * ofGameSize : body->size * scale);
    body->placed = true;
    return true;
}

void NoteEffects::drawEnemies(VkCommandBuffer cmd, VkExtent2D extent, Camera3D& camera) {
    if (extent.height == 0) return;
    const Camera view = cameraOf(camera, static_cast<float>(extent.width) / static_cast<float>(extent.height));
    std::vector<const EffectScene*> scenes;
    for (Body& b : bodies_) {
        if (!b.placed) continue;
        b.placed = false;
        b.scene->seek(0, view);
        scenes.push_back(b.scene.get());
    }
    if (!scenes.empty()) renderer_.recordInto(cmd, enemySlot_++ % 2, extent, scenes, view);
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
    renderer_.recordInto(cmd, 2 + slot_++ % 2, extent, scenes, view);
}

}  // namespace ability_preview
