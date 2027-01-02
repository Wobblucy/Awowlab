#include "UI/Panels/Frames/UIEnemyGridPanel.h"
#include "UI/Replay/SubjectMenu.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Color/ActorColorGenerator.h"
#include "Core/PowerTypeColors.h"
#include "Animation/ActorPositionInterpolator.h"
#include "Core/LocalizationManager.h"
#include "../../Database/OutputWriter.h"  // For ActorType enum
#include <algorithm>
#include <string>

void UIEnemyGridPanel::render(
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, InterpolatedPosition>& actorPositions,
    const std::unordered_map<std::string_view, InterpolatedResource>& actorResources,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    bool includePets)
{
    // Clear any previous click state at the start of each frame
    clickedEnemy_ = std::nullopt;
    clearSelectionRequested_ = false;

    const std::vector<EnemyGridEntry>& hostile = collectEnemies(colorGen, actorPositions, actorResources, guidToName);
    const std::vector<EnemyGridEntry>& others =
        collectOthers(colorGen, actorPositions, actorResources, guidToName, includePets);

    // Enemies | Others, each with how many it lists
    const float s = awlui::Scale();
    const float left = awlui::Cursor().x;
    const char* labels[2] = {L("enemygrid.tab_enemies"), L("enemygrid.tab_others")};
    const std::string countText[2] = {std::to_string(hostile.size()), std::to_string(others.size())};
    const char* countPtrs[2] = {countText[0].c_str(), countText[1].c_str()};
    awlui::CountTabs("##enemygrid_tabs", labels, countPtrs, 2, &view_, nullptr, awlui::Available().x);
    if (awlui::WindowFocused() && awlui::KeysFree() &&
        (awlui::KeyPressed(ImGuiKey_LeftArrow) || awlui::KeyPressed(ImGuiKey_RightArrow))) {
        view_ = 1 - view_;
    }
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 4.0f * s));

    const std::vector<EnemyGridEntry>& enemies = view_ == 0 ? hostile : others;
    chromeAndTabs_ = (std::max(0.0f, awlui::ToolWindowSize().y - awlui::Available().y) + awlui::ToolWindowTitleHeight()) / s;
    rowsShown_ = std::clamp(static_cast<int>(enemies.size()), 1, 5);
    if (enemies.empty()) {
        awlui::Muted(L(view_ == 0 ? "status.no_enemies" : "status.no_creatures"));
        return;
    }

    // The room in the panel's body and where it starts
    const ImVec2 availableSize = awlui::Available();
    const ImVec2 contentStart = awlui::Cursor();
    const float scale = awlui::Scale();

    // Small padding around the grid edges
    const float edgePadding = 4.0f * scale;
    const float gap = config_.cellPadding * scale;

    const int numEnemies = static_cast<int>(enemies.size());

    // Fixed 5 rows per column layout (like WoW raid groups)
    const int rowsPerColumn = 5;
    const float minCellWidth = 70.0f * scale;
    const float maxCellWidth = 120.0f * scale;
    const float minCellHeight = 35.0f * scale;

    // Calculate number of columns needed (ceiling division by 5)
    const int cols = (numEnemies + rowsPerColumn - 1) / rowsPerColumn;

    // Actual rows is either 5 or fewer if we have less than 5 enemies
    const int rows = std::min(rowsPerColumn, numEnemies);

    // Calculate cell dimensions to fill available space
    // Width: edgePadding + cols*cellWidth + (cols-1)*cellPadding + edgePadding = availableSize.x
    float cellWidth = (availableSize.x - 2 * edgePadding - (cols - 1) * gap) / cols;
    cellWidth = std::clamp(cellWidth, minCellWidth, maxCellWidth);

    // Height: cells grow to fill vertical space for the 5-row layout
    float cellHeight = (availableSize.y - 2 * edgePadding - (rows - 1) * gap) / rows;
    cellHeight = std::max(cellHeight, minCellHeight);

    // Top to bottom in 5-row columns, then left to right
    for (int i = 0; i < numEnemies; ++i) {
        int col = i / rowsPerColumn;  // Which column (group of 5)
        int row = i % rowsPerColumn;  // Position within the column (0-4)

        float xPos = contentStart.x + edgePadding + col * (cellWidth + gap);
        float yPos = contentStart.y + edgePadding + row * (cellHeight + gap);

        awlui::MoveTo(ImVec2(xPos, yPos));

        if (renderEnemyCell(enemies[i], cellWidth, cellHeight)) {
            clickedEnemy_ = enemies[i].guid;
        }
    }
}

namespace {

// Health and power from the unit's resources; full health and no power bar
// when the log has none for it
void fillGridResources(EnemyGridEntry& entry,
                       const std::unordered_map<std::string_view, InterpolatedResource>& actorResources) {
    auto resIt = actorResources.find(entry.guid);
    if (resIt != actorResources.end() && resIt->second.hasResource) {
        entry.healthPercent = resIt->second.healthPercent;
        entry.currentHealth = resIt->second.currentHealth;
        entry.maxHealth = resIt->second.maxHealth;
        entry.powerPercent = resIt->second.powerPercent;
        entry.currentPower = resIt->second.currentPower;
        entry.maxPower = resIt->second.maxPower;
        entry.powerType = resIt->second.powerType;
        entry.isDead = (resIt->second.currentHealth == 0 && resIt->second.maxHealth > 0);
    } else {
        entry.healthPercent = 1.0f;
        entry.currentHealth = 0;
        entry.maxHealth = 0;
        entry.powerPercent = 0.0f;
        entry.currentPower = 0;
        entry.maxPower = 0;
        entry.powerType = -1;
        entry.isDead = false;
    }
}

}  // namespace

const std::vector<EnemyGridEntry>& UIEnemyGridPanel::collectEnemies(
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, InterpolatedPosition>& actorPositions,
    const std::unordered_map<std::string_view, InterpolatedResource>& actorResources,
    const std::unordered_map<std::string_view, std::string_view>& guidToName)
{
    bool needsRebuild = (guidToName.size() != lastGuidToNameSize_);
    lastGuidToNameSize_ = guidToName.size();

    // An add has no health until the log first mentions it, which is long
    // after the order was made
    for (const auto& guid : withoutHealth_) {
        const auto it = actorResources.find(guid);
        needsRebuild = needsRebuild || (it != actorResources.end() && it->second.hasResource && it->second.maxHealth > 0);
    }

    if (needsRebuild) {
        cachedEnemyOrder_.clear();
        withoutHealth_.clear();

        struct EnemyHealthPair {
            std::string guid;
            uint64_t maxHealth;
        };
        std::vector<EnemyHealthPair> sortTemp;

        for (const auto& [guid, name] : guidToName) {
            const ActorType* typePtr = colorGen->getActorType(guid);
            if (!typePtr) {
                continue;
            }

            if (*typePtr != ActorType::Creature && *typePtr != ActorType::Vehicle) {
                continue;
            }

            const UnitFlags* flagsPtr = colorGen->getActorFlags(guid);
            if (flagsPtr) {
                if (flagsPtr->isFriendly()) {
                    continue;
                }
            }

            uint64_t maxHealth = 0;
            auto resIt = actorResources.find(guid);
            if (resIt != actorResources.end() && resIt->second.hasResource) {
                maxHealth = resIt->second.maxHealth;
            }
            // Known from an earlier moment of the pull
            uint64_t& known = knownHealth_[std::string(guid)];
            known = std::max(known, maxHealth);
            maxHealth = known;
            if (maxHealth == 0) withoutHealth_.emplace_back(guid);

            sortTemp.push_back({std::string(guid), maxHealth});
        }

        std::sort(sortTemp.begin(), sortTemp.end(),
                  [](const EnemyHealthPair& a, const EnemyHealthPair& b) {
                      return a.maxHealth > b.maxHealth;
                  });

        cachedEnemyOrder_.reserve(sortTemp.size());
        for (const auto& e : sortTemp) {
            cachedEnemyOrder_.push_back(e.guid);
        }
    }

    enemiesBuffer_.clear();

    for (const auto& guid : cachedEnemyOrder_) {
        auto posIt = actorPositions.find(guid);
        bool isActive = (posIt != actorPositions.end() && posIt->second.hasPosition);

        if (!isActive) {
            continue;
        }

        auto nameIt = guidToName.find(guid);
        if (nameIt == guidToName.end()) continue;

        EnemyGridEntry enemy;
        enemy.guid = guid;
        enemy.name = std::string(nameIt->second);
        enemy.isActive = isActive;

        ActorColor color = colorGen->getCachedColor(guid);
        enemy.r = color.r;
        enemy.g = color.g;
        enemy.b = color.b;

        fillGridResources(enemy, actorResources);
        enemiesBuffer_.push_back(enemy);
    }

    return enemiesBuffer_;
}

float UIEnemyGridPanel::preferredHeight() const {
    // The cells' smallest height and the grid's edges, as render() lays them out
    constexpr float kCellHeight = 36.0f;
    constexpr float kEdges = 8.0f;
    const float rows = static_cast<float>(rowsShown_);
    return std::max(240.0f, chromeAndTabs_ + kEdges + kCellHeight * rows + config_.cellPadding * (rows - 1.0f));
}

const std::vector<EnemyGridEntry>& UIEnemyGridPanel::collectOthers(
    const std::shared_ptr<ActorColorGenerator>& colorGen,
    const std::unordered_map<std::string_view, InterpolatedPosition>& actorPositions,
    const std::unordered_map<std::string_view, InterpolatedResource>& actorResources,
    const std::unordered_map<std::string_view, std::string_view>& guidToName,
    bool includePets)
{
    othersBuffer_.clear();
    for (const auto& [guid, position] : actorPositions) {
        if (!position.hasPosition) continue;
        const ActorType* type = colorGen->getActorType(guid);
        if (!type || *type == ActorType::Player) continue;
        if (*type == ActorType::Pet && !includePets) continue;

        // Enemies already lists the named hostile and neutral creatures and vehicles
        const auto nameIt = guidToName.find(guid);
        const bool named = nameIt != guidToName.end();
        if (named && (*type == ActorType::Creature || *type == ActorType::Vehicle)) {
            const UnitFlags* flags = colorGen->getActorFlags(guid);
            if (!flags || !flags->isFriendly()) continue;
        }

        EnemyGridEntry entry;
        entry.guid = std::string(guid);
        entry.name = named && !nameIt->second.empty() ? std::string(nameIt->second)
                                                      : std::string(L("enemygrid.unnamed"));
        entry.isActive = true;
        const ActorColor colour = colorGen->getCachedColor(guid);
        entry.r = colour.r;
        entry.g = colour.g;
        entry.b = colour.b;
        fillGridResources(entry, actorResources);
        othersBuffer_.push_back(std::move(entry));
    }

    // By name, so the order holds still as the replay plays
    std::sort(othersBuffer_.begin(), othersBuffer_.end(), [](const EnemyGridEntry& a, const EnemyGridEntry& b) {
        return a.name != b.name ? a.name < b.name : a.guid < b.guid;
    });
    return othersBuffer_;
}

bool UIEnemyGridPanel::renderEnemyCell(const EnemyGridEntry& enemy, float cellWidth, float cellHeight)
{
    awlui::UnitCellSpec unit;
    unit.name = enemy.name.c_str();
    unit.colour = ImVec4(enemy.r, enemy.g, enemy.b, 1.0f);
    unit.health = enemy.healthPercent;
    unit.dead = enemy.isDead;
    unit.faded = !enemy.isActive;
    unit.held = replay::unitHeld(enemy.guid);
    // A power bar only when there is power data
    if (enemy.maxPower > 0 && enemy.powerType >= 0) {
        unit.power = enemy.powerPercent;
        unit.powerColour = ui::getPowerTypeColor(enemy.powerType);
    }

    awlui::PushId(enemy.guid.c_str());
    const awlui::UnitCellResult cell = awlui::UnitCell("##cell", ImVec2(cellWidth, cellHeight), unit);
    awlui::PopId();

    // Right-click: the enemy's menu, the same as on the scene
    if (awlui::ContextMenuOnRect(cell.min, cell.max)) replay::openUnitMenu(enemy.guid, awlui::MousePos());

    // Details on hover
    if (cell.hovered && awlui::BeginRichTooltipNow()) {
        awlui::TextIn(awlui::TextRole::Label, unit.colour, enemy.name.c_str());

        char line[160];
        if (enemy.maxHealth > 0) {
            std::snprintf(line, sizeof(line), L("format.health_full"),
                          static_cast<unsigned long long>(enemy.currentHealth),
                          static_cast<unsigned long long>(enemy.maxHealth),
                          enemy.healthPercent * 100.0f);
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, line);
        }

        if (enemy.maxPower > 0) {
            const char* powerName = L("power.power");
            switch (enemy.powerType) {
                case 0: powerName = L("power.mana"); break;
                case 1: powerName = L("power.rage"); break;
                case 2: powerName = L("power.focus"); break;
                case 3: powerName = L("power.energy"); break;
                case 6: powerName = L("power.runic_power"); break;
                case 12: powerName = L("power.chi"); break;
            }
            std::snprintf(line, sizeof(line), L("format.power_full"),
                          powerName, enemy.currentPower, enemy.maxPower,
                          enemy.powerPercent * 100.0f);
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, line);
        }

        if (enemy.isDead) {
            awlui::TextIn(awlui::TextRole::Body, awlui::theme::Danger, L("status.dead"));
        }

        awlui::EndRichTooltip();
    }

    return cell.clicked;
}
