// The boss preview without a GPU: the pack file, and what its timeline shows
// at a given moment.

#include <random>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "AbilityPreview/CreatureMotion.h"
#include "AbilityPreview/EffectScene.h"
#include "AbilityPreview/CreatureLooks.h"
#include "AbilityPreview/NotePlays.h"
#include "AbilityPreview/PreviewPack.h"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace ability_preview;
using Catch::Approx;

namespace {

struct Bytes {
    std::vector<uint8_t> data;
    template <typename T>
    Bytes& put(T v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        data.insert(data.end(), p, p + sizeof(T));
        return *this;
    }
    Bytes& floats(std::initializer_list<float> v) { for (float f : v) put(f); return *this; }
    Bytes& text(const std::string& s) {
        put<uint16_t>(static_cast<uint16_t>(s.size()));
        data.insert(data.end(), s.begin(), s.end());
        return *this;
    }
    Bytes& zeros(size_t n) { data.insert(data.end(), n, 0); return *this; }
};

struct PackOptions {
    bool windUp = false;                                                   // something on the target while it is cast
    uint32_t badIndex = 0;       // added to the last triangle index
    int16_t boneParent = -1;
    uint8_t vertexBone = 0;
    uint32_t batchIndices = 3;
    uint16_t entryAbility = 0;
    uint8_t entryCaster = 0;
    uint8_t itemOn = 1;          // TimelineItem::On: 0 the caster, 1 the target
    uint32_t modelId = 5;
    float reach = 0;             // how far its model goes to either side
    uint8_t actWhen = 1;         // Act::When: 0 winding up, 1 letting go, 2 while it lasts
    float secondShrinksTo = 0;   // over 0: a second picture is added, its coordinates scaled down to this
};

// One model with one triangle, one ability that shows it, one 4x4 texture
std::vector<uint8_t> makePack(const PackOptions& o = {}) {
    Bytes model;
    model.put<uint16_t>(0);                                                // loops
    model.put<uint16_t>(1).put<uint16_t>(0).put<uint16_t>(3).put<uint32_t>(1000).put<uint8_t>(1).put(0.0f);   // it can stand
    model.put<uint16_t>(0);                                                // attachments
    model.put<uint16_t>(1).put<uint32_t>(0).put<int16_t>(o.boneParent).floats({0, 0, 0}).zeros(3);   // a still bone
    model.put<uint16_t>(0).put<uint16_t>(0);                               // colours, weights
    const bool second = o.secondShrinksTo > 0;
    model.put<uint16_t>(second ? 1 : 0);                                   // uv tracks
    if (second) {
        model.zeros(2).put<uint8_t>(2).put<int16_t>(-1).put<uint16_t>(1).put<uint16_t>(0)
            .put<uint32_t>(2).put<uint32_t>(0).put<uint32_t>(300).floats({1, 1, 0, o.secondShrinksTo, o.secondShrinksTo, 0});
    }
    model.put<uint16_t>(1).put<uint32_t>(9).put<uint8_t>(3);               // texture 9, repeating
    model.put<uint16_t>(1).put<uint32_t>(0).put<uint32_t>(o.batchIndices).put<int8_t>(0).put<uint16_t>(0).put<uint16_t>(0)
        .put<uint8_t>(second ? 2 : 4).put(second ? Combiner::ModAdd : Combiner::Mod).put<uint8_t>(0).put<uint16_t>(7).put<uint16_t>(0xFFFF);
    for (int k = 0; k < 3; ++k) {
        model.put<uint8_t>(0).put<uint16_t>(k == 0 || (second && k == 1) ? 0 : 0xFFFF).put<uint16_t>(second && k == 1 ? 0 : 0xFFFF);
    }
    model.put<uint16_t>(0);                                                // emitters

    Bytes ability;
    ability.put<uint32_t>(100).put<uint8_t>(0).put<int32_t>(2000).put<int32_t>(500).put<uint8_t>(1).put<uint16_t>(0b10).put<uint32_t>(7).text("Beam").text("It falls.").text("Imp");
    const auto item = [&](int32_t start, int32_t end) {
        ability.put<uint32_t>(o.modelId).put<uint32_t>(100).put<uint8_t>(o.itemOn).put<int32_t>(-1).put<int32_t>(-1)
            .floats({0, 0, 0, 0, 0, 0}).floats({0, 0, 0, 1}).put<int32_t>(start).put<int32_t>(end);
        ability.put<uint16_t>(1).put<int32_t>(0).put<uint16_t>(0).put<int32_t>(0).put(1.0f).put<uint32_t>(1000).put<uint8_t>(1);
        ability.put<uint16_t>(0).put<uint16_t>(0);
    };
    ability.put<uint16_t>(o.windUp ? 2 : 1);
    if (o.windUp) item(0, 500);
    item(500, 1500);
    ability.put<uint16_t>(1).text("Boss").put<uint32_t>(o.modelId).put(2.0f).put<uint8_t>(0);                                 // casters
    ability.put<uint16_t>(1).put<uint32_t>(100).put<uint8_t>(o.actWhen).put<int32_t>(700).put<uint16_t>(1).put<int32_t>(0)
        .put<uint16_t>(3).put<int32_t>(0).put(1.0f).put<uint32_t>(1000).put<uint8_t>(0).put<uint16_t>(0);     // and how they move
    ability.put<uint16_t>(1).text("Stage One").put<uint16_t>(1).put<uint16_t>(o.entryAbility).put<uint8_t>(o.entryCaster)
        .put<uint8_t>(1).put<uint8_t>(0b1100).put<uint32_t>(kDeadly).text("Adds");                     // phases

    Bytes head;
    head.data = {'A', 'W', 'A', 'P'};
    head.put<uint32_t>(7).put<uint32_t>(3547).put<uint32_t>(1).put<uint32_t>(1).put<uint32_t>(1);
    head.text("12.2.0.1").text("Boss");
    head.data.insert(head.data.end(), ability.data.begin(), ability.data.end());

    const size_t directory = 40 + 22;
    Bytes blobs;
    size_t base = head.data.size() + directory;
    blobs.zeros((4 - base % 4) % 4);
    const auto place = [&](const std::vector<uint8_t>& b) {
        blobs.zeros((4 - (base + blobs.data.size()) % 4) % 4);
        const uint64_t at = base + blobs.data.size();
        blobs.data.insert(blobs.data.end(), b.begin(), b.end());
        return at;
    };
    std::vector<uint8_t> vertices(3 * sizeof(EffectVertex), 0);
    for (int i = 0; i < 3; ++i) reinterpret_cast<EffectVertex*>(vertices.data())[i].bones[1] = o.vertexBone;
    reinterpret_cast<EffectVertex*>(vertices.data())[1].position[1] = -o.reach;
    Bytes indices;
    indices.put<uint32_t>(0).put<uint32_t>(1).put<uint32_t>(2 + o.badIndex);

    const uint64_t modelAt = place(model.data), vertexAt = place(vertices), indexAt = place(indices.data);
    const uint64_t textureAt = place(std::vector<uint8_t>(8, 0));
    head.put<uint32_t>(o.modelId).put<uint64_t>(modelAt).put<uint32_t>(static_cast<uint32_t>(model.data.size()))
        .put<uint64_t>(vertexAt).put<uint32_t>(3).put<uint64_t>(indexAt).put<uint32_t>(3);
    head.put<uint32_t>(9).put<uint16_t>(4).put<uint16_t>(4).put<uint8_t>(1).put<uint8_t>(1).put<uint64_t>(textureAt).put<uint32_t>(8);
    head.data.insert(head.data.end(), blobs.data.begin(), blobs.data.end());
    return head.data;
}

struct TempFile {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("awowlab_preview_test_" + std::to_string(std::random_device{}()) + ".awap");   // several runs at once
   
    explicit TempFile(const std::vector<uint8_t>& bytes) {
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    ~TempFile() { std::error_code e; std::filesystem::remove(path, e); }
    std::string name() const { return path.string(); }
};

bool loadFrom(PreviewPack& pack, const std::vector<uint8_t>& bytes) {
    auto kept = std::make_shared<std::vector<uint8_t>>(bytes);
    return pack.load(std::shared_ptr<const uint8_t>(kept, kept->data()), kept->size());
}

TimelineItem itemPlaying(std::vector<PlaySegment> play, int32_t start, int32_t end) {
    TimelineItem i;
    i.play = std::move(play);
    i.start = start;
    i.end = end;
    return i;
}

const Camera kCamera = Camera::look({0, 0, 8}, {30, 0, 3.2f}, 1.0472f, 16.0f / 9.0f);

}  // namespace

TEST_CASE("a preview pack gives back what was written", "[preview][pack]") {
    TempFile file(makePack());
    PreviewPack pack;
    REQUIRE(pack.load(file.name()));
    REQUIRE(pack.encounterId() == 3547);
    REQUIRE(pack.encounterName() == "Boss");
    REQUIRE(pack.abilities().size() == 1);
    const Ability& a = pack.abilities()[0];
    REQUIRE(a.name == "Beam");
    REQUIRE(a.description == "It falls.");
    REQUIRE(a.adds == "Imp");
    REQUIRE(a.castMs == 500);
    REQUIRE(a.estimated);
    REQUIRE(a.has(Fact::AbsorbsHealing));
    REQUIRE_FALSE(a.has(Fact::MindControl));
    REQUIRE(a.moves == 7);
    REQUIRE(pack.casters().size() == 1);
    REQUIRE(pack.casters()[0].scale == 2.0f);
    REQUIRE(pack.phases().size() == 1);
    REQUIRE(pack.phases()[0].name == "Stage One");
    const PhaseEntry& e = pack.phases()[0].entries.at(0);
    REQUIRE(e.group == "Adds");
    REQUIRE(e.flags == kDeadly);
    REQUIRE(e.startsAt(Difficulty::Heroic));
    REQUIRE_FALSE(e.startsAt(Difficulty::Mythic));
    REQUIRE(a.items.size() == 1);
    REQUIRE(a.items[0].end == 1500);

    const Model* m = pack.model(5);
    REQUIRE(m != nullptr);
    REQUIRE(m->indexCount == 3);
    REQUIRE(m->textures[0].id == 9);
    REQUIRE(m->batches[0].blend == 4);
    REQUIRE(m->batches[0].colour == kNone);   // past the end of the list: none
    REQUIRE(pack.texture(9) != nullptr);
    REQUIRE(pack.model(6) == nullptr);
    REQUIRE(pack.texture(10) == nullptr);
}

TEST_CASE("older art says what the app knows now", "[preview][pack]") {
    TempFile file(makePack());
    PreviewPack pack;
    REQUIRE(pack.load(file.name()));
    std::vector<uint8_t> newer = makePack();
    const std::string_view old = "It falls.";
    const auto at = std::search(newer.begin(), newer.end(), old.begin(), old.end());
    REQUIRE(at != newer.end());
    std::ranges::copy(std::string_view("It heals."), at);
    TempFile newerFile(newer);
    PreviewPack words;
    REQUIRE(words.load(newerFile.name()));
    pack.takeWords(words);
    REQUIRE(pack.abilities()[0].description == "It heals.");
    REQUIRE(pack.abilities()[0].items.size() == 1);
    REQUIRE(pack.model(5) != nullptr);
}

TEST_CASE("a picture that grows over the whole surface reveals the first one", "[preview][pack]") {
    PackOptions o;
    PreviewPack pack;
    o.secondShrinksTo = 0.01f;
    REQUIRE(loadFrom(pack, makePack(o)));
    REQUIRE(pack.model(5)->batches[0].combiner == Combiner::ModMod2x);

    o.secondShrinksTo = 1.0f;   // one that keeps its size is still added
    REQUIRE(loadFrom(pack, makePack(o)));
    REQUIRE(pack.model(5)->batches[0].combiner == Combiner::ModAdd);
}

TEST_CASE("a preview pack cut short never loads", "[preview][pack]") {
    const std::vector<uint8_t> whole = makePack();
    PreviewPack pack;
    REQUIRE(loadFrom(pack, whole));
    // Up to the end of the directory; past it only the data goes missing
    for (size_t n = 0; n < whole.size(); ++n) {
        PreviewPack partial;
        if (loadFrom(partial, {whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(n)})) {
            // Whatever it still offers must be whole
            if (const Model* m = partial.model(5)) REQUIRE(m->bones.size() == 1);
        }
        partial.texture(9);
    }
}

TEST_CASE("a failed load keeps the pack that was open", "[preview][pack]") {
    PreviewPack pack;
    { TempFile good(makePack()); REQUIRE(pack.load(good.name())); }
    { TempFile bad({'A', 'W', 'A', 'P', 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); REQUIRE_FALSE(pack.load(bad.name())); }
    REQUIRE(pack.encounterId() == 3547);
    REQUIRE_FALSE(pack.madeByOlder());
}

TEST_CASE("art from an earlier version is told apart from a broken file", "[preview][pack]") {
    PreviewPack pack;
    { TempFile older({'A', 'W', 'A', 'P', 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); REQUIRE_FALSE(pack.load(older.name())); }
    REQUIRE(pack.madeByOlder());
    { TempFile other({'A', 'W', 'A', 'X', 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}); REQUIRE_FALSE(pack.load(other.name())); }
    REQUIRE_FALSE(pack.madeByOlder());
    { TempFile good(makePack()); REQUIRE(pack.load(good.name())); }
    REQUIRE_FALSE(pack.madeByOlder());
}

TEST_CASE("any single damaged byte in a preview pack is survived", "[preview][pack]") {
    const std::vector<uint8_t> whole = makePack();
    for (size_t i = 4; i < whole.size(); ++i) {
        for (const uint8_t value : {uint8_t(0xFF), uint8_t(0x80), uint8_t(whole[i] + 1)}) {
            std::vector<uint8_t> bytes = whole;
            bytes[i] = value;
            PreviewPack pack;
            if (!loadFrom(pack, bytes)) continue;
            for (const Phase& p : pack.phases()) {
                for (const PhaseEntry& e : p.entries) REQUIRE((e.ability < pack.abilities().size() && e.caster < pack.casters().size()));
            }
            if (pack.casters().empty()) continue;
            EffectScene scene;
            for (const Ability& a : pack.abilities()) {
                if (!scene.open(pack, a, pack.casters()[0])) continue;
                std::vector<EffectScene::Draw> draws;
                scene.seek(700, kCamera);
                scene.draws(kCamera, draws);
                for (const auto& d : draws) {
                    REQUIRE(d.batch->firstIndex + d.batch->indexCount <= d.instance->model->indexCount);
                    EffectScene::colour(*d.instance, *d.batch);
                }
            }
        }
    }
}

TEST_CASE("a model that would send the GPU out of bounds is refused", "[preview][pack]") {
    PackOptions o;
    SECTION("an index past the vertices") { o.badIndex = 1; }
    SECTION("a vertex on a bone that isn't there") { o.vertexBone = 1; }
    SECTION("a bone that is its own parent") { o.boneParent = 0; }
    SECTION("a draw past the indices") { o.batchIndices = 6; }
    TempFile file(makePack(o));
    PreviewPack pack;
    REQUIRE(pack.load(file.name()));
    REQUIRE(pack.model(5) == nullptr);
    // The boss is that model, so nothing can be shown
    EffectScene scene;
    REQUIRE_FALSE(scene.open(pack, pack.abilities()[0], pack.casters()[0]));
}

TEST_CASE("a phase that names a missing ability or caster is refused", "[preview][pack]") {
    PackOptions o;
    SECTION("ability") { o.entryAbility = 1; }
    SECTION("caster") { o.entryCaster = 1; }
    PreviewPack pack;
    REQUIRE_FALSE(loadFrom(pack, makePack(o)));
}

TEST_CASE("the camera moves back just far enough to show everything", "[preview]") {
    REQUIRE(pullBack(kCamera, {{30, 0, 3.2f}}, 0.9f) < 0.0f);     // room to come closer
    const std::vector<Vec3> points{{30, 40, 0}, {20, -5, 30}, {-3, 2, 0}};   // wide, high, behind
    const float back = pullBack(kCamera, points, 0.9f);
    REQUIRE(back > 0.0f);
    Vec3 eye = kCamera.eye;
    for (int k = 0; k < 3; ++k) eye[k] += kCamera.back[k] * back;
    const Camera moved = Camera::look(eye, {30, 0, 3.2f}, 1.0472f, 16.0f / 9.0f);
    const Mat4 m = multiply(moved.projection, moved.view);
    float furthest = 0.0f;
    for (const Vec3& p : points) {
        const Vec3 o = transformPoint(m, p);
        const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        REQUIRE(w > 0.0f);
        furthest = std::max({furthest, std::abs(o[0] / w), std::abs(o[1] / w)});
    }
    REQUIRE(furthest == Approx(0.9f).margin(1e-3));
}

TEST_CASE("negative speed runs an effect and its free loops backwards", "[preview][timeline]") {
    const TimelineItem i = itemPlaying({{0, 3, 0, -0.5f, 1000, true}}, 100, 5000);
    Clock c;
    REQUIRE_FALSE(clockAt(i, 99, c));
    REQUIRE(clockAt(i, 300, c));
    REQUIRE(c.sequence == 3);
    REQUIRE(c.time == Approx(900));
    REQUIRE(c.loopTime == Approx(-100));

    // A scroll on a 1000 ms loop therefore reads 0.9, not 0.1
    Track t;
    t.interpolate = true;
    t.globalLoop = 0;
    t.keys = {{0, {0, 1000}, {0.0f, 1.0f}}};
    const float fallback = 0;
    float v = 0;
    sample(t, c, {1000}, 1, &fallback, &v);
    REQUIRE(v == Approx(0.9f));
}

TEST_CASE("an effect moves through its animations and holds the last", "[preview][timeline]") {
    TimelineItem i = itemPlaying({{0, 1, 0, 1.0f, 400, false}, {400, 2, 0, 2.0f, 300, true}}, 0, 2000);
    Clock c;
    REQUIRE(clockAt(i, 399, c));
    REQUIRE(c.sequence == 1);
    REQUIRE(clockAt(i, 600, c));
    REQUIRE(c.sequence == 2);
    REQUIRE(c.time == Approx(100));       // 400 ms played, wrapped at 300
    REQUIRE(c.loopTime == Approx(800));   // 400 at speed 1, 200 at speed 2

    i.play.pop_back();
    REQUIRE(clockAt(i, 1500, c));
    REQUIRE(c.time == Approx(400));       // played once and held
}

TEST_CASE("an ended effect plays its release and then leaves", "[preview][timeline]") {
    TimelineItem i = itemPlaying({{0, 1, 0, 1.0f, 500, true}}, 0, 1000);
    i.release = {{0, 7, 0, 1.0f, 600, false}};
    Clock c;
    REQUIRE(clockAt(i, 1200, c));
    REQUIRE(c.sequence == 7);
    REQUIRE(c.time == Approx(200));
    REQUIRE(c.loopTime == Approx(1200));  // the free loops carry on from where they were
    REQUIRE_FALSE(clockAt(i, 2501, c));
}

TEST_CASE("a zero-length animation doesn't divide by zero", "[preview][timeline]") {
    const TimelineItem i = itemPlaying({{0, 0, 0, 1.0f, 0, true}}, 0, 1000);
    Clock c;
    REQUIRE(clockAt(i, 500, c));
    REQUIRE(c.time == 0.0);
}

TEST_CASE("rotations blend the short way round", "[preview][timeline]") {
    Track t;
    t.interpolate = true;
    t.keys = {{0, {0, 100}, {0, 0, 0, 1, 0, 0, 0, -1}}};   // the same turn, written both ways
    const float fallback[4] = {0, 0, 0, 1};
    float q[4];
    sample(t, {0, 50, 0}, {}, 4, fallback, q);
    REQUIRE(q[3] == Approx(1.0f));
}

TEST_CASE("a missile flies its path from the boss to the target", "[preview][timeline]") {
    TempFile file(makePack());
    PreviewPack pack;
    REQUIRE(pack.load(file.name()));
    Ability a = pack.abilities()[0];
    a.items[0].on = TimelineItem::On::Missile;
    a.items[0].start = 0;
    a.items[0].end = 1000;
    a.items[0].path = {{0, 0, 0, 0, 0, 0, 1}, {0, 0, 10, 0, 0, 0, 3}, {0, 0, 0, 0, 0, 0, 1}};
    EffectScene scene;
    REQUIRE(scene.open(pack, a, pack.casters()[0]));
    const auto at = [&](double ms) {
        scene.seek(ms, kCamera);
        REQUIRE(scene.instances()[1].visible);
        return scene.instances()[1].root;
    };
    const Mat4 start = at(0), middle = at(500), end = at(1000);
    REQUIRE(middle[12] == Approx((start[12] + end[12]) / 2));
    REQUIRE(middle[14] == Approx((start[14] + end[14]) / 2 + 10));       // the arc
    REQUIRE(std::hypot(middle[0], middle[1], middle[2]) == Approx(3));   // and its size
    REQUIRE(end[14] < 1.0f);
}

TEST_CASE("the camera puts what it looks at in the middle, up at the top", "[preview]") {
    const auto project = [](const Vec3& p) {
        const Mat4 m = multiply(kCamera.projection, kCamera.view);
        const Vec3 o = transformPoint(m, p);
        const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        return Vec3{o[0] / w, o[1] / w, o[2] / w};
    };
    const Vec3 centre = project({30, 0, 3.2f});
    REQUIRE(centre[0] == Approx(0).margin(1e-4));
    REQUIRE(centre[1] == Approx(0).margin(1e-4));
    REQUIRE(project({30, 0, 6})[1] < 0);      // Vulkan's Y points down
    REQUIRE(project({30, 5, 3.2f})[0] < 0);   // facing +X, +Y is on the left
    REQUIRE(centre[2] > 0);
    REQUIRE(centre[2] < 1);
}

// Set AWOWLAB_PREVIEW_PACK to a packed encounter to check every model and moment in it
TEST_CASE("a real preview pack plays from end to end", "[preview][real]") {
    char* value = nullptr;
    size_t n = 0;
    if (_dupenv_s(&value, &n, "AWOWLAB_PREVIEW_PACK") != 0 || !value) SKIP("AWOWLAB_PREVIEW_PACK is not set");
    const std::string path = value;
    std::free(value);
    PreviewPack pack;
    REQUIRE(pack.load(path));
    EffectScene scene;
    size_t shown = 0, mostParticles = 0;
    std::vector<ParticleVertex> vertices;
    std::vector<ParticleDraw> particleDraws;
    for (const Ability& a : pack.abilities()) {
        INFO(a.spell << " " << a.name);
        for (const TimelineItem& i : a.items) REQUIRE(pack.model(i.model) != nullptr);
        REQUIRE(scene.open(pack, a, pack.casters()[0]));
        REQUIRE(scene.instances().size() == a.items.size() + 1);
        for (double t = 0; t <= a.lengthMs; t += 250) {
            scene.seek(t, kCamera);
            for (const auto& i : scene.instances()) {
                if (!i.visible) continue;
                for (const Mat4& b : i.bones) for (float f : b) REQUIRE(std::isfinite(f));
            }
            scene.particles(kCamera, vertices, particleDraws);
            mostParticles = std::max(mostParticles, vertices.size() / 6);
        }
        shown += !a.items.empty();
        // The same moment, however it is reached
        scene.seek(a.lengthMs / 2.0, kCamera);
        scene.particles(kCamera, vertices, particleDraws);
        const size_t back = vertices.size();
        scene.seek(0, kCamera);
        scene.seek(a.lengthMs / 2.0, kCamera);
        scene.particles(kCamera, vertices, particleDraws);
        REQUIRE(vertices.size() == back);
    }
    WARN(shown << " abilities with something to show, at most " << mostParticles << " particles");
}

// ---------------------------------------------------------------------------
// The real effect in place of a map note. The test pack's one ability casts for
// half a second, then stays on its target for one.

namespace {

CachedAnnotationEvent sampleAt(int32_t ms, float x, int32_t lasts, uint64_t chain) {
    CachedAnnotationEvent e{};
    e.triggerId = 1;
    e.timestamp_ms = e.eventTimestamp_ms = ms;
    e.worldX = x;
    e.isDuringDebuffSample = chain != 0;
    e.sampleDurationMs = lasts;
    e.sampleChainId = chain;
    return e;
}

AutoAnnotationTrigger noteOn(TriggerTiming timing, NoteDrawAs drawAs = NoteDrawAs::Effect) {
    AutoAnnotationTrigger note;
    note.id = 1;
    note.spell_id = 100;
    note.timing = timing;
    note.durationMs = 6000;
    note.drawAs = drawAs;
    return note;
}

}  // namespace

TEST_CASE("an effect follows the unit its note is on and lasts as long", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    // Eight seconds on one player, walking from 100 to 120, with one sample out of order
    const std::vector<CachedAnnotationEvent> events = {sampleAt(34000, 120, 4000, 7), sampleAt(30000, 100, 4000, 7)};
    const auto plays = notePlays(pack, {noteOn(TriggerTiming::DuringDebuff)}, events);
    REQUIRE(plays.size() == 1);
    const NotePlay& play = plays[0];
    REQUIRE(play.startMs == 29500);                        // so the cast ends as the debuff begins
    REQUIRE(play.ability->items[0].start == 500);
    REQUIRE(play.ability->items[0].end == 8500);
    REQUIRE(play.endMs == 38500);                          // the half second after it is kept

    EffectScene scene;
    {
        // It goes on when the notes are planned again and the ability it was opened with is gone
        Ability gone = *play.ability;
        REQUIRE(scene.openOnMap(pack, gone, play.stage));
        gone.items[0].offset = {500, 500, 500};
        gone.items[0].on = TimelineItem::On::Caster;
    }
    REQUIRE(scene.instances().size() == 1);                // no boss standing there
    const auto at = [&](double ms) {
        scene.seek(ms, kCamera);
        return scene.instances()[0].root[12];
    };
    REQUIRE(at(500) == Approx(100));
    REQUIRE(at(2500) == Approx(110));
    REQUIRE(at(8000) == Approx(120));
    REQUIRE(at(1500) == Approx(105));                      // and back again
}

TEST_CASE("only notes that ask for it play an effect", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    const std::vector<CachedAnnotationEvent> events = {sampleAt(30000, 1, 0, 0), sampleAt(50000, 2, 0, 0)};
    REQUIRE(notePlays(pack, {noteOn(TriggerTiming::OnCastSuccess, NoteDrawAs::Shape)}, events).empty());
    REQUIRE(notePlays(pack, {noteOn(TriggerTiming::OnCastSuccess, NoteDrawAs::Both)}, events).size() == 2);

    AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastSuccess);
    REQUIRE(canPlay(pack, note));
    REQUIRE(notePlays(pack, {note}, events)[0].ability->items[0].end == 6500);   // the note's own six seconds
    note.enabled = false;
    REQUIRE(notePlays(pack, {note}, events).empty());
    note.enabled = true;
    note.spell_id = 999;                                   // nothing for this spell
    REQUIRE_FALSE(canPlay(pack, note));
    REQUIRE(notePlays(pack, {note}, events).empty());
    note.spell_id = 100;
    note.anchor = TriggerAnchor::Caster;                   // the effect is on the target, wherever that is
    REQUIRE_FALSE(canPlay(pack, note));
}

TEST_CASE("an effect is the same when nothing about it changed", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    const std::vector<CachedAnnotationEvent> events = {sampleAt(30000, 1, 0, 0), sampleAt(50000, 2, 0, 0)};
    const AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastSuccess);
    const auto plays = notePlays(pack, {note}, events);
    REQUIRE(plays.size() == 2);
    REQUIRE(notePlays(pack, {note}, events) == plays);     // worked out again, as after a change elsewhere
    REQUIRE_FALSE(plays[0] == plays[1]);

    auto moved = events;
    moved[0].worldX = 3;
    REQUIRE_FALSE(notePlays(pack, {note}, moved)[0] == plays[0]);
    REQUIRE(notePlays(pack, {note}, moved)[1] == plays[1]);
    auto later = events;
    later[0].timestamp_ms = later[0].eventTimestamp_ms = 30001;
    REQUIRE_FALSE(notePlays(pack, {note}, later)[0] == plays[0]);
    AutoAnnotationTrigger longer = note;
    longer.durationMs = 7000;
    REQUIRE_FALSE(notePlays(pack, {longer}, events)[0] == plays[0]);
}

TEST_CASE("a note cut short ends its effect then", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    std::vector<CachedAnnotationEvent> events = {sampleAt(30000, 1, 0, 0)};
    events[0].negatedAt_ms = 32000;
    const auto plays = notePlays(pack, {noteOn(TriggerTiming::OnCastSuccess)}, events);
    REQUIRE(plays[0].ability->items[0].end == 2500);
}

TEST_CASE("an effect only on the caster still lands when the cast does", "[preview][notes]") {
    PackOptions o;
    o.itemOn = 0;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));
    const std::vector<CachedAnnotationEvent> events = {sampleAt(30000, 1, 0, 0)};
    AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastSuccess);
    note.anchor = TriggerAnchor::Caster;
    REQUIRE(notePlays(pack, {note}, events).at(0).startMs == 29500);
    note.timing = TriggerTiming::OnCastStart;
    REQUIRE(notePlays(pack, {note}, events).at(0).startMs == 30000);
    REQUIRE(notePlays(pack, {note}, events).at(0).ability->items[0].end == 1500);   // at its own pace
    note.timing = TriggerTiming::DuringCast;                // and this one has no wind-up to show
    REQUIRE(notePlays(pack, {note}, events).empty());
}

TEST_CASE("a beam reaches to the end of the shape its unit faces along", "[preview][notes]") {
    PackOptions o;
    o.itemOn = 0;
    o.modelId = 0x30000001;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));
    AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastSuccess);
    note.anchor = TriggerAnchor::Caster;                   // to whom isn't known
    REQUIRE_FALSE(canPlay(pack, note));

    note.shape = AnnotationShape::Line;
    note.dimensions = {30, 2, 0.3f, 0};
    std::vector<CachedAnnotationEvent> events = {sampleAt(30000, 100, 0, 0)};
    events[0].hasFacing = true;
    events[0].anchorFacing = 15708;                        // a quarter turn: towards +Y
    for (const TriggerAnchor anchor : {TriggerAnchor::CasterFacing, TriggerAnchor::TargetFacing}) {
        note.anchor = anchor;
        REQUIRE(canPlay(pack, note));
        const auto plays = notePlays(pack, {note}, events);
        REQUIRE(plays.size() == 1);
        const Place& at = plays[0].stage.places[0];
        const bool fromUnit = anchor == TriggerAnchor::CasterFacing;
        const Vec3& unit = fromUnit ? at.caster : at.target;
        const Vec3& end = fromUnit ? at.target : at.caster;
        REQUIRE(unit[0] == Approx(100));
        REQUIRE(unit[1] == Approx(0).margin(0.01));
        REQUIRE(end[0] == Approx(100).margin(0.01));
        REQUIRE(end[1] == Approx(30));                     // the whole line, in front of its unit
        EffectScene scene;
        REQUIRE(scene.openOnMap(pack, *plays[0].ability, plays[0].stage));
        REQUIRE(scene.instances().size() == 1);
    }
}

TEST_CASE("an effect in the caster's hand is where its body has that hand", "[preview][notes]") {
    PackOptions o;
    o.itemOn = 0;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));
    Ability a = pack.abilities()[0];
    a.items[0].attachment = 5;
    Model body = *pack.model(o.modelId);
    body.attachments[5] = {1, 0, 2};                       // a yard in front, two up
    MapStage stage;
    Place here;
    here.caster = {100, 40, 0};
    here.casterYaw = 1.5708f;                              // towards +Y
    stage.places = {here};
    stage.hasCaster = true;

    EffectScene scene;
    REQUIRE(scene.openOnMap(pack, a, stage));              // nobody known to stand there
    scene.seek(500, kCamera);
    const float chest = scene.instances()[0].root[14];
    REQUIRE(scene.instances()[0].root[13] == Approx(40).margin(0.01));

    stage.body = &body;
    stage.bodyScale = 10;
    REQUIRE(scene.openOnMap(pack, a, stage));
    REQUIRE(scene.instances().size() == 1);                // the replay draws the body itself
    scene.seek(500, kCamera);
    REQUIRE(scene.instances()[0].root[12] == Approx(100).margin(0.01));
    REQUIRE(scene.instances()[0].root[13] == Approx(50).margin(0.01));
    REQUIRE(scene.instances()[0].root[14] == Approx(20).margin(0.2));
    REQUIRE(chest < 5);
}

TEST_CASE("what stands beside the caster turns with them", "[preview][notes]") {
    PackOptions o;
    o.itemOn = 0;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));
    Ability a = pack.abilities()[0];
    a.items[0].attachment = -1;
    a.items[0].offset = {10, 3, 1};                        // in front, to the left, up
    MapStage stage;
    Place here;
    here.caster = {100, 40, 0};
    here.casterYaw = 1.5708f;                              // towards +Y
    stage.places = {here};
    stage.hasCaster = true;

    EffectScene scene;
    REQUIRE(scene.openOnMap(pack, a, stage));
    scene.seek(500, kCamera);
    CHECK(scene.instances()[0].root[12] == Approx(97).margin(0.01));
    CHECK(scene.instances()[0].root[13] == Approx(50).margin(0.01));
}

TEST_CASE("an enemy of the replay finds its look in the pack", "[preview][enemies]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));                   // one creature, called Boss
    const uint32_t id = pack.casters()[0].model;
    const CreatureLooks looks(pack, {{id, 777}, {id + 1, 888}});
    REQUIRE(looks.find("model_777", "Boss") == &pack.casters()[0]);
    REQUIRE(looks.find("model_777", "Der Boss") == &pack.casters()[0]);   // in any language
    REQUIRE(looks.find("model_888", "Imp") == nullptr);    // in the recipe, not in the pack
    REQUIRE(looks.find("model_1", "Boss (2)") == &pack.casters()[0]);     // the plain one is only its portrait
    REQUIRE(looks.find("model_1", "Bossy") == nullptr);
    REQUIRE(CreatureLooks{}.find("model_777", "Boss") == nullptr);
}

TEST_CASE("creatures an ability brings in stand apart, however big they are", "[preview][scene]") {
    PackOptions o;
    o.modelId = kCreature + 7;
    o.reach = 2;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));
    Ability a = pack.abilities()[0];
    a.items.push_back(a.items[0]);
    a.items[0].scale = 1;                                  // 4 yards wide
    a.items[1].scale = 3;                                  // 12
    for (int i = 0; i < 2; ++i) a.items[i].offset = {2, i * 4.0f - 2.0f, 0};
    const auto across = [](EffectScene& scene, size_t i) { return transformPoint(scene.instances()[i].root, {0, 0, 0})[1]; };

    EffectScene scene;
    REQUIRE(scene.open(pack, a, pack.casters()[0]));       // the boss is 8 wide
    REQUIRE(scene.instances().size() == 3);
    scene.seek(1000, kCamera);
    const float boss = across(scene, 0), small = across(scene, 1), big = across(scene, 2);
    CHECK(small - big == Approx(2 + 6 + 2));               // two yards between them
    CHECK(big - 6 >= Approx(boss + 4 + 2));                // and to the boss

    // One alone stays where the ability lands, unless that is in the boss
    a.items.pop_back();
    REQUIRE(scene.open(pack, a, pack.casters()[0]));
    scene.seek(1000, kCamera);
    CHECK(across(scene, 1) == Approx(5.6));

    // Anything else is left where the game has it
    o.modelId = 5;
    REQUIRE(loadFrom(pack, makePack(o)));
    for (TimelineItem& i : a.items) i.model = 5;
    REQUIRE(scene.open(pack, a, pack.casters()[0]));
    scene.seek(1000, kCamera);
    CHECK(across(scene, 1) == Approx(3.6));
}

TEST_CASE("a moment far into an effect looks the same jumped to or played up to", "[preview][scene]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    const auto always = [](float value) {
        Track t;
        t.keys.push_back({0, {0}, {value}});
        return t;
    };
    Emitter smoke;
    smoke.type = 1;
    smoke.life = always(2.0f);
    smoke.lifeVariation = 0.5f;
    smoke.rate = always(12.0f);
    smoke.speed = always(3.0f);
    smoke.length = smoke.width = always(1.0f);
    smoke.verticalRange = smoke.horizontalRange = always(1.0f);
    smoke.sizeRange = {1, 1};
    const_cast<Model*>(pack.model(5))->emitters = {smoke};
    Ability a = pack.abilities()[0];
    a.items[0].start = 0;
    a.items[0].end = 200'000;
    a.lengthMs = 200'000;

    const auto same = [&](double to) {
        EffectScene played, jumped;
        REQUIRE(played.open(pack, a, pack.casters()[0]));
        REQUIRE(jumped.open(pack, a, pack.casters()[0]));
        for (double t = 0; t < to; t += 700) played.seek(t, kCamera);
        played.seek(to, kCamera);
        jumped.seek(to, kCamera);
        const auto& one = played.instances().back().emitters.front().live;
        const auto& other = jumped.instances().back().emitters.front().live;
        REQUIRE(one.size() > 10);                          // 12 a second that last two
        REQUIRE(one.size() < 40);
        REQUIRE(one.size() == other.size());
        for (size_t i = 0; i < one.size(); ++i) {
            CHECK(one[i].position == other[i].position);
            CHECK(one[i].age == other[i].age);
        }
        // And back again
        played.seek(5000, kCamera);
        played.seek(to, kCamera);
        CHECK(played.instances().back().emitters.front().live.front().position == other.front().position);
    };
    same(4000);
    same(10'500);                                          // just past where it draws anew
    same(12'600);
    same(131'000);
}

TEST_CASE("a creature the server makes bigger is bigger in its pack", "[preview][enemies]") {
    const auto path = std::filesystem::temp_directory_path() / "awowlab_server_scales_test.csv";
    std::ofstream(path) << "npcId,width,height,display,server\n1,2.0,3.0,7,1.75\n2,2.0,3.0,8,1\nbroken\n3,2.0,3.0\n";
    ServerScales scales;
    CHECK_FALSE(scales.load(path.string() + ".missing"));
    REQUIRE(scales.load(path.string()));
    std::filesystem::remove(path);
    CHECK(scales.of(7) == Approx(1.75));
    CHECK(scales.of(8) == 1.0f);
    CHECK(scales.of(9) == 1.0f);
    REQUIRE(scales.look(2, 0));
    CHECK(scales.look(2, 0)->display == 8);
    CHECK(scales.look(2, 7)->height == 3.0f);
    CHECK_FALSE(scales.look(4, 0));

    const auto times = [&](uint32_t display) { return scales.of(display); };
    PackOptions o;
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack(o)));                  // not a creature
    pack.enlarge(times);
    CHECK(pack.casters()[0].scale == 2.0f);
    o.modelId = kCreature + 7;
    REQUIRE(loadFrom(pack, makePack(o)));
    pack.enlarge(times);
    CHECK(pack.casters()[0].scale == Approx(3.5));
    CHECK(pack.abilities()[0].items[0].scale == Approx(1.75));
}

TEST_CASE("a creature on the map stands where the replay has it", "[preview][enemies]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    EffectScene scene;
    REQUIRE(scene.openBody(pack, pack.casters()[0]));
    REQUIRE(scene.instances().size() == 1);
    for (const float x : {120.0f, 80.0f}) {                // it is moved every frame
        scene.moveBody({x, 40, 0}, 1.5708f, 3.0f);
        scene.seek(0, kCamera);
        const EffectScene::Instance& body = scene.instances()[0];
        REQUIRE(body.visible);
        const Vec3 at = transformPoint(body.root, {0, 0, 0}), front = transformPoint(body.root, {1, 0, 0});
        REQUIRE(at[0] == Approx(x));
        REQUIRE(at[1] == Approx(40));
        REQUIRE(at[2] == Approx(0).margin(0.01));
        REQUIRE(front[0] == Approx(x).margin(0.01));       // facing +Y, three times the size
        REQUIRE(front[1] == Approx(43));
    }
    Caster missing = pack.casters()[0];
    ++missing.model;
    REQUIRE_FALSE(scene.openBody(pack, missing));
}

TEST_CASE("a pack says how its creatures move", "[preview][enemies]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    const Caster& boss = pack.casters()[0];
    REQUIRE(boss.acts.size() == 1);
    CHECK(boss.acts[0].spell == 100);
    CHECK(boss.acts[0].when == Act::When::Release);
    CHECK(boss.acts[0].lasts == 700);
    const Model* model = pack.model(boss.model);
    REQUIRE(model);
    REQUIRE(model->animation(0));
    CHECK(model->animation(0)->sequence == 3);
    CHECK(model->animation(0)->loops);
    CHECK_FALSE(model->animation(4));
    PackOptions o;
    o.actWhen = 3;
    CHECK_FALSE(loadFrom(pack, makePack(o)));
}

namespace {

// Stands, falls, walks, runs, stands ready, swings, and has three more for a spell.
// The sequence of each is its id, and ten times that for the spell's.
Model mover() {
    Model m;
    m.animations = {{0, 0, 1000, true, 0}, {1, 1, 3000, false, 0}, {4, 4, 1000, true, 2}, {5, 5, 1000, true, 8},
                    {25, 25, 1000, true, 0}, {16, 16, 800, false, 0}, {52, 52, 1000, true, 0}, {54, 54, 1200, false, 0}, {125, 125, 1000, true, 0}};
    return m;
}

PlaySegment segment(uint16_t sequence, uint32_t duration, bool loop, int32_t at = 0) { return {at, sequence, 0, 1.0f, duration, loop}; }

const std::vector<Act> kActs{
    {7, Act::When::WindUp, 2000, {segment(52, 1000, true)}, {}},
    {7, Act::When::Release, 1200, {segment(54, 1200, false)}, {}},
    {7, Act::When::Lasting, 5000, {segment(125, 1000, true)}, {}},
    {8, Act::When::WindUp, 2000, {segment(52, 1000, true)}, {segment(54, 1200, false)}},
    {9, Act::When::Lasting, 0, {segment(125, 1000, true)}, {}},
    {kMelee, Act::When::Release, 800, {segment(16, 800, false)}, {}},
};

uint16_t doing(CreatureMotion& m, double ms, float speed = 0) { return m.at(ms, speed).now.sequence; }

}  // namespace

TEST_CASE("an ability moves its caster for the cast of its name", "[preview][enemies]") {
    TempFile file(makePack({.actWhen = 1}));
    PreviewPack pack;
    REQUIRE(pack.load(file.name()));
    const Caster& boss = pack.casters()[0];
    const auto playedFor = [&](uint32_t spell, uint32_t moves) {
        Ability a;
        a.spell = spell;
        a.moves = moves;
        a.castMs = 500;
        return motionFor(pack, a, boss).at(600, 0).now.time;
    };
    CHECK(playedFor(100, 0) == Approx(100));                   // since it was cast
    CHECK(playedFor(55, 100) == Approx(100));
    CHECK(playedFor(55, 0) == Approx(600));                    // just standing
}

TEST_CASE("a creature moves with its casts", "[preview][enemies]") {
    const Model model = mover();
    CreatureMotion m(model, kActs, {{7, 10000, 12000, true}});
    CHECK(doing(m, 9999) == 0);
    CHECK(doing(m, 10000) == 52);
    CHECK(m.at(11500, 0).now.time == Approx(500));             // it goes round
    CHECK(doing(m, 12000) == 54);
    CHECK(m.at(12700, 0).now.time == Approx(700));
    CHECK(doing(m, 13300) == 125);                             // let go, and now it lasts
    CHECK(doing(m, 16999) == 125);
    CHECK(doing(m, 17000) == 0);
    CHECK(doing(m, 11000) == 52);                              // going back shows the same
    CHECK(doing(m, 10500, 5) == 52);                           // also on the move

    CreatureMotion stopped(model, kActs, {{7, 10000, 11000, false}});
    CHECK(doing(stopped, 10900) == 52);
    CHECK(doing(stopped, 11000) == 0);
    CreatureMotion instant(model, kActs, {{7, 10000, 10000, true}});
    CHECK(doing(instant, 10100) == 54);
    CreatureMotion follows(model, kActs, {{8, 10000, 12000, true}});
    CHECK(doing(follows, 12500) == 54);                        // its own end, of an act without a release
    CHECK(doing(follows, 13300) == 0);
    CreatureMotion endless(model, kActs, {{9, 10000, 10000, true}});
    CHECK(doing(endless, 15000) == 125);
    CHECK(doing(endless, 17000) == 0);                         // the log doesn't say when; not for ever
}

TEST_CASE("the newest cast shows, and a swing only between them", "[preview][enemies]") {
    const Model model = mover();
    CreatureMotion m(model, kActs, {{kMelee, 11000, 11000, true}, {7, 10000, 12000, true}, {8, 13000, 15000, true}, {kMelee, 30000, 30000, true}});
    CHECK(doing(m, 11100) == 52);
    CHECK(doing(m, 13500) == 52);
    CHECK(doing(m, 20000) == 0);
    CHECK(doing(m, 27000) == 25);                              // about to fight
    CHECK(doing(m, 30100) == 16);
    CHECK(doing(m, 31000) == 25);
    CHECK(doing(m, 35000) == 0);
}

TEST_CASE("a creature on the move walks or runs, at the pace of the ground", "[preview][enemies]") {
    const Model model = mover();
    CreatureMotion m(model, kActs, {});
    CHECK(doing(m, 0, 0.5f) == 0);                             // the log's own jitter
    CHECK(doing(m, 100, 2) == 4);
    CHECK(doing(m, 200, 8) == 5);
    const double first = m.at(300, 8).now.time;
    CHECK(m.at(400, 8).now.time == Approx(first + 100));
    CHECK(m.at(500, 12).now.time == Approx(first + 250));      // faster ground, faster feet
    CHECK(m.at(500, 12).now.time == Approx(first + 250));      // paused
    Model sits = mover();
    std::erase_if(sits.animations, [](const Animation& a) { return a.id == 4 || a.id == 5; });
    CreatureMotion slides(sits, kActs, {});
    CHECK(doing(slides, 100, 8) == 0);
}

TEST_CASE("a creature falls once and stays down", "[preview][enemies]") {
    const Model model = mover();
    CreatureMotion m(model, kActs, {{7, 10000, 12000, true}});
    m.setDeath(11000);
    CHECK(doing(m, 10999) == 52);
    CHECK(m.at(12000, 0).now.sequence == 1);
    CHECK(m.at(12000, 0).now.time == Approx(1000));
    CHECK(m.at(60000, 5).now.time == Approx(3000));
    CHECK(m.fallMs() == 3000);
    CHECK(CreatureMotion{}.fallMs() == 0);
    CHECK(CreatureMotion{}.at(0, 0).share == 1.0f);
}

TEST_CASE("one animation runs into the next, except after a jump", "[preview][enemies]") {
    const Model model = mover();
    CreatureMotion m(model, kActs, {{7, 10000, 12000, true}});
    CHECK(m.at(9900, 0).share == 1.0f);                        // where a replay starts
    const BodyPose begins = m.at(10000, 0);
    CHECK(begins.share == 0.0f);
    CHECK(begins.before.sequence == 0);
    CHECK(m.at(10100, 0).share == Approx(0.5));
    CHECK(m.at(10200, 0).share == 1.0f);
    CHECK(m.at(12050, 0).share == 1.0f);                       // more than a moment later
    CHECK(m.at(10050, 0).share == 1.0f);                       // back
}

TEST_CASE("a creature is posed between two animations", "[preview][enemies]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    Model model = *pack.model(pack.casters()[0].model);
    model.animations = {{4, 4, 1000, true, 2}, {0, 3, 1000, true, 0}};
    model.bones[0].translation.keys = {{3, {0}, {0, 0, 2}}, {4, {0}, {0, 0, 6}}};
    const Reach stands = reachOf(model);                       // as it stands, not as it is stored
    CHECK(stands.high[2] == Approx(0).margin(0.001));          // these corners hang on no bone
    std::vector<EffectVertex> corners(model.vertices, model.vertices + model.vertexCount);
    for (EffectVertex& v : corners) v.weights[0] = 255;
    model.vertices = corners.data();
    CHECK(reachOf(model).high[2] == Approx(2));
    CHECK(reachOf(model).low[2] == Approx(2));
}

TEST_CASE("a sliding texture is moved before it is enlarged", "[preview][scene]") {
    // Hammer of Conviction's cone edge: a thin strip of the texture, moved to the
    // middle and then widened eight times
    Model model;
    UvTrack track;
    track.translation.keys = {{0, {0}, {-0.07f, 0.25f, 0.0f}}};
    track.scale.keys = {{0, {0}, {8.0f, 1.0f, 1.0f}}};
    model.uvTracks = {track};
    EffectScene::Instance instance;
    instance.model = &model;
    const auto uv = EffectScene::uvTransform(instance, 0);
    const auto across = [&](float u, float v) { return uv[0] * u + uv[2] * v + uv[4]; };
    REQUIRE(across(0.57f, 0.5f) == Approx(0.5).margin(0.001));
    REQUIRE(across(0.60f, 0.5f) == Approx(0.74).margin(0.001));
    REQUIRE(uv[1] * 0.57f + uv[3] * 0.5f + uv[5] == Approx(0.75));
}

TEST_CASE("a plan's cast plays its two halves, each from its own moment", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));                   // something on the target only
    AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastStart);
    note.anchor = TriggerAnchor::CasterFacing;
    note.effectHalf = EffectHalf::Boss;
    CHECK_FALSE(canPlay(pack, note));
    // A cast at nobody has only the boss to show it on
    note.effectHalf = EffectHalf::Alone;
    CHECK(canPlay(pack, note));
    note = noteOn(TriggerTiming::OnCastSuccess);
    note.effectHalf = EffectHalf::Landing;
    REQUIRE(canPlay(pack, note));
    const auto plays = notePlays(pack, {note}, {sampleAt(30000, 1, 0, 0)});
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].startMs + plays[0].ability->items[0].start == 30000);
    note.spell_id = 999;
    CHECK_FALSE(canPlay(pack, note));
    note.effectName = pack.abilities()[0].name;            // cast as another spell of the same name
    CHECK(canPlay(pack, note));
}

TEST_CASE("what lands comes when the cast is done, whatever was there before", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack({.windUp = true})));
    AutoAnnotationTrigger note = noteOn(TriggerTiming::OnCastSuccess);
    note.effectHalf = EffectHalf::Landing;
    note.durationMs = 9000;
    const auto plays = notePlays(pack, {note}, {sampleAt(30000, 1, 0, 0)});
    REQUIRE(plays.size() == 1);
    const auto& items = plays[0].ability->items;
    REQUIRE(items.size() == 2);
    CHECK(plays[0].startMs + items[0].start == 29500);
    CHECK(plays[0].startMs + items[0].end == 30000);
    CHECK(plays[0].startMs + items[1].start == 30000);
    CHECK(plays[0].startMs + items[1].end == 39000);
}

TEST_CASE("a plan's landing points away from whoever cast it", "[preview][notes]") {
    PreviewPack pack;
    REQUIRE(loadFrom(pack, makePack()));
    AutoAnnotationTrigger note = noteOn(TriggerTiming::DuringDebuff);
    note.anchor = TriggerAnchor::SourceToTarget;
    note.effectHalf = EffectHalf::Landing;
    CachedAnnotationEvent east = sampleAt(30000, 0, 4000, 7);
    east.worldY = -20;                                     // the game's y runs west
    east.hasSourcePosition = true;
    const auto plays = notePlays(pack, {note}, {east});
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].stage.places[0].targetYaw == Approx(-1.5708).margin(0.001));
    CHECK(plays[0].startMs + plays[0].ability->items[0].start == 30000);
    CHECK(plays[0].ability->items[0].end - plays[0].ability->items[0].start == 4000);
}

// What a plan can show of each cast in the real packs: AWL_PACKS names their folder
TEST_CASE("survey of what plan notes play", "[.][plan-effects-survey]") {
    const char* folder = std::getenv("AWL_PACKS");
    REQUIRE(folder);
    for (const auto& file : std::filesystem::directory_iterator(folder)) {
        PreviewPack pack;
        if (file.path().extension() != ".awap" || !pack.load(file.path().string())) continue;
        std::printf("== %s %u\n", pack.encounterName().c_str(), pack.encounterId());
        for (const Ability& a : pack.abilities()) {
            AutoAnnotationTrigger n = noteOn(TriggerTiming::OnCastStart);
            n.spell_id = a.moves ? a.moves : a.spell;
            n.anchor = TriggerAnchor::CasterFacing;
            n.effectHalf = EffectHalf::Boss;
            const bool boss = canPlay(pack, n);
            n.effectHalf = EffectHalf::Alone;
            const bool alone = canPlay(pack, n);
            n.anchor = TriggerAnchor::Target;
            n.timing = TriggerTiming::OnCastSuccess;
            n.effectHalf = EffectHalf::Landing;
            std::printf("%u|%u|%s|%zu items|boss %d landing %d alone %d\n", a.spell, n.spell_id, a.name.c_str(), a.items.size(), boss, canPlay(pack, n), alone);
            std::printf("items|%u", pack.encounterId());
            for (const TimelineItem& i : a.items) std::printf("|%u:%d", i.spell, static_cast<int>(i.on));
            std::printf("|%s|%u|%u\n", a.name.c_str(), a.spell, a.moves);
        }
    }
}

// Whether the app can read everything in the real packs: AWL_PACKS names their folder
TEST_CASE("every model of the packs can be read", "[.][packs-readable]") {
    const char* folder = std::getenv("AWL_PACKS");
    REQUIRE(folder);
    for (const auto& file : std::filesystem::directory_iterator(folder)) {
        PreviewPack pack;
        if (file.path().extension() != ".awap" || !pack.load(file.path().string())) continue;
        for (const Ability& a : pack.abilities()) {
            for (const TimelineItem& i : a.items) {
                INFO(pack.encounterName() << ": " << a.name << " " << a.spell << ", model " << i.model);
                CHECK(pack.model(i.model));
            }
        }
    }
}
