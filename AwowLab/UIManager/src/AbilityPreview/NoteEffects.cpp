#include "AbilityPreview/NoteEffects.h"
#include "AbilityPreview/BossPreviewScreen.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "Camera/Camera3D.h"
#include "Core/CurrentEncounter.h"
#include "Core/ErrorLogger.h"
#include "Core/LocalizationManager.h"
#include "Core/StringInterner.h"
#include "Database/CombatDatabase.h"
#include "Database/DeathDatabase.h"
#include "Database/SpellCastDatabase.h"
#include "GameFiles/ArtExtractor.h"
#include "Rendering/SceneRenderer3D.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <utility>

namespace ability_preview {

namespace {

constexpr size_t kMostAtOnce = 120;               // a debuff on the whole raid is twenty on its own
constexpr float kSameSpot = 2.0f;                // yards; an effect starting this close to an enemy is its own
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
    if (pack_.madeByOlder()) {
        AWOW_LOG_ERROR("PREVIEW", L("preview.older_art"));     // a warning would only reach the log
    } else if (!havePack_) {
        AWOW_LOG_ERROR("PREVIEW", "Could not read " + path.string());
    }
    pack_.enlarge([](uint32_t display) { return serverScales().of(display); });
    game_files::Recipe recipe;     // the one the pack was made from
    if (havePack_ && recipe.load(BossPreviewScreen::recipeFolder() / (std::to_string(id) + ".awrc"))) {
        looks_ = CreatureLooks(pack_, recipe.creatures());
    }
    return havePack_;
}

void NoteEffects::setPull(const Pull& pull) {
    if (pull.number != pull_.number) {
        for (Body& b : bodies_) b.guid.clear();
    }
    const bool changed = pull.version != pull_.version;
    pull_ = pull;
    if (!changed) return;
    // The same enemies, who may do something else now
    for (Body& b : bodies_) {
        if (b.scene && !b.guid.empty()) b.motion = motionOf(*b.look, b.guid);
    }
}

CreatureMotion NoteEffects::motionOf(const Caster& look, std::string_view guid) const {
    std::vector<Cast> casts;
    if (pull_.casts) {
        const auto& all = pull_.casts->getAllActorCasts();
        if (const auto own = all.find(std::string(guid)); own != all.end()) {
            for (const SpellCastEvent& c : own->second) {
                casts.push_back({c.spell_id, c.is_instant() ? c.end_timestamp_ms : c.start_timestamp_ms, c.end_timestamp_ms, !c.cancelled});
            }
        }
    }
    // Warcraft Logs has a cast for every swing, the game's own log only what they hit for
    const ActorMap* actors = pull_.damage ? pull_.damage->getActorMap() : nullptr;
    if (actors && std::ranges::find(casts, kMelee, &Cast::spell) == casts.end()) {
        if (const auto own = actors->find(guidInterner().find(guid)); own != actors->end()) {
            for (const auto& hit : own->second.damage_dealt_table) {
                if (hit.flags & CombatEventFlags::IsSwing) casts.push_back({kMelee, hit.timestamp_ms, hit.timestamp_ms, true});
            }
        }
    }
    return {*pack_.model(look.model), look.acts, std::move(casts)};
}

// Its own from the frame before, or one nobody has used since
NoteEffects::Body* NoteEffects::bodyFor(const Caster& look, std::string_view guid) {
    auto body = std::ranges::find_if(bodies_, [&](const Body& b) { return b.look == &look && b.guid == guid && b.frame != frame_; });
    if (body != bodies_.end()) return &*body;
    body = std::ranges::find_if(bodies_, [&](const Body& b) { return b.look == &look && b.frame + 1 < frame_; });
    if (body == bodies_.end()) {
        Body b;
        b.look = &look;
        b.scene = std::make_unique<EffectScene>();
        if (!b.scene->openBody(pack_, look) || !renderer_.prepare(pack_, *b.scene)) b.scene.reset();
        if (b.scene) b.top = std::max(reachOf(*pack_.model(look.model)).high[2], 0.1f);
        bodies_.push_back(std::move(b));
        body = std::prev(bodies_.end());
    }
    body->guid = guid;
    if (body->scene) body->motion = motionOf(look, guid);
    return &*body;
}

const NoteEffects::Chosen* NoteEffects::chosenNow(std::string_view guid) const {
    if (chosen_.empty()) return nullptr;
    const auto own = chosen_.find(std::string(guid));
    if (own == chosen_.end()) return nullptr;
    const auto next = std::ranges::upper_bound(own->second, pull_.nowMs, {}, &Chosen::fromMs);
    return next == own->second.begin() ? nullptr : &*std::prev(next);
}

const Caster* NoteEffects::lookOf(uint32_t display) const {
    const auto look = std::ranges::find_if(pack_.casters(), [&](const Caster& c) { return c.model == (kCreature | display) && !c.standsIn; });
    return look == pack_.casters().end() ? nullptr : &*look;
}

std::vector<NoteEffects::Choice> NoteEffects::choices() {
    std::vector<Choice> all;
    if (!loadPack()) return all;
    for (const Caster& c : pack_.casters()) {
        const Model* model = pack_.model(c.model);
        if (c.standsIn || !model || !isCreature(c.model)) continue;
        const uint32_t display = c.model - kCreature;
        if (!std::ranges::contains(all, display, &Choice::display)) all.push_back({c.name, display, reachOf(*model).high[2] * c.scale});
    }
    return all;
}

float NoteEffects::placeEnemy(const EnemyPlace& enemy) {
    if (device_ == VK_NULL_HANDLE || !loadPack()) return 0.0f;
    const Chosen* chosen = chosenNow(enemy.guid);
    const Caster* look = chosen ? lookOf(chosen->display) : nullptr;
    if (!look) look = looks_.find(enemy.plainModel, enemy.name);
    if (!look || !readyToDraw()) return 0.0f;
    Body& body = *bodyFor(*look, enemy.guid);
    if (!body.scene) return 0.0f;
    const float scale = look->scale * enemy.ofGameSize * (chosen ? chosen->size : 1.0f);
    body.scene->moveBody({enemy.x, enemy.y, 0.0f}, enemy.facing, scale);
    body.x = enemy.x;
    body.y = enemy.y;
    body.facing = enemy.facing;
    body.scale = scale;
    body.moves = enemy.moves;
    if (enemy.moves) {
        if (pull_.deaths) body.motion.setDeath(pull_.deaths->deadSince(enemy.guid, pull_.nowMs));
        body.scene->poseBody(body.motion.at(pull_.nowMs, enemy.speed / std::max(scale, 0.01f)));
    } else {
        body.scene->standStill();
    }
    body.frame = frame_;
    return body.top * scale;
}

int32_t NoteEffects::fallMs(std::string_view guid) const {
    const auto body = std::ranges::find_if(bodies_, [&](const Body& b) { return b.guid == guid && b.moves && b.frame + 1 >= frame_; });
    return body == bodies_.end() ? 0 : body->motion.fallMs();
}

void NoteEffects::drawEnemies(VkCommandBuffer cmd, VkExtent2D extent, Camera3D& camera) {
    const uint64_t frame = frame_++;
    if (extent.height == 0) return;
    const Camera view = cameraOf(camera, static_cast<float>(extent.width) / static_cast<float>(extent.height));
    std::vector<const EffectScene*> scenes;
    for (Body& b : bodies_) {
        if (b.frame != frame) continue;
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
    const std::vector<NotePlay> before = std::exchange(plays_, notePlays(pack_, notes_->getTriggers(), notes_->getCachedEvents()));
    // One that is still there goes on. Opened again it would look different, since smoke
    // depends on where the camera was while it rose.
    std::vector<Live> kept;
    for (Live& l : live_) {
        const auto same = std::ranges::find_if(plays_, [&](const NotePlay& p) {
            return p == *l.play && std::ranges::none_of(kept, [&](const Live& k) { return k.play == &p; }) && withBody(p.stage) == l.stage;
        });
        if (same == plays_.end()) continue;
        l.play = &*same;
        kept.push_back(std::move(l));
    }
    live_ = std::move(kept);
}

// The caster is the enemy standing where the effect starts. A note on the caster alone
// doesn't say which way it faces, but its body does.
const NoteEffects::Body* NoteEffects::casterOf(const MapStage& stage) const {
    const Vec3& at = stage.places.front().caster;
    const Body* nearest = nullptr;
    float least = kSameSpot;
    for (const Body& b : bodies_) {
        const float away = std::hypot(b.x - at[0], b.y - at[1]);
        if (!b.scene || b.frame + 1 < frame_ || away >= least) continue;
        nearest = &b;
        least = away;
    }
    return nearest;
}

MapStage NoteEffects::withBody(MapStage stage) const {
    const Body* nearest = stage.hasCaster ? casterOf(stage) : nullptr;
    if (!nearest) return stage;
    stage.body = pack_.model(nearest->look->model);
    stage.bodyScale = nearest->scale;
    if (!stage.hasTarget && !stage.facesFarEnd) {
        for (Place& p : stage.places) p.casterYaw = nearest->facing;
    }
    return stage;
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
        Live l{&play, withBody(play.stage), std::make_unique<EffectScene>()};
        // Kept even when empty, so it is only tried once
        if (l.scene->openOnMap(pack_, *play.ability, l.stage)) renderer_.prepare(pack_, *l.scene);
        live_.push_back(std::move(l));
    }
    if (live_.empty()) return;

    const Camera view = cameraOf(camera, static_cast<float>(extent.width) / static_cast<float>(extent.height));
    std::vector<const EffectScene*> scenes;
    for (const Live& l : live_) {
        if (l.scene->instances().empty()) continue;
        if (l.stage.turnsWithCaster) {
            if (const Body* caster = casterOf(l.stage)) l.scene->turnCaster(caster->facing);
        }
        l.scene->seek(nowMs - l.play->startMs, view);
        scenes.push_back(l.scene.get());
    }
    // Two frames are in flight, and this runs at most once in each
    renderer_.recordInto(cmd, 2 + slot_++ % 2, extent, scenes, view);
}

}  // namespace ability_preview
