#include "ClassSpellTable.h"
#include "Core/ErrorLogger.h"

#include <algorithm>
#include <fstream>

namespace awow {

namespace {

#pragma pack(push, 1)
struct Record {
    uint32_t spellId;
    uint8_t classId;
    uint8_t source;
    uint16_t specId;
    uint8_t flags;
    uint8_t pad[3];
};
#pragma pack(pop)
static_assert(sizeof(Record) == 12);

} // namespace

bool ClassSpellTable::loadFromBinary(const std::string& path) {
    entries_.clear();
    specClass_.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        AWOW_LOG_WARNING("DATA", "Class spell table not found: " + path);
        return false;
    }
    uint32_t count = 0;
    file.read(reinterpret_cast<char*>(&count), sizeof(count));
    if (!file) return false;

    entries_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        Record record{};
        file.read(reinterpret_cast<char*>(&record), sizeof(record));
        if (!file) {
            AWOW_LOG_ERROR("DATA", "Class spell table ends early at record " + std::to_string(i) + ": " + path);
            entries_.clear();
            return false;
        }
        Entry entry;
        entry.spellId = record.spellId;
        entry.classId = record.classId;
        entry.source = static_cast<Source>(record.source);
        entry.specId = record.specId;
        entry.flags = record.flags;
        entries_.push_back(entry);
        if (entry.specId != 0) specClass_.emplace(entry.specId, entry.classId);
    }
    // Written sorted; sorted again so a hand-made file can't break the search
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const Entry& a, const Entry& b) { return a.spellId < b.spellId; });
    return true;
}

const ClassSpellTable::Entry* ClassSpellTable::find(uint32_t spellId, uint16_t specId) const {
    auto it = std::lower_bound(entries_.begin(), entries_.end(), spellId,
                               [](const Entry& entry, uint32_t id) { return entry.spellId < id; });
    const Entry* wholeClass = nullptr;
    for (; it != entries_.end() && it->spellId == spellId; ++it) {
        if (it->specId == specId) return &*it;
        if (it->specId == 0 && !wholeClass) wholeClass = &*it;
    }
    return wholeClass;
}

uint8_t ClassSpellTable::classOfSpec(uint16_t specId) const {
    const auto it = specClass_.find(specId);
    return it != specClass_.end() ? it->second : 0;
}

std::vector<uint32_t> ClassSpellTable::spellsOfSpec(uint16_t specId) const {
    std::vector<uint32_t> spells;
    const uint8_t classId = classOfSpec(specId);
    if (classId == 0) return spells;
    for (const Entry& entry : entries_) {
        if (entry.classId != classId || (entry.specId != 0 && entry.specId != specId)) continue;
        if (spells.empty() || spells.back() != entry.spellId) spells.push_back(entry.spellId);
    }
    return spells;
}

bool ClassSpellTable::isTaught(uint32_t spellId, uint16_t specId) const {
    const Entry* entry = find(spellId, specId);
    return entry && entry->source != Source::FamilyOnly;
}

} // namespace awow
