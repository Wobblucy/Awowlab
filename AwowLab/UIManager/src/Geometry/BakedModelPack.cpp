#include "Geometry/BakedModelPack.h"
#include "Geometry/PackFile.h"
#include <cstring>
#include <unordered_set>

// The pack stores vertices in the app's exact GPU wire layout; if Vertex3D ever
// changes, the bake tool and this assert must change together.
static_assert(sizeof(Vertex3D) == 44, "Vertex3D layout changed - rebake .awmp packs");

bool BakedModelPack::load(const std::string& path) {
    // Parse into locals and only add them on success, so a broken second pack
    // leaves one that already loaded as it was. The views point into the
    // mapped bytes, which stay in bytes_.
    std::unordered_map<std::string, BakedModelView> models;
    std::vector<std::pair<uint32_t, std::string>> assignments;

    size_t size = 0;
    std::shared_ptr<const uint8_t> bytes = pack_file::open(path, size);
    if (!bytes)
        return false;
    const uint8_t* data = bytes.get();

    pack_file::Cursor c{data, size};

    char magic[4];
    uint32_t version = 0, modelCount = 0, assignCount = 0;
    if (!c.read(magic, 4) || std::memcmp(magic, "AWMP", 4) != 0) return false;
    if (!c.readT(version) || version != 2) return false;
    if (!c.readT(modelCount) || !c.readT(assignCount)) return false;

    models.reserve(modelCount);
    for (uint32_t i = 0; i < modelCount; i++) {
        uint16_t nameLen = 0;
        std::string name;
        uint32_t vertCount = 0, idxCount = 0;
        uint64_t vertOff = 0, idxOff = 0;
        if (!c.readT(nameLen) || !c.readString(name, nameLen) ||
            !c.readT(vertCount) || !c.readT(idxCount) ||
            !c.readT(vertOff) || !c.readT(idxOff)) {
            return false;
        }

        // Validate blob ranges + alignment before creating a view.
        const uint64_t vertBytes = uint64_t(vertCount) * sizeof(Vertex3D);
        const uint64_t idxBytes = uint64_t(idxCount) * sizeof(uint32_t);
        if (vertOff % 4 != 0 || idxOff % 4 != 0 ||
            vertOff > size || idxOff > size ||
            vertBytes > size - vertOff || idxBytes > size - idxOff ||
            vertCount == 0 || idxCount == 0 || idxCount % 3 != 0) {
            continue;  // skip malformed entry, keep the rest
        }

        BakedModelView view;
        view.vertices = reinterpret_cast<const Vertex3D*>(data + vertOff);
        view.vertexCount = vertCount;
        view.indices = reinterpret_cast<const uint32_t*>(data + idxOff);
        view.indexCount = idxCount;
        models[std::move(name)] = view;
    }

    if (models.empty())
        return false;

    assignments.reserve(assignCount);
    for (uint32_t i = 0; i < assignCount; i++) {
        uint32_t npcId = 0;
        uint16_t mLen = 0;
        std::string model;
        if (!c.readT(npcId) || !c.readT(mLen) || !c.readString(model, mLen)) {
            break;  // keep what we have
        }
        // Only keep assignments whose model actually exists in this pack.
        if (npcId != 0 && models.find(model) != models.end())
            assignments.emplace_back(npcId, std::move(model));
    }

    bytes_.push_back(std::move(bytes));
    for (const auto& [name, view] : models) models_[name] = view;
    std::unordered_set<uint32_t> assigned;
    for (const auto& [npcId, model] : assignments) assigned.insert(npcId);
    std::erase_if(assignments_, [&](const auto& known) { return assigned.count(known.first) != 0; });
    assignments_.insert(assignments_.end(), std::make_move_iterator(assignments.begin()),
                        std::make_move_iterator(assignments.end()));
    return true;
}

const BakedModelView* BakedModelPack::find(const std::string& name) const {
    auto it = models_.find(name);
    if (it == models_.end()) return nullptr;
    const BakedModelView& view = it->second;
    // Every index must land on a vertex, or the draw reads past the vertex
    // buffer. Checked here rather than on load, so loading reads no geometry.
    if (view.checked == 0) {
        view.checked = 1;
        for (uint32_t k = 0; k < view.indexCount; k++) {
            if (view.indices[k] >= view.vertexCount) {
                view.checked = -1;
                break;
            }
        }
    }
    return view.checked > 0 ? &view : nullptr;
}
