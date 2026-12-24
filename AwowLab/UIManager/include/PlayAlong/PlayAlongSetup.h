#pragma once

#include "PlayAlong/UIPlayerSelector.h"
#include "PlayAlong/PlayAlongKeybindSettings.h"
#include "UI/Benchmark/UIClassificationReview.h"
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class SpellCastDatabase;
class SpellIconLoader;
struct ExtractedData;

namespace PlayAlong {

// Setting up Play Along inside the replay: 1 Player, the pull's players in
// their columns; 2 Keys, the spell roles table (as the Compare wizard has it)
// with a key for each spell. Drawn by the replay in place of its view, so
// there is no loop of its own.
class PlayAlongSetup {
public:
    // Replay: backed out, to the plain replay
    enum class Result { Running, Start, Replay };

    // `context.self` starts under the cursor. With `startWith` (a player's
    // GUID), it opens on that player's keys.
    // `data` is the pull's events, for suggesting the chosen player's roles
    PlayAlongSetup(const std::vector<PlayerInfo>& players, const PickContext& context, const SpellCastDatabase* casts,
                   const ExtractedData* data, const std::string& startWith = {});

    Result render(SpellIconLoader* icons);

    // Once it returned Start
    const PlayerInfo& player() const { return *chosen_; }
    const PlayAlongKeybindSettings& keybinds() const { return keys_; }

private:
    void take(const PlayerInfo& player);
    // Names the chosen spec's spells in the current language
    void nameSpells();
    // Spells cast in this pull that still need a key: not ruled Ignored and
    // with none set
    int keysLeft() const;
    Result renderKeys(SpellIconLoader* icons);

    UIPlayerSelector picker_;
    PlayAlongKeybindSettings keys_;
    benchmark_ui::UIClassificationReview roles_;
    std::unordered_set<uint32_t> castInPull_;
    std::unordered_map<uint32_t, std::string> spellNames_;
    uint32_t namesRevision_ = 0;
    PickContext context_;
    const SpellCastDatabase* casts_ = nullptr;
    const ExtractedData* data_ = nullptr;
    std::optional<PlayerInfo> chosen_;
    int step_ = 0;   // 0 Player, 1 Keys
};

} // namespace PlayAlong
