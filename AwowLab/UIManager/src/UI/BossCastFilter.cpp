#include "UI/BossCastFilter.h"

bool BossCastFilter::isShown(uint32_t npcId, uint32_t spellId, bool isBoss) const {
    if (spellId <= 1) return false;
    const auto it = choices_.find(keyOf(npcId, spellId));
    return it != choices_.end() ? it->second : isBoss;
}

std::vector<BossCastFilter::NamedSpell> BossCastFilter::byName(
    const std::vector<std::pair<uint32_t, int>>& spells, const std::function<std::string(uint32_t)>& nameOf) {
    std::vector<NamedSpell> lines;
    std::unordered_map<std::string, size_t> lineOf;
    for (const auto& [spellId, casts] : spells) {
        std::string name = nameOf ? nameOf(spellId) : std::string();
        if (!name.empty()) {
            const auto found = lineOf.find(name);
            if (found != lineOf.end()) {
                NamedSpell& line = lines[found->second];
                line.spellIds.push_back(spellId);
                line.casts += casts;
                continue;
            }
            lineOf.emplace(name, lines.size());
        }
        NamedSpell line;
        line.name = std::move(name);
        line.spellIds.push_back(spellId);
        line.casts = casts;
        lines.push_back(std::move(line));
    }
    return lines;
}

int BossCastFilter::shownCount(uint32_t npcId, const std::vector<uint32_t>& spellIds, bool isBoss) const {
    int shown = 0;
    for (uint32_t spellId : spellIds) shown += isShown(npcId, spellId, isBoss) ? 1 : 0;
    return shown;
}

bool BossCastFilter::anyChosen(uint32_t npcId, const std::vector<uint32_t>& spellIds) const {
    for (uint32_t spellId : spellIds) {
        if (!isDefault(npcId, spellId)) return true;
    }
    return false;
}

void BossCastFilter::setShown(uint32_t npcId, const std::vector<uint32_t>& spellIds, bool isBoss, bool shown) {
    for (uint32_t spellId : spellIds) setShown(npcId, spellId, isBoss, shown);
}

void BossCastFilter::useDefault(uint32_t npcId, const std::vector<uint32_t>& spellIds) {
    for (uint32_t spellId : spellIds) useDefault(npcId, spellId);
}

void BossCastFilter::setShown(uint32_t npcId, uint32_t spellId, bool isBoss, bool shown) {
    if (spellId <= 1) return;
    if (shown == isBoss) {
        choices_.erase(keyOf(npcId, spellId));
    } else {
        choices_[keyOf(npcId, spellId)] = shown;
    }
}
