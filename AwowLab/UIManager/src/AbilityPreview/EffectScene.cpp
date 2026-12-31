#include "AbilityPreview/EffectScene.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace ability_preview {

namespace {

constexpr double kStepMs = 1000.0 / 48.0;
constexpr double kTailMs = 1500.0;            // how long an ended item may take to leave
constexpr size_t kMaxParticles = 600;         // per emitter
constexpr int64_t kChapter = 480;             // steps, 10 seconds, see startChapter

// The stage: the boss on the right, what it aims at in front of the camera
constexpr Vec3 kTarget{16.0f, 5.6f, 0.0f};
constexpr Vec3 kBoss{25.0f, -5.0f, 0.0f};
constexpr float kTargetChest = 1.2f;
constexpr float kTowering = 6.0f;             // yards; a caster this tall hovers
constexpr float kHover = 1.0f;
constexpr float kApart = 2.0f;                // yards between creatures an ability brings in
// How long effect_meshes.py makes a beam, along +X
constexpr float kBeamLength = 14.0f;
constexpr int32_t kGroundAttachment = 19;     // -1 is the unit's own origin
constexpr int32_t kDefaultMissileAttachment = 34;

constexpr float kZero[4] = {0, 0, 0, 0};
constexpr float kOnes[4] = {1, 1, 1, 1};
constexpr float kNoTurn[4] = {0, 0, 0, 1};

Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float length(const Vec3& a) { return std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); }
Vec3 normalise(const Vec3& a) {
    const float l = length(a);
    return l > 0.0f ? Vec3{a[0] / l, a[1] / l, a[2] / l} : a;
}
Vec3 axis(const Mat4& m, int column) { return {m[column * 4], m[column * 4 + 1], m[column * 4 + 2]}; }
Vec3 transformDirection(const Mat4& m, const Vec3& p) {
    Vec3 o{};
    for (int r = 0; r < 3; ++r) o[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2];
    return o;
}

Mat4 compose(const Vec3& t, const Vec4& q, const Vec3& s) {
    const auto [x, y, z, w] = q;
    return {(1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0,
            2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z + x * w) * s[1], 0,
            2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0,
            t[0], t[1], t[2], 1};
}

Vec4 quatMultiply(const Vec4& a, const Vec4& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
Vec4 axisQuat(int axis, float angle) {
    Vec4 q{0, 0, 0, std::cos(angle / 2)};
    q[axis] = std::sin(angle / 2);
    return q;
}

// Mulberry32, as in viewer.js, so both draw the same particles
float random01(uint32_t& state) {
    state += 0x6D2B79F5u;
    uint32_t t = (state ^ (state >> 15)) * (1u | state);
    t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
    return static_cast<float>((t ^ (t >> 14)) / 4294967296.0);
}

// How many steps back anything a model's emitters put out can still be there from
int64_t stepsOfPast(const Model& m) {
    float longest = 0;
    for (const Emitter& e : m.emitters) {
        for (const Track::Keys& k : e.life.keys) {
            for (const float life : k.values) longest = std::max(longest, life + std::abs(e.lifeVariation));
        }
    }
    return static_cast<int64_t>(std::min(longest, 3600.0f) * 1000.0 / kStepMs) + 2;
}

// Every ten seconds an effect draws its luck anew, by nothing but how far in it is. So a moment far in looks the same
// whether it was played up to or jumped to, without all that came before.
void startChapter(EffectScene::Instance& n, size_t index, int64_t chapter) {
    n.random = static_cast<uint32_t>(1000 + index) + static_cast<uint32_t>(chapter) * 0x9E3779B9u;
    for (EffectScene::EmitterState& e : n.emitters) e.owed = random01(n.random);
}

double wrap(double value, double period) {
    if (period <= 0.0) return 0.0;
    const double r = std::fmod(value, period);
    return r < 0.0 ? r + period : r;
}

void curveAt(const Curve& c, float x, int width, const float* fallback, float* out) {
    if (c.times.empty()) {
        std::copy_n(fallback, width, out);
        return;
    }
    size_t i = 0;
    while (i + 1 < c.times.size() && c.times[i + 1] <= x) ++i;
    const float* a = &c.values[i * width];
    if (i + 1 == c.times.size() || x <= c.times[i]) {
        std::copy_n(a, width, out);
        return;
    }
    const float f = (x - c.times[i]) / (c.times[i + 1] - c.times[i]);
    for (int k = 0; k < width; ++k) out[k] = a[k] + (a[width + k] - a[k]) * f;
}

Vec3 sample3(const Track& t, const Clock& c, const Model& m, const float* fallback) {
    Vec3 v;
    sample(t, c, m.loops, 3, fallback, v.data());
    return v;
}
Vec4 sampleQuat(const Track& t, const Clock& c, const Model& m) {
    Vec4 v;
    sample(t, c, m.loops, 4, kNoTurn, v.data());
    return v;
}
float sample1(const Track& t, const Clock& c, const Model& m, float fallback) {
    float v;
    sample(t, c, m.loops, 1, &fallback, &v);
    return v;
}

const PlaySegment& segmentAt(const std::vector<PlaySegment>& list, double t) {
    const PlaySegment* current = &list.front();
    for (const PlaySegment& s : list) {
        if (s.at <= t) current = &s;
    }
    return *current;
}

// turn: yaw, pitch, roll, scale on top of the item's own
Mat4 place(const TimelineItem& i, const Vec3& at, const std::array<float, 4>& turn = {0, 0, 0, 1}) {
    const float s = i.scale * turn[3];
    const Vec4 q = quatMultiply(quatMultiply(axisQuat(2, i.yaw + turn[0]), axisQuat(1, i.pitch + turn[1])),
                                axisQuat(0, i.roll + turn[2]));
    return compose(at, q, {s, s, s});
}

// Bones flagged to face the camera: all three axes, or about one of their own
void faceCamera(Mat4& m, uint32_t flags, const Vec3& face, const Vec3& up) {
    const Vec3 size{length(axis(m, 0)), length(axis(m, 1)), length(axis(m, 2))};
    Vec3 x, y, z;
    if (flags & 0x8) {
        x = face;
        y = normalise(cross(up, x));
        z = cross(x, y);
    } else if (flags & 0x10) {
        x = normalise(axis(m, 0));
        y = normalise(cross(face, x));
        z = cross(x, y);
    } else if (flags & 0x20) {
        y = normalise(axis(m, 1));
        z = normalise(cross(face, y));
        x = cross(y, z);
    } else {
        z = normalise(axis(m, 2));
        y = normalise(cross(z, face));
        x = cross(y, z);
    }
    for (int k = 0; k < 3; ++k) {
        m[k] = x[k] * size[0];
        m[4 + k] = y[k] * size[1];
        m[8 + k] = z[k] * size[2];
    }
}

}  // namespace

Mat4 multiply(const Mat4& a, const Mat4& b) {
    Mat4 o{};
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
        }
    }
    return o;
}

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    const Vec3 d = transformDirection(m, p);
    return {d[0] + m[12], d[1] + m[13], d[2] + m[14]};
}

Camera Camera::look(const Vec3& eye, const Vec3& at, float verticalFov, float aspect) {
    constexpr float kNear = 0.5f, kFar = 1500.0f;
    Camera c;
    c.eye = eye;
    c.back = normalise(sub(eye, at));
    c.right = normalise(cross({0, 0, 1}, c.back));
    c.up = cross(c.back, c.right);
    const auto shift = [&](const Vec3& v) { return -(v[0] * eye[0] + v[1] * eye[1] + v[2] * eye[2]); };
    c.view = {c.right[0], c.up[0], c.back[0], 0, c.right[1], c.up[1], c.back[1], 0,
              c.right[2], c.up[2], c.back[2], 0, shift(c.right), shift(c.up), shift(c.back), 1};
    const float f = 1.0f / std::tan(verticalFov / 2.0f);
    c.projection = {f / aspect, 0, 0, 0, 0, -f, 0, 0, 0, 0, kFar / (kNear - kFar), -1, 0, 0, kFar * kNear / (kNear - kFar), 0};
    return c;
}

float pullBack(const Camera& camera, const std::vector<Vec3>& points, float margin) {
    const float across = margin / camera.projection[0], upward = margin / -camera.projection[5];
    float back = -std::numeric_limits<float>::max();
    for (const Vec3& p : points) {
        const Vec3 seen = transformPoint(camera.view, p);   // the camera looks down -Z
        back = std::max({back, std::abs(seen[0]) / across + seen[2], std::abs(seen[1]) / upward + seen[2]});
    }
    return back;
}

void sample(const Track& track, const Clock& clock, const std::vector<uint32_t>& loops, int width,
            const float* fallback, float* out) {
    const bool global = track.globalLoop >= 0;
    const uint16_t wanted = global ? 0 : clock.sequence;
    const auto keys = std::find_if(track.keys.begin(), track.keys.end(),
                                   [&](const Track::Keys& k) { return k.sequence == wanted; });
    if (keys == track.keys.end()) {
        std::copy_n(fallback, width, out);
        return;
    }
    const double t = global ? wrap(clock.loopTime, loops[track.globalLoop]) : clock.time;
    // The last key at or before t, or the first
    const auto after = std::upper_bound(keys->times.begin(), keys->times.end(), t,
                                        [](double value, uint32_t key) { return value < key; });
    const size_t i = after == keys->times.begin() ? 0 : static_cast<size_t>(after - keys->times.begin()) - 1;
    const float* a = &keys->values[i * width];
    if (!track.interpolate || i + 1 >= keys->times.size() || t <= keys->times[i]) {
        std::copy_n(a, width, out);
        return;
    }
    const float* b = a + width;
    const float f = static_cast<float>((t - keys->times[i]) / (keys->times[i + 1] - keys->times[i]));
    if (width != 4) {
        for (int k = 0; k < width; ++k) out[k] = a[k] + (b[k] - a[k]) * f;
        return;
    }
    // Rotations: the short way round, kept at unit length
    const float sign = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0.0f ? -1.0f : 1.0f;
    float sum = 0.0f;
    for (int k = 0; k < 4; ++k) {
        out[k] = a[k] * (1 - f) + b[k] * f * sign;
        sum += out[k] * out[k];
    }
    if (sum <= 0.0f) {
        std::copy_n(kNoTurn, 4, out);
        return;
    }
    for (int k = 0; k < 4; ++k) out[k] /= std::sqrt(sum);
}

bool clockAt(const TimelineItem& item, double time, Clock& out) {
    const double since = time - item.start, after = time - item.end;
    if (since < 0.0 || after > kTailMs || item.play.empty()) return false;
    const bool releasing = after >= 0.0 && !item.release.empty();
    const double t = releasing ? after : since;
    const PlaySegment& s = segmentAt(releasing ? item.release : item.play, t);

    double at = s.from + (t - s.at) * s.speed;
    at = s.loop ? wrap(at, s.duration) : std::clamp(at, 0.0, static_cast<double>(s.duration));

    // The playback speed drives the free-running loops too: a negative one
    // reverses a texture scroll that has no other animation, which is how
    // Heavenfall's beam comes to fall
    double loopTime = 0.0;
    const double stop = releasing ? static_cast<double>(item.end) - item.start : since;
    for (size_t i = 0; i < item.play.size(); ++i) {
        const double to = i + 1 < item.play.size() ? std::min<double>(item.play[i + 1].at, stop) : stop;
        loopTime += std::max(0.0, to - item.play[i].at) * item.play[i].speed;
    }
    if (releasing) loopTime += after * s.speed;
    out = {s.sequence, at, loopTime};
    return true;
}

void EffectScene::add(const Model& model, const TimelineItem* source, float lift) {
    Instance n;
    n.model = &model;
    if (source) n.source = n.item = *source;
    n.lift = lift;
    n.bones.resize(model.bones.size());
    n.emitters.resize(model.emitters.size());
    instances_.push_back(std::move(n));
}

namespace {

Clock standing(const Model& model) {
    const Animation* stand = model.animation(0);
    return {stand ? stand->sequence : model.animations.empty() ? uint16_t(0) : model.animations.front().sequence, 0.0, 0.0};
}

bool same(const Clock& a, const Clock& b) { return a.sequence == b.sequence && a.time == b.time && a.loopTime == b.loopTime; }

// Every bone's place in the model; `face` and `up` are the camera's axes there, for bones
// that turn to it
void poseBones(const Model& m, const BodyPose& pose, const Vec3& face, const Vec3& up, std::vector<Mat4>& bones) {
    for (size_t i = 0; i < m.bones.size(); ++i) {
        const Bone& b = m.bones[i];
        Vec3 t = sample3(b.translation, pose.now, m, kZero), s = sample3(b.scale, pose.now, m, kOnes);
        Vec4 q = sampleQuat(b.rotation, pose.now, m);
        if (pose.share < 1.0f) {
            const Vec3 t0 = sample3(b.translation, pose.before, m, kZero), s0 = sample3(b.scale, pose.before, m, kOnes);
            const Vec4 q0 = sampleQuat(b.rotation, pose.before, m);
            const float side = q[0] * q0[0] + q[1] * q0[1] + q[2] * q0[2] + q[3] * q0[3] < 0.0f ? -1.0f : 1.0f;
            const float mine = pose.share, others = 1.0f - pose.share;
            for (int k = 0; k < 3; ++k) {
                t[k] = t[k] * mine + t0[k] * others;
                s[k] = s[k] * mine + s0[k] * others;
            }
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                q[k] = q[k] * mine + q0[k] * others * side;
                sum += q[k] * q[k];
            }
            if (sum > 0.0f) for (float& v : q) v /= std::sqrt(sum);
        }
        for (int k = 0; k < 3; ++k) t[k] += b.pivot[k];
        Mat4 bone = compose(t, q, s);
        if (b.parent >= 0) bone = multiply(bones[b.parent], bone);
        if (b.flags & 0x78) faceCamera(bone, b.flags, face, up);
        // Children compose from this finished matrix, pivot already undone
        const Vec3 shift = transformDirection(bone, {-b.pivot[0], -b.pivot[1], -b.pivot[2]});
        for (int k = 0; k < 3; ++k) bone[12 + k] += shift[k];
        bones[i] = bone;
    }
}

}  // namespace

Reach reachOf(const Model& model) {
    std::vector<Mat4> bones(model.bones.size());
    poseBones(model, {standing(model), {}, 1.0f}, {1, 0, 0}, {0, 0, 1}, bones);
    Reach r;
    for (uint32_t i = 0; i < model.vertexCount; ++i) {
        const EffectVertex& v = model.vertices[i];
        const Vec3 at{v.position[0], v.position[1], v.position[2]};
        Vec3 p{};
        float held = 0.0f;
        for (int k = 0; k < 4; ++k) {
            if (v.weights[k] == 0 || v.bones[k] >= bones.size()) continue;
            const float w = static_cast<float>(v.weights[k]) / 255.0f;
            const Vec3 moved = transformPoint(bones[v.bones[k]], at);
            for (int c = 0; c < 3; ++c) p[c] += moved[c] * w;
            held += w;
        }
        if (held <= 0.0f) p = at;
        for (int c = 0; c < 3; ++c) {
            r.low[c] = i == 0 ? p[c] : std::min(r.low[c], p[c]);
            r.high[c] = i == 0 ? p[c] : std::max(r.high[c], p[c]);
        }
    }
    return r;
}

// How far a model reaches to either side
float halfWidth(const Model& model, float scale) {
    const Reach r = reachOf(model);
    return std::max({0.0f, -r.low[1], r.high[1]}) * scale;
}

// The creatures an ability brings in stand in a row, each with the room it takes and clear
// of the boss. A pack has them a few yards apart whatever their size.
void EffectScene::lineUp() {
    std::vector<std::pair<Instance*, float>> row;
    float across = -kApart;
    for (Instance& n : instances_) {
        if (!n.source || !isCreature(n.source->model) || n.source->on != TimelineItem::On::Target) continue;
        row.emplace_back(&n, halfWidth(*n.model, n.source->scale));
        across += 2.0f * row.back().second + kApart;
    }
    if (row.empty()) return;
    const Place& at = stage_.places.front();
    float left = across / 2.0f;
    if (body_ && !stage_.body) left += std::max(0.0f, at.caster[1] + halfWidth(*body_, bodyScale_) + kApart - (at.target[1] - left));
    for (auto& [n, half] : row) {
        n->aside = left - half - n->source->offset[1];
        left -= 2.0f * half + kApart;
    }
}

void EffectScene::addItems(const PreviewPack& pack, const Ability& ability, float lift) {
    for (const TimelineItem& item : ability.items) {
        // Keeps coplanar ground effects from flickering through each other
        lift += 0.002f;
        const bool caster = item.on != TimelineItem::On::Target, target = item.on != TimelineItem::On::Caster;
        const bool shown = isBeam(item.model) ? stage_.facesFarEnd || (stage_.hasCaster && stage_.hasTarget)
                                              : (!caster || stage_.hasCaster) && (!target || stage_.hasTarget);
        if (!shown) continue;
        if (const Model* model = pack.model(item.model)) add(*model, &item, lift);
        else continue;
        if (isCreature(item.model) && !creaturesMove_) {
            for (PlaySegment& s : instances_.back().item.play) s.speed = 0.0f;
        }
    }
    lengthMs_ = ability.lengthMs;
    lineUp();
    for (Instance& n : instances_) {
        if (n.source) aim(n, stage_.places.front());
    }
}

void EffectScene::aim(Instance& n, const Place& at) const {
    const Mat4 facing = compose({}, axisQuat(2, at.casterYaw), {1, 1, 1});
    const auto onCaster = [&](int32_t attachment) {
        if (attachment < 0 || attachment == kGroundAttachment) return at.caster;   // what lies on the floor stays there
        Vec3 p{0, 0, body_ ? hover_ : kTargetChest};
        if (body_) {
            const auto it = body_->attachments.find(attachment);
            if (it != body_->attachments.end()) for (int k = 0; k < 3; ++k) p[k] += it->second[k] * bodyScale_;
        }
        p = transformDirection(facing, p);
        for (int k = 0; k < 3; ++k) p[k] += at.caster[k];
        return p;
    };
    const auto onTarget = [&](int32_t attachment) {
        Vec3 p = at.target;
        if (attachment >= 0 && attachment != kGroundAttachment) p[2] += kTargetChest;
        return p;
    };

    const TimelineItem& source = *n.source;
    const bool missile = source.on == TimelineItem::On::Missile;
    const bool caster = source.on == TimelineItem::On::Caster;
    n.item.yaw = source.yaw + (caster || missile ? at.casterYaw : at.targetYaw);
    n.to = caster ? onCaster(source.attachment) : onTarget(source.attachment);
    // Offsets are in their unit's own frame: front, left, up
    const Vec3 offset = transformDirection(caster ? facing : compose({}, axisQuat(2, at.targetYaw), {1, 1, 1}), source.offset);
    for (int k = 0; k < 3; ++k) n.to[k] += offset[k];
    n.to[1] += n.aside;
    n.to[2] += n.lift;
    n.from = n.to;
    if (missile) {
        n.from = onCaster(source.fromAttachment > 0 ? source.fromAttachment : kDefaultMissileAttachment);
        const Vec3 o = transformDirection(facing, source.castOffset);
        for (int k = 0; k < 3; ++k) n.from[k] += o[k];
    }
    if (isBeam(source.model)) {
        // From wherever this caster's chest is, down or up to the target's
        const Vec3 end = onTarget(source.attachment);
        const float x = end[0] - n.to[0], y = end[1] - n.to[1], z = end[2] - n.to[2];
        const float flat = std::hypot(x, y);
        n.item.yaw = std::atan2(y, x);
        n.item.pitch = -std::atan2(z, flat);
        n.item.scale = source.scale * std::hypot(flat, z) / kBeamLength;
    }
}

Place EffectScene::placeAt(double time) const {
    const std::vector<Place>& all = stage_.places;
    const auto after = std::upper_bound(all.begin(), all.end(), time, [](double t, const Place& p) { return t < p.ms; });
    if (after == all.begin()) return all.front();
    if (after == all.end()) return all.back();
    const Place& a = *(after - 1);
    const Place& b = *after;
    const float f = static_cast<float>((time - a.ms) / (b.ms - a.ms));
    Place p = a;
    for (int k = 0; k < 3; ++k) {
        p.caster[k] += (b.caster[k] - a.caster[k]) * f;
        p.target[k] += (b.target[k] - a.target[k]) * f;
    }
    constexpr float kPi = 3.14159265358979f;
    p.casterYaw += std::remainder(b.casterYaw - a.casterYaw, 2.0f * kPi) * f;   // the short way round
    p.targetYaw += std::remainder(b.targetYaw - a.targetYaw, 2.0f * kPi) * f;
    return p;
}

// Standing still until poseBody says otherwise
void EffectScene::addBody(const Model& model) {
    add(model, nullptr, 0.0f);
    Instance& body = instances_.back();
    body.item.start = -1;
    body.item.end = INT32_MAX;
    body.body = {standing(model), {}, 1.0f};
}

void EffectScene::poseBody(const BodyPose& pose) {
    Instance& n = instances_.front();
    n.still = n.still && same(n.body.now, pose.now) && n.body.share == pose.share && (pose.share >= 1.0f || same(n.body.before, pose.before));
    n.body = pose;
}

void EffectScene::standStill() { poseBody({standing(*instances_.front().model), {}, 1.0f}); }

void EffectScene::moveBody(const Vec3& at, float yaw, float scale) {
    Instance& body = instances_.front();
    body.item.yaw = yaw;
    body.item.scale = scale;
    body.from = body.to = at;
}

void EffectScene::turnCaster(float yaw) {
    if (stage_.places.empty() || std::abs(yaw - stage_.places.front().casterYaw) < 1e-4f) return;
    for (Place& p : stage_.places) {
        const float reach = std::hypot(p.target[0] - p.caster[0], p.target[1] - p.caster[1]);
        p.casterYaw = yaw;
        if (stage_.facesFarEnd) p.target = {p.caster[0] + std::cos(yaw) * reach, p.caster[1] + std::sin(yaw) * reach, p.target[2]};
    }
    for (Instance& n : instances_) {
        if (n.source) aim(n, stage_.places.front());
    }
}

bool EffectScene::openBody(const PreviewPack& pack, const Caster& who) {
    close();
    const Model* model = pack.model(who.model);
    if (!model) return false;
    addBody(*model);
    restart();
    return true;
}

bool EffectScene::open(const PreviewPack& pack, const Ability& ability, const Caster& who) {
    close();
    const Model* boss = pack.model(who.model);
    if (!boss) return false;
    casterHeight_ = std::max(0.0f, reachOf(*boss).high[2] * who.scale);
    body_ = boss;
    bodyScale_ = who.scale;
    hover_ = casterHeight_ > kTowering ? kHover : 0.0f;
    const float yaw = std::atan2(kTarget[1] - kBoss[1], kTarget[0] - kBoss[0]);
    stage_ = {{{0.0, kBoss, kTarget, yaw}}, true, true};

    addBody(*boss);
    moveBody({kBoss[0], kBoss[1], kBoss[2] + hover_}, yaw, who.scale);

    addItems(pack, ability, 0.018f);
    restart();
    return true;
}

bool EffectScene::openOnMap(const PreviewPack& pack, const Ability& ability, MapStage stage) {
    close();
    if (stage.places.empty()) return false;
    stage_ = std::move(stage);
    body_ = stage_.body;
    bodyScale_ = stage_.bodyScale;
    // Above the map's own floor and the notes drawn on it, as seen from far off
    addItems(pack, ability, 0.12f);
    restart();
    return !instances_.empty();
}

void EffectScene::close() {
    instances_.clear();
    stage_ = {};
    body_ = nullptr;
    bodyScale_ = 1;
    hover_ = 0;
    lengthMs_ = 0;
    casterHeight_ = 0;
    ticks_ = -1;
    time_ = 0;
}

void EffectScene::restart() {
    ticks_ = -1;
    for (size_t i = 0; i < instances_.size(); ++i) {
        instances_[i].random = static_cast<uint32_t>(1000 + i);
        for (EmitterState& e : instances_[i].emitters) {
            e.live.clear();
            e.owed = 0;
        }
    }
}

void EffectScene::seek(double ms, const Camera& camera) {
    const double end = lengthMs_;
    time_ = std::clamp(ms, 0.0, end);
    const int64_t wanted = std::llround(time_ / kStepMs);
    if (wanted < ticks_) restart();
    for (size_t index = 0; index < instances_.size(); ++index) {
        Instance& n = instances_[index];
        // Only what has particles needs its past; the rest is posed below
        if (n.emitters.empty()) continue;
        int64_t tick = ticks_ + 1;
        const int64_t start = (wanted - stepsOfPast(*n.model)) / kChapter * kChapter;
        if (start > tick) {
            tick = start;
            for (EmitterState& e : n.emitters) e.live.clear();
        }
        for (; tick <= wanted; ++tick) {
            if (tick > 0 && tick % kChapter == 0) startChapter(n, index, tick / kChapter);
            const double t = static_cast<double>(tick) * kStepMs;
            pose(n, t, camera);
            if (n.visible) step(n, t, static_cast<float>(kStepMs / 1000.0));
        }
    }
    ticks_ = std::max(ticks_, wanted);
    for (Instance& i : instances_) pose(i, time_, camera);
}

std::vector<Vec3> EffectScene::extent(const Camera& camera) {
    constexpr int kMoments = 24;
    constexpr uint32_t kPerBatch = 60;       // a sample; effects are far bigger than their triangles
    constexpr float kFaint = 0.05f;
    constexpr float kLowest = -0.5f;         // the floor hides what is further down
    constexpr float kHighest = 25.0f;        // what comes from the sky may come from out of the picture
    std::vector<Vec3> points;
    for (int moment = 0; moment <= kMoments; ++moment) {
        const double t = static_cast<double>(lengthMs_) * moment / kMoments;
        for (Instance& n : instances_) {
            pose(n, t, camera);
            if (!n.visible) continue;
            // Some effects are nothing but particles: a meteor is where its emitters are
            for (const Emitter& e : n.model->emitters) {
                if (t > n.item.end || sample1(e.enabled, n.clock, *n.model, 1) == 0.0f) continue;
                const Vec3 world = transformPoint(multiply(n.root, n.bones[e.bone]), e.position);
                if (world[2] > kLowest && world[2] < kHighest) points.push_back(world);
            }
            for (const Batch& b : n.model->batches) {
                if (colour(n, b)[3] < kFaint) continue;
                const uint32_t stride = std::max(1u, b.indexCount / kPerBatch);
                for (uint32_t i = 0; i < b.indexCount; i += stride) {
                    const EffectVertex& v = n.model->vertices[n.model->indices[b.firstIndex + i]];
                    const Vec3 at{v.position[0], v.position[1], v.position[2]};
                    Vec3 skinned{};
                    for (int k = 0; k < 4; ++k) {
                        if (v.weights[k] == 0) continue;
                        const Vec3 p = transformPoint(n.bones[v.bones[k]], at);
                        for (int a = 0; a < 3; ++a) skinned[a] += p[a] * static_cast<float>(v.weights[k]) / 255.0f;
                    }
                    const Vec3 world = transformPoint(n.root, skinned);
                    if (world[2] > kLowest && world[2] < kHighest) points.push_back(world);
                }
            }
        }
    }
    restart();
    seek(0, camera);
    return points;
}

void EffectScene::pose(Instance& n, double time, const Camera& camera) const {
    const TimelineItem& item = n.item;
    if (n.source) n.visible = clockAt(item, time, n.clock);
    else n.visible = true, n.clock = n.body.now;
    if (!n.visible) return;
    if (n.source && stage_.places.size() > 1) aim(n, placeAt(time));

    // An end animation fades the model itself; without one, fade it here
    const double after = time - item.end;
    const double fadeMs = item.release.empty() ? 300.0 : std::max(item.release.front().duration, 1u);
    n.fade = after > 0.0 ? static_cast<float>(std::max(0.0, 1.0 - after / fadeMs)) : 1.0f;

    if (item.on == TimelineItem::On::Missile) {
        const double flight = std::max(1.0, static_cast<double>(item.end) - item.start);
        const float p = static_cast<float>(std::clamp((time - item.start) / flight, 0.0, 1.0));
        Vec3 at;
        for (int k = 0; k < 3; ++k) at[k] = n.from[k] + (n.to[k] - n.from[k]) * p;
        std::array<float, 4> turn{0, 0, 0, 1};
        if (item.path.size() > 1) {
            const float f = p * static_cast<float>(item.path.size() - 1);
            const size_t i = std::min(static_cast<size_t>(f), item.path.size() - 2);
            std::array<float, 7> k;
            for (int c = 0; c < 7; ++c) k[c] = item.path[i][c] + (item.path[i + 1][c] - item.path[i][c]) * (f - static_cast<float>(i));
            const float cosYaw = std::cos(item.yaw), sinYaw = std::sin(item.yaw);
            at[0] += cosYaw * k[0] + sinYaw * k[1];
            at[1] += sinYaw * k[0] - cosYaw * k[1];
            at[2] += k[2];
            turn = {k[3], k[4], k[5], k[6]};
        }
        n.root = place(item, at, turn);
    } else {
        n.root = place(item, n.to);
    }

    if (n.still) return;

    // The camera's axes in the model's space, for bones that face it
    const auto intoModel = [&](const Vec3& v) {
        Vec3 o;
        for (int c = 0; c < 3; ++c) o[c] = n.root[c * 4] * v[0] + n.root[c * 4 + 1] * v[1] + n.root[c * 4 + 2] * v[2];
        return normalise(o);
    };
    poseBones(*n.model, n.source ? BodyPose{n.clock, {}, 1.0f} : n.body, intoModel(camera.back), intoModel(camera.up), n.bones);
    n.still = !n.source && std::ranges::none_of(n.model->bones, [](const Bone& b) { return (b.flags & 0x78) != 0; });
}

void EffectScene::step(Instance& n, double time, float dt) const {
    const Model& m = *n.model;
    const auto spread = [&] { return random01(n.random) * 2.0f - 1.0f; };
    for (size_t index = 0; index < m.emitters.size(); ++index) {
        const Emitter& d = m.emitters[index];
        EmitterState& e = n.emitters[index];
        const auto now = [&](const Track& t, float fallback) { return sample1(t, n.clock, m, fallback); };
        const bool local = (d.flags & 0x10) != 0;
        e.matrix = multiply(n.root, n.bones[d.bone]);
        e.size = std::cbrt(length(axis(e.matrix, 0)) * length(axis(e.matrix, 1)) * length(axis(e.matrix, 2)));

        const Vec3 gravity = d.gravityIsVector ? sample3(d.gravity, n.clock, m, kZero) : Vec3{0, 0, -now(d.gravity, 0)};
        for (Particle& p : e.live) {
            p.age += dt;
            for (int k = 0; k < 3; ++k) {
                p.velocity[k] = (p.velocity[k] + gravity[k] * dt) * std::max(0.0f, 1.0f - d.drag * dt);
                p.position[k] += p.velocity[k] * dt * (local ? 1.0f : p.size);
            }
            p.angle += p.spin * dt;
            for (int k = 0; k < 4; ++k) p.uv[k] += p.scroll[k] * dt;
        }
        std::erase_if(e.live, [](const Particle& p) { return p.age >= p.life; });

        if (time > n.item.end || now(d.enabled, 1) == 0.0f) {
            e.owed = 0;
            continue;
        }
        e.owed += std::max(0.0f, now(d.rate, 0) + d.rateVariation * spread()) * dt;
        // What a full emitter can't hold is dropped, not saved up
        e.owed = std::min(e.owed, static_cast<float>(kMaxParticles));
        while (e.owed >= 1.0f && e.live.size() < kMaxParticles) {
            e.owed -= 1.0f;
            Particle p;
            p.life = now(d.life, 0) + d.lifeVariation * spread();
            if (p.life <= 0.0f) continue;
            const float len = now(d.length, 0), width = now(d.width, 0);
            const float vertical = now(d.verticalRange, 0), horizontal = now(d.horizontalRange, 0), zSource = now(d.zSource, 0);
            const float speed = now(d.speed, 0) * (1.0f + now(d.speedVariation, 0) * spread());
            if (d.type == 2) {   // a sphere, or a shell of one
                const float radius = len + (width - len) * random01(n.random);
                const float polar = vertical * spread(), around = horizontal * spread();
                const Vec3 out{std::cos(polar) * std::cos(around), std::cos(polar) * std::sin(around), std::sin(polar)};
                p.position = {out[0] * radius, out[1] * radius, out[2] * radius};
                p.velocity = (d.flags & 0x100) ? Vec3{0, 0, 1} : out;
            } else {             // a flat rectangle
                const float x = spread(), y = spread();
                p.position = {len * 0.5f * x, width * 0.5f * y, 0};
                const float tilt = vertical * spread(), around = horizontal * spread();
                p.velocity = {std::cos(around) * std::sin(tilt), std::sin(around) * std::sin(tilt), std::cos(tilt)};
            }
            if (zSource > 0.001f) p.velocity = normalise(sub(p.position, {0, 0, zSource}));
            for (int k = 0; k < 3; ++k) {
                p.position[k] += d.position[k];
                p.velocity[k] *= speed;
            }
            if (!local) {
                p.position = transformPoint(e.matrix, p.position);
                p.velocity = transformDirection(e.matrix, p.velocity);
                if (e.size > 0.0f) for (float& v : p.velocity) v /= e.size;
            }
            const float size = d.sizeRange[0] + (d.sizeRange[1] - d.sizeRange[0]) * random01(n.random);
            p.size = e.size;
            p.stretch[0] = std::max(0.0f, 1.0f + d.scaleVariation[0] * spread()) * size;
            p.stretch[1] = (d.flags & 0x80000) ? std::max(0.0f, 1.0f + d.scaleVariation[1] * spread()) * size : p.stretch[0];
            p.angle = d.baseSpin + d.baseSpinVariation * spread();
            p.spin = d.spin + d.spinVariation * spread();
            if (d.flags & 0x10000) p.cell = static_cast<int>(random01(n.random) * static_cast<float>(d.rows * d.columns));
            for (float& v : p.uv) v = random01(n.random);
            for (int k = 0; k < 4; ++k) p.scroll[k] = d.scroll[k] + d.scroll[4 + k] * spread();
            e.live.push_back(p);
        }
    }
}

Vec4 EffectScene::colour(const Instance& n, const Batch& b) {
    const Model& m = *n.model;
    Vec4 c{1, 1, 1, n.fade};
    if (b.colour != kNone) {
        const Vec3 rgb = sample3(m.colours[b.colour].rgb, n.clock, m, kOnes);
        c = {rgb[0], rgb[1], rgb[2], n.fade * sample1(m.colours[b.colour].alpha, n.clock, m, 1)};
    }
    if (b.weight != kNone) c[3] *= sample1(m.weights[b.weight], n.clock, m, 1);
    return c;
}

std::array<float, 6> EffectScene::uvTransform(const Instance& n, uint16_t uvTrack) {
    if (uvTrack == kNone) return {1, 0, 0, 1, 0, 0};
    const Model& m = *n.model;
    const UvTrack& u = m.uvTracks[uvTrack];
    const Vec3 t = sample3(u.translation, n.clock, m, kZero), s = sample3(u.scale, n.clock, m, kOnes);
    const Vec4 q = sampleQuat(u.rotation, n.clock, m);
    const float a = 2.0f * std::atan2(q[2], q[3]), c = std::cos(a), d = std::sin(a);
    const std::array<float, 4> r{c * s[0], d * s[0], -d * s[1], c * s[1]};
    // Moved first, then sized and turned about the middle of the texture
    const float x = t[0] - 0.5f, y = t[1] - 0.5f;
    return {r[0], r[1], r[2], r[3], 0.5f + r[0] * x + r[2] * y, 0.5f + r[1] * x + r[3] * y};
}

void EffectScene::draws(const Camera& camera, std::vector<Draw>& out) const {
    out.clear();
    for (const Instance& n : instances_) {
        if (!n.visible) continue;
        for (const Batch& b : n.model->batches) out.push_back({&n, &b});
    }
    const auto solid = [](const Draw& d) { return d.batch->blend < 2; };
    const auto clear = std::stable_partition(out.begin(), out.end(), solid);
    const auto distance = [&](const Draw& d) {
        return length(sub({d.instance->root[12], d.instance->root[13], d.instance->root[14]}, camera.eye));
    };
    std::stable_sort(clear, out.end(), [&](const Draw& a, const Draw& b) {
        if (a.instance != b.instance) {
            const float x = distance(a), y = distance(b);
            return x != y ? x > y : a.instance < b.instance;
        }
        if (a.batch->priority != b.batch->priority) return a.batch->priority < b.batch->priority;
        return a.batch->layer < b.batch->layer;
    });
}

void EffectScene::particles(const Camera& camera, std::vector<ParticleVertex>& vertices,
                            std::vector<ParticleDraw>& out) const {
    vertices.clear();
    out.clear();
    constexpr float corners[6][2] = {{-1, 1}, {-1, -1}, {1, 1}, {1, 1}, {-1, -1}, {1, -1}};
    for (const Instance& n : instances_) {
        if (!n.visible) continue;
        for (size_t index = 0; index < n.emitters.size(); ++index) {
            const EmitterState& e = n.emitters[index];
            if (e.live.empty()) continue;
            const Emitter& d = n.model->emitters[index];
            const bool local = (d.flags & 0x10) != 0, flat = (d.flags & 0x1000) != 0;
            const Vec3 across = flat ? normalise(axis(e.matrix, 0)) : camera.right;
            const Vec3 upward = flat ? normalise(axis(e.matrix, 1)) : camera.up;
            const uint32_t first = static_cast<uint32_t>(vertices.size());
            for (const Particle& p : e.live) {
                const float x = p.age / p.life;
                float rgb[3], alpha, scale[2], cellAt;
                curveAt(d.colour, x, 3, kOnes, rgb);
                curveAt(d.alpha, x, 1, kOnes, &alpha);
                curveAt(d.scale, x, 2, kOnes, scale);
                curveAt(d.cell, x, 1, kZero, &cellAt);
                const float size = local ? e.size : p.size;
                const float w = scale[0] * p.stretch[0] * size, h = scale[1] * p.stretch[1] * size;
                const Vec3 centre = local ? transformPoint(e.matrix, p.position) : p.position;
                const float c = std::cos(p.angle), s = std::sin(p.angle);
                const int cell = std::max(0, static_cast<int>(std::lround(cellAt)) + p.cell);
                const int column = cell % d.columns, row = (cell / d.columns) % d.rows;
                for (const auto& [i, j] : corners) {
                    const float a = (i * c - j * s) * w, b = (i * s + j * c) * h;
                    const float u = (i + 1) / 2, v = (1 - j) / 2;
                    ParticleVertex o;
                    for (int k = 0; k < 3; ++k) o.position[k] = centre[k] + across[k] * a + upward[k] * b;
                    o.uv[0] = (u + static_cast<float>(column)) / static_cast<float>(d.columns);
                    o.uv[1] = (v + static_cast<float>(row)) / static_cast<float>(d.rows);
                    o.uv[2] = u * d.uvScale[0] + p.uv[0];
                    o.uv[3] = v * d.uvScale[0] + p.uv[1];
                    o.uvThird[0] = u * d.uvScale[1] + p.uv[2];
                    o.uvThird[1] = v * d.uvScale[1] + p.uv[3];
                    o.colour[0] = rgb[0];
                    o.colour[1] = rgb[1];
                    o.colour[2] = rgb[2];
                    o.colour[3] = alpha * n.fade;
                    vertices.push_back(o);
                }
            }
            out.push_back({n.model, &d, first, static_cast<uint32_t>(vertices.size()) - first});
        }
    }
}

}  // namespace ability_preview
