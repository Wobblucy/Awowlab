#pragma once
#include "SphereGeometry.h"  // Vertex3D
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// A baked model pack (.awmp) holds pre-processed creature models in the exact
// Vertex3D wire layout: decimated, unit-cube normalized, normals precomputed.
// Loading a model from the pack is a straight memcpy into GPU staging - no OBJ
// parsing, no worker thread, no normalization. Produced offline by
// tools/model-extractor/bake_season_models.py.
//
// Assignments are keyed by npcId (taken from the unit GUID), not creature name:
// names carry a per-spawn instance suffix at runtime ("Venom Leech (12)") and
// are localized, so neither form matches a baked table.
//
// Format (little-endian, offsets absolute, blobs 4-byte aligned):
//   'AWMP' u32 version=2  u32 modelCount  u32 assignCount
//   models:  [u16 nameLen, name, u32 vertCount, u32 idxCount,
//             u64 vertOffset, u64 idxOffset] * modelCount
//   assigns: [u32 npcId, u16 mLen, modelName] * assignCount
//   blobs

// Zero-copy view into the pack blob. Valid while the pack is alive.
struct BakedModelView {
    const Vertex3D* vertices = nullptr;
    uint32_t vertexCount = 0;
    const uint32_t* indices = nullptr;
    uint32_t indexCount = 0;
    // Its indices are checked the first time it is asked for: 1 good, -1 bad
    mutable int8_t checked = 0;
};

class BakedModelPack {
public:
    // Maps the pack and builds name -> view index; a model's geometry is only
    // read from disk when a fight draws it. Models with out-of-range data are
    // skipped. Adds to the packs loaded before; where two know the same model
    // or npc, the later one counts. Returns false on any structural error or
    // if no model survives, and then changes nothing.
    bool load(const std::string& path);

    // Null for an unknown model, or one whose indices point past its vertices
    const BakedModelView* find(const std::string& name) const;

    bool empty() const { return models_.empty(); }
    size_t modelCount() const { return models_.size(); }

    const std::unordered_map<std::string, BakedModelView>& models() const { return models_; }

    // Embedded npcId -> model-name defaults table.
    const std::vector<std::pair<uint32_t, std::string>>& assignments() const { return assignments_; }

private:
    std::vector<std::shared_ptr<const uint8_t>> bytes_;  // the mapped files; views point into them
    std::unordered_map<std::string, BakedModelView> models_;
    std::vector<std::pair<uint32_t, std::string>> assignments_;
};
