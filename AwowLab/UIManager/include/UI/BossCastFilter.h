#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Which enemy casts the band's boss lane and its Next line show. Every cast
// of a boss shows and every other enemy's is hidden, until the user says
// otherwise for one enemy's spell; only those choices are kept, by npc id
// and spell id, so next week's pull of the same boss keeps them and a new
// boss spell shows without anyone ticking it. Reading a pull changes
// nothing here.
class BossCastFilter {
public:
    static uint64_t keyOf(uint32_t npcId, uint32_t spellId) { return (uint64_t{npcId} << 32) | spellId; }

    // Shown unless the user chose otherwise; melee (spell 0 and 1) never
    bool isShown(uint32_t npcId, uint32_t spellId, bool isBoss) const;
    bool isDefault(uint32_t npcId, uint32_t spellId) const { return !choices_.count(keyOf(npcId, spellId)); }
    // Stored only when it differs from the default
    void setShown(uint32_t npcId, uint32_t spellId, bool isBoss, bool shown);
    void useDefault(uint32_t npcId, uint32_t spellId) { choices_.erase(keyOf(npcId, spellId)); }
    void useDefaults() { choices_.clear(); }
    size_t changedCount() const { return choices_.size(); }

    const std::unordered_map<uint64_t, bool>& choices() const { return choices_; }
    void setChoice(uint64_t key, bool shown) { choices_[key] = shown; }

    // One line of an enemy's list. A boss often casts several spells under
    // one name (one per phase or difficulty); they share a line, and the
    // choice is still kept for each id behind it.
    struct NamedSpell {
        std::string name;
        std::vector<uint32_t> spellIds;   // most cast first
        int casts = 0;                    // every id's casts together
    };
    // `spells` is spell id and casts, most cast first. Spells without a name
    // keep a line each. The lines keep the order of their most cast id.
    static std::vector<NamedSpell> byName(const std::vector<std::pair<uint32_t, int>>& spells,
                                          const std::function<std::string(uint32_t)>& nameOf);

    // How many of the ids show
    int shownCount(uint32_t npcId, const std::vector<uint32_t>& spellIds, bool isBoss) const;
    // A line has a choice of the user's when any id behind it has one
    bool anyChosen(uint32_t npcId, const std::vector<uint32_t>& spellIds) const;
    void setShown(uint32_t npcId, const std::vector<uint32_t>& spellIds, bool isBoss, bool shown);
    void useDefault(uint32_t npcId, const std::vector<uint32_t>& spellIds);

private:
    std::unordered_map<uint64_t, bool> choices_;
};
