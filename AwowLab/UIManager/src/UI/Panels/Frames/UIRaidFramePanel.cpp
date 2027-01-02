#include "UI/Panels/Frames/UIRaidFramePanel.h"
#include "UI/Panels/Frames/RaidFrameGrid.h"
#include "UI/PullRoster.h"
#include "UI/Replay/SubjectMenu.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "UI/SpellIconLoader.h"
#include "UI/SpellLinkOpener.h"
#include "UI/SpellPlacesModel.h"
#include "Core/CurrentEncounter.h"
#include "Core/MobWeightSettings.h"
#include "Color/ActorColorGenerator.h"
#include "Core/PowerTypeColors.h"
#include "Animation/ActorPositionInterpolator.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellStateComputer.h"
#include "../../Database/OutputWriter.h"  // For ActorType enum
#include "../../Database/SpellCastDatabase.h"
#include "../../Database/AuraDatabase.h"
#include <algorithm>
#include <unordered_set>

void UIRaidFramePanel::render(
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, InterpolatedPosition>& actorPositions,
    const std::unordered_map<std::string_view, InterpolatedResource>& actorResources,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    const SpellCastDatabase* spellCastDb,
    const AuraDatabase* auraDb,
    const DeathDatabase* deathDb,
    SpellIconLoader* iconLoader,
    uint32_t currentTimeMs)
{
    // Clear any previous click state at the start of each frame
    clickedPlayer_ = std::nullopt;
    clearSelectionRequested_ = false;

    auto players = collectRaidPlayers(colorGen, actorPositions, actorResources, guidToName, spellCastDb, deathDb,
                                      static_cast<int32_t>(currentTimeMs));

    if (players.empty()) {
        awlui::Muted(L("status.no_friendly_players"));
        return;
    }

    // The room in the panel's body and where it starts
    const ImVec2 availableSize = awlui::Available();
    const ImVec2 contentStart = awlui::Cursor();
    const float scale = awlui::Scale();
    // The body's padding (the body is what ToolWindowSize measures) and the title above it
    frameChrome_ = (std::max(0.0f, awlui::ToolWindowSize().y - availableSize.y) + awlui::ToolWindowTitleHeight()) / scale;

    // Small padding around the grid edges
    const float edgePadding = 4.0f * scale;
    const float gap = config_.cellPadding * scale;

    const int numPlayers = static_cast<int>(players.size());

    // Raid groups of five down each column while they fit across, otherwise
    // as many columns as fit, so every player keeps a cell
    const float minCellWidth = 70.0f * scale;
    const float maxCellWidth = 120.0f * scale;
    const float minCellHeight = 35.0f * scale;
    const RaidFrameGrid grid = layoutRaidFrameGrid(numPlayers, availableSize.x, edgePadding,
                                                   gap, minCellWidth, maxCellWidth);
    const int rowsPerColumn = grid.rows;
    const int rows = grid.rows;
    const float cellWidth = grid.cellWidth;
    gridRows_ = rows;

    // Height: cells grow to fill vertical space
    float cellHeight = (availableSize.y - 2 * edgePadding - (rows - 1) * gap) / rows;
    cellHeight = std::max(cellHeight, minCellHeight);

    // Top to bottom down each column, then left to right
    for (int i = 0; i < numPlayers; ++i) {
        int col = i / rowsPerColumn;
        int row = i % rowsPerColumn;

        float xPos = contentStart.x + edgePadding + col * (cellWidth + gap);
        float yPos = contentStart.y + edgePadding + row * (cellHeight + gap);

        awlui::MoveTo(ImVec2(xPos, yPos));

        if (renderPlayerCell(players[i], cellWidth, cellHeight, spellCastDb, auraDb, iconLoader, currentTimeMs)) {
            clickedPlayer_ = players[i].guid;
        }
    }
}

float UIRaidFramePanel::preferredHeight() const {
    // A cell as tall as five rows get in the default slot, plus the edges
    // and the item spacing after the last cell
    constexpr float kCellHeight = 36.0f;
    constexpr float kEdges = 16.0f;
    const int rows = std::max(gridRows_, 1);
    return frameChrome_ + kEdges + kCellHeight * static_cast<float>(rows) +
           config_.cellPadding * static_cast<float>(rows - 1);
}

std::vector<RaidFramePlayer> UIRaidFramePanel::collectRaidPlayers(
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, InterpolatedPosition>& actorPositions,
    const std::unordered_map<std::string_view, InterpolatedResource>& actorResources,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    const SpellCastDatabase* spellCastDb,
    const DeathDatabase* deathDb,
    int32_t nowMs)
{
    bool needsRebuild = (guidToName.size() != lastGuidToNameSize_);
    lastGuidToNameSize_ = guidToName.size();

    if (needsRebuild) {
        cachedPlayerOrder_.clear();

        struct PlayerNamePair {
            std::string guid;
            std::string name;
        };
        std::vector<PlayerNamePair> sortTemp;

        for (const auto& [guid, name] : guidToName) {
            const ActorType* typePtr = colorGen->getActorType(guid);
            if (!typePtr || *typePtr != ActorType::Player) {
                continue;
            }

            const UnitFlags* flagsPtr = colorGen->getActorFlags(guid);
            if (flagsPtr) {
                if (!flagsPtr->isFriendly()) {
                    continue;
                }
                if (flagsPtr->isOutsider()) {
                    continue;
                }
            }

            sortTemp.push_back({std::string(guid), std::string(name)});
        }

        std::sort(sortTemp.begin(), sortTemp.end(),
                  [](const PlayerNamePair& a, const PlayerNamePair& b) {
                      return a.name < b.name;
                  });

        cachedPlayerOrder_.reserve(sortTemp.size());
        for (const auto& p : sortTemp) {
            cachedPlayerOrder_.push_back(p.guid);
        }
    }

    playersBuffer_.clear();
    playersBuffer_.reserve(cachedPlayerOrder_.size());

    for (const auto& guid : cachedPlayerOrder_) {
        auto nameIt = guidToName.find(guid);
        if (nameIt == guidToName.end()) continue;

        RaidFramePlayer player;
        player.guid = guid;
        player.name = nameIt->second;

        ActorColor color = colorGen->getCachedColor(guid);
        player.r = color.r;
        player.g = color.g;
        player.b = color.b;
        player.specId = colorGen->getSpecId(guid);

        auto posIt = actorPositions.find(guid);
        player.isActive = (posIt != actorPositions.end() && posIt->second.hasPosition);

        auto resIt = actorResources.find(guid);
        if (resIt != actorResources.end() && resIt->second.hasResource) {
            player.healthPercent = resIt->second.healthPercent;
            player.currentHealth = resIt->second.currentHealth;
            player.maxHealth = resIt->second.maxHealth;
            player.powerPercent = resIt->second.powerPercent;
            player.currentPower = resIt->second.currentPower;
            player.maxPower = resIt->second.maxPower;
            player.powerType = resIt->second.powerType;
            player.isDead = (resIt->second.currentHealth == 0 && resIt->second.maxHealth > 0);
        } else {
            // The log says nothing about their health now. A dead player's
            // readings stop, so ask when they died; a fresh reading goes first,
            // since a player just brought back has health before their next cast
            player.isDead = pull_roster::deadSince(deathDb, spellCastDb, guid, nowMs) >= 0;
            player.healthPercent = player.isDead ? 0.0f : 1.0f;
            player.currentHealth = 0;
            player.maxHealth = 0;
            player.powerPercent = 0.0f;
            player.currentPower = 0;
            player.maxPower = 0;
            player.powerType = 0;
        }
        playersBuffer_.push_back(player);
    }

    return playersBuffer_;
}

bool UIRaidFramePanel::renderPlayerCell(const RaidFramePlayer& player,
                                         float cellWidth, float cellHeight,
                                         const SpellCastDatabase* spellCastDb,
                                         const AuraDatabase* auraDb,
                                         SpellIconLoader* iconLoader,
                                         uint32_t currentTimeMs)
{
    // The name without its realm, cut to the cell; the tooltip has it whole
    const std::string shownName = awlui::format::playerName(player.name);
    awlui::UnitCellSpec unit;
    unit.name = shownName.c_str();
    unit.colour = ImVec4(player.r, player.g, player.b, 1.0f);
    unit.health = player.healthPercent;
    unit.dead = player.isDead;
    // Players not seen in the current time window are faded
    unit.faded = !player.isActive;
    unit.held = replay::unitHeld(player.guid);

    // Spell icons in place of the power bar when the spec has any to show,
    // else the power bar when there is power data
    iconSpecs_.clear();
    iconSpellIds_.clear();
    if (config_.showSpellIcons && spellCastDb && auraDb && iconLoader) {
        collectSpellIcons(player, cellWidth, spellCastDb, auraDb, iconLoader, currentTimeMs);
        if (!iconSpecs_.empty()) {
            unit.icons = iconSpecs_.data();
            unit.iconCount = static_cast<int>(iconSpecs_.size());
        }
    } else if (player.maxPower > 0 && player.powerType >= 0) {
        unit.power = player.powerPercent;
        unit.powerColour = ui::getPowerTypeColor(player.powerType);
    }

    awlui::PushId(player.guid.c_str());
    const awlui::UnitCellResult cell = awlui::UnitCell("##cell", ImVec2(cellWidth, cellHeight), unit);
    awlui::PopId();

    // Ctrl+click on an icon opens the spell's page; any other click on the
    // cell picks the player
    bool clicked = cell.clicked;
    if (cell.iconHovered >= 0 && awlui::MouseClicked()) {
        const auto& openSpellPage = ui::spellLinkOpener();
        if (awlui::CtrlHeld() && openSpellPage) {
            openSpellPage(iconSpellIds_[static_cast<size_t>(cell.iconHovered)]);
        } else {
            clicked = true;
        }
    }

    // Right-click: the player's menu, the same as on the scene or a meter row
    if (awlui::ContextMenuOnRect(cell.min, cell.max)) replay::openUnitMenu(player.guid, awlui::MousePos());

    // Details on hover
    if (cell.hovered && awlui::BeginRichTooltipNow()) {
        awlui::TextIn(awlui::TextRole::Label, unit.colour, player.name.c_str());

        char line[160];
        if (player.maxHealth > 0) {
            std::snprintf(line, sizeof(line), L("format.health_full"),
                          static_cast<unsigned long long>(player.currentHealth),
                          static_cast<unsigned long long>(player.maxHealth),
                          player.healthPercent * 100.0f);
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, line);
        }

        if (player.maxPower > 0) {
            const char* powerName = L("power.mana");
            switch (player.powerType) {
                case 0: powerName = L("power.mana"); break;
                case 1: powerName = L("power.rage"); break;
                case 2: powerName = L("power.focus"); break;
                case 3: powerName = L("power.energy"); break;
                case 6: powerName = L("power.runic_power"); break;
                case 12: powerName = L("power.chi"); break;
            }
            std::snprintf(line, sizeof(line), L("format.power_full"),
                          powerName, player.currentPower, player.maxPower,
                          player.powerPercent * 100.0f);
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, line);
        }

        if (player.isDead) {
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::Danger, L("status.dead"));
        }

        if (!player.isActive) {
            awlui::Muted(L("status.not_visible"));
        }

        awlui::Muted(L("status.click_for_gcd"));
        awlui::EndRichTooltip();
    }

    return clicked;
}

void UIRaidFramePanel::collectSpellIcons(const RaidFramePlayer& player, float cellWidth,
                                         const SpellCastDatabase* spellCastDb,
                                         const AuraDatabase* auraDb,
                                         SpellIconLoader* iconLoader,
                                         uint32_t currentTimeMs)
{
    if (player.specId == 0) {
        return;  // No spec info, cannot determine which spells to show
    }

    using spell_places::Place;
    auto& cache = spell_places::PlacesCache::instance();
    const auto& shownAuras = cache.aurasIn(player.specId, Place::RaidFrames);

    // Cooldowns the user put on the raid frames by hand show all the time,
    // in their state; auras only while they are up
    std::vector<uint32_t> cooldownIds;
    const auto* spec = benchmark::ClassificationStore::instance().find(player.specId);
    if (const auto* changes = spell_places::SpellPlaces::instance().overridesFor(player.specId)) {
        for (const auto& [spellId, change] : *changes) {
            if (!(change.on & spell_places::bit(Place::RaidFrames))) continue;
            if (spec && spec->findAura(spellId)) continue;
            cooldownIds.push_back(spellId);
        }
        std::sort(cooldownIds.begin(), cooldownIds.end());
    }
    if (!cooldownIds.empty()) {
        const auto& states = getOrComputeSpellStates(player.guid, cooldownIds, spellCastDb, auraDb, currentTimeMs);
        for (const auto& state : states) {
            if (static_cast<int>(iconSpecs_.size()) >= config_.maxSpellIcons) break;
            awlui::SpellIconSpec icon;
            icon.texture = iconLoader->getSpellIcon(state.spellId);
            if (!icon.texture) icon.texture = iconLoader->getDefaultIcon();
            switch (state.state) {
                case SpellState::Ready: icon.state = awlui::SpellIconState::Ready; break;
                case SpellState::OnCooldown:
                    icon.state = awlui::SpellIconState::Cooling;
                    icon.remainingMs = static_cast<int32_t>(state.remainingMs);
                    icon.shortCountdown = true;
                    break;
                case SpellState::Active:
                    icon.state = awlui::SpellIconState::Active;
                    icon.stacks = state.stacks;
                    break;
            }
            iconSpecs_.push_back(icon);
            iconSpellIds_.push_back(state.spellId);
        }
    }

    // The auras up now that their places put here: buffs by their role, and
    // debuffs by who put them on (a boss's show)
    if (auraDb) {
        const auto& encounter = CurrentEncounter::instance();
        for (const AuraInstance* aura : auraDb->getActiveAurasOnTarget(player.guid, currentTimeMs)) {
            if (static_cast<int>(iconSpecs_.size()) >= config_.maxSpellIcons) break;
            if (std::find(iconSpellIds_.begin(), iconSpellIds_.end(), aura->spell_id) != iconSpellIds_.end()) continue;
            bool shown = false;
            if (aura->aura_type == AuraType::BUFF) {
                shown = shownAuras.count(aura->spell_id) > 0;
            } else {
                spell_places::DebuffSource source = spell_places::DebuffSource::Trash;
                if (aura->source_guid.starts_with("Player-")) {
                    source = spell_places::DebuffSource::Player;
                } else if (encounter.isBossNpc(MobWeightSettings::npcIdFromGuid(aura->source_guid))) {
                    source = spell_places::DebuffSource::Boss;
                }
                shown = spell_places::debuffShows(player.specId, aura->spell_id, Place::RaidFrames, source);
            }
            if (!shown) continue;
            awlui::SpellIconSpec icon;
            icon.texture = iconLoader->getSpellIcon(aura->spell_id);
            if (!icon.texture) icon.texture = iconLoader->getDefaultIcon();
            icon.state = awlui::SpellIconState::Active;
            icon.stacks = aura->getStackCountAt(static_cast<int32_t>(currentTimeMs));
            iconSpecs_.push_back(icon);
            iconSpellIds_.push_back(aura->spell_id);
        }
    }

    // Shrink the icons so every one fits across the cell
    const int count = static_cast<int>(iconSpecs_.size());
    if (count == 0) return;
    const float scale = awlui::Scale();
    constexpr float kGap = 2.0f;      // UnitCell's gap between icons, before scaling
    constexpr float kInset = 8.0f;    // the cell's padding on both sides
    constexpr float kMinIconSize = 8.0f;
    const float room = cellWidth / scale - kInset;
    const float fit = (room - kGap * static_cast<float>(count - 1)) / static_cast<float>(count);
    const float size = std::max(kMinIconSize, std::min(config_.spellIconSize, fit));
    for (auto& icon : iconSpecs_) icon.size = size;
}

const std::vector<SpellStateResult>& UIRaidFramePanel::getOrComputeSpellStates(
    const std::string& playerGuid,
    const std::vector<uint32_t>& spellIds,
    const SpellCastDatabase* spellCastDb,
    const AuraDatabase* auraDb,
    uint32_t currentTimeMs)
{
    // Check if cache is still valid (within tolerance)
    // Handle potential wrap-around with signed comparison
    int32_t timeDiff = static_cast<int32_t>(currentTimeMs) - static_cast<int32_t>(spellStateCacheTime_);
    if (timeDiff < 0) timeDiff = -timeDiff;

    bool cacheValid = (static_cast<uint32_t>(timeDiff) < SPELL_STATE_CACHE_TOLERANCE_MS);

    if (!cacheValid) {
        // Time changed significantly - clear all cached states
        cachedSpellStates_.clear();
        spellStateCacheTime_ = currentTimeMs;
    }

    // Check if this player's states are cached
    auto it = cachedSpellStates_.find(playerGuid);
    if (it != cachedSpellStates_.end()) {
        return it->second;
    }

    auto states = SpellStateComputer::computeSpellStates(
        playerGuid, spellIds, spellCastDb, auraDb, currentTimeMs);
    auto [insertIt, inserted] = cachedSpellStates_.emplace(playerGuid, std::move(states));
    return insertIt->second;
}
