#include "UI/Panels/Settings/UIMobWeightPanel.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Core/CurrentEncounter.h"
#include "Core/MobWeightSettings.h"
#include "Core/ReplayLayout.h"
#include "Core/UnifiedSettings.h"
#include "Core/LocalizationManager.h"
#include "Core/StringInterner.h"
#include "CombatDatabase.h"
#include "EventTypes.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace {

using awlui::TextRole;
namespace T = awlui::theme;

// When a mob was being hit: damage in 2s bins, neighbouring bins merged
constexpr int32_t kBinMs = 2000;

// The reference's slate laid over the page at `share`, worked out here
// rather than blended: blending happens in linear light, where a faint
// colour reads far brighter than its alpha
ImVec4 slateAt(float share) {
    const ImVec4 a = T::Surface0;
    const ImVec4 b = T::RefSeries;
    return ImVec4(a.x + (b.x - a.x) * share, a.y + (b.y - a.y) * share, a.z + (b.z - a.z) * share, 1.0f);
}

std::vector<awlui::TrackSpan> activityFrom(const std::vector<int64_t>& bins) {
    std::vector<awlui::TrackSpan> spans;
    const int64_t peak = bins.empty() ? 0 : *std::max_element(bins.begin(), bins.end());
    if (peak <= 0) return spans;
    size_t i = 0;
    while (i < bins.size()) {
        if (bins[i] <= 0) {
            ++i;
            continue;
        }
        size_t j = i;
        int64_t sum = 0;
        while (j < bins.size() && bins[j] > 0) sum += bins[j++];
        const float density = static_cast<float>(sum) / static_cast<float>(peak * static_cast<int64_t>(j - i));
        awlui::TrackSpan span;
        span.startMs = static_cast<int32_t>(i) * kBinMs;
        span.endMs = static_cast<int32_t>(j) * kBinMs;
        span.colour = slateAt(0.25f + 0.6f * std::clamp(density, 0.0f, 1.0f));
        spans.push_back(span);
        i = j;
    }
    return spans;
}

}  // namespace

UIMobWeightPanel::UIMobWeightPanel() = default;
UIMobWeightPanel::~UIMobWeightPanel() = default;

uint64_t UIMobWeightPanel::databaseFingerprint(const CombatDatabase* combatDb) {
    if (!combatDb) return 0;
    // Max timestamp moves whenever a different segment is loaded; the
    // damaged-unit count catches same-length segments with different mobs.
    // Together they're a cheap "the contents changed" signal that survives
    // the CombatDatabase pointer staying the same across segment switches.
    uint64_t ts = static_cast<uint32_t>(combatDb->getMaxTimestamp());
    uint64_t units = combatDb->getDamageTakenIndex().size();
    return (ts << 20) ^ units;
}

void UIMobWeightPanel::render(const CombatDatabase* combatDb,
                              const std::unordered_map<std::string, std::string>* guidToName) {
    if (!visible_) {
        wasVisible_ = false;
        return;
    }

    // A sheet beside the right column in the replay; in the overlay a window
    // of its own. It can't collapse: the overlay auto-grows its OS window to
    // fit this panel, and a collapsed title bar fights that.
    replay::ReplayLayout::SheetSpec sheet;
    sheet.key = "mobweights";
    sheet.title = L("common.mob_weights");
    sheet.preferredWidth = 600.0f;
    sheet.minWidth = 520.0f;
    sheet.open = &visible_;
    const awlui::ToolWindowFrame frame = replay::ReplayLayout::instance().beginSheet(sheet);
    if (frame.shown) {
        const ImVec2 min = frame.min;
        const ImVec2 max = frame.max;
        // Auto-refresh the creature list for the current segment: rebuild
        // when the panel opens, when the database pointer changes, or when
        // the loaded segment's data changed under a stable pointer (the
        // overlay reuses one CombatDatabase and refills it per segment).
        // No manual refresh click needed.
        uint64_t fingerprint = databaseFingerprint(combatDb);
        bool justOpened = !wasVisible_;
        if (justOpened || combatDb != cachedDb_ || fingerprint != builtFingerprint_) {
            rebuildRows(combatDb, guidToName);
            cachedDb_ = combatDb;
            builtFingerprint_ = fingerprint;
        }
        wasVisible_ = true;

        renderBody({}, min, max, nullptr);
        // Laid-out size for the overlay's window auto-grow
        lastMeasuredSize_ = awlui::ToolWindowSize();
    }
    replay::ReplayLayout::instance().endSheet();
}

void UIMobWeightPanel::renderFromEvents(const ExtractedData* data, const std::string& actorGuid,
                                        const std::string& who, ImVec2 min, ImVec2 max, const awlui::PullAxis* axis) {
    // Events are fixed for the length of the prepare flow, so the list only
    // needs building when they or the player change
    if (data != cachedEvents_ || actorGuid != cachedActor_) {
        rebuildRowsFromEvents(data, actorGuid);
        cachedEvents_ = data;
        cachedActor_ = actorGuid;
    }
    renderBody(who, min, max, axis);
}

void UIMobWeightPanel::renderBody(const std::string& who, ImVec2 min, ImVec2 max, const awlui::PullAxis* axis) {
    const float s = awlui::Scale();
    auto& settings = MobWeightSettings::instance();
    const float left = min.x;
    const float width = max.x - min.x;

    // What weights do, and weighting on or off at the right
    const float lineH = 28.0f * s;
    {
        const char* choices[] = {L("mobweight.on"), L("mobweight.off")};
        const float choiceW = awlui::SegmentedChoiceWidth(choices, 2);
        awlui::MoveTo(ImVec2(max.x - choiceW, min.y + (lineH - 26.0f * s) * 0.5f));
        int chosen = settings.enabled ? 0 : 1;
        if (awlui::SegmentedChoice("##weighting", choices, 2, &chosen)) {
            settings.enabled = chosen == 0;
            saveAndFlagChanged();
        }
        awlui::ItemTooltip(L("mobweight.explainer"));
        const char* caption = L("mobweight.weighting");
        const float captionW = awlui::TextWidth(TextRole::Caption, caption);
        const float captionX = max.x - choiceW - 10.0f * s - captionW;
        awlui::TextAt(ImVec2(captionX, min.y + (lineH - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                      TextRole::Caption, caption, 0.0f, T::TextSecondary);
        awlui::TextAt(ImVec2(left, min.y + (lineH - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body,
                      L("mobweight.explainer_short"), std::max(captionX - 16.0f * s - left, 1.0f), T::TextMuted);
    }

    // Bosses first, then everything else, each by damage
    const auto& encounter = CurrentEncounter::instance();
    std::vector<const CreatureRow*> ordered;
    for (const CreatureRow& row : rows_) ordered.push_back(&row);
    std::stable_sort(ordered.begin(), ordered.end(), [&encounter](const CreatureRow* a, const CreatureRow* b) {
        return encounter.isBossNpc(a->npcId) && !encounter.isBossNpc(b->npcId);
    });
    int changed = 0;
    for (const CreatureRow* row : ordered) changed += settings.weights.count(row->npcId) ? 1 : 0;

    // All / Changed, and the search at the right
    float y = min.y + lineH + 8.0f * s;
    {
        const std::string all = std::to_string(ordered.size());
        const std::string mine = std::to_string(changed);
        const char* labels[2] = {L("mobweight.tab_all"), L("mobweight.tab_changed")};
        const char* counts[2] = {all.c_str(), mine.c_str()};
        const float searchW = std::min(190.0f * s, width * 0.4f);
        awlui::MoveTo(ImVec2(max.x - searchW, y));
        awlui::SearchField("##mob_search", search_, sizeof(search_), L("mobweight.search"), searchW);
        awlui::MoveTo(ImVec2(left, y));
        awlui::CountTabs("##mob_tabs", labels, counts, 2, &tab_, nullptr, width - searchW - 12.0f * s);
        y = awlui::Cursor().y + 6.0f * s;
    }
    const std::string needle = awlui::format::lower(awlui::format::trimmed(search_));
    const auto matches = [&needle](const CreatureRow& row) {
        if (needle.empty()) return true;
        return awlui::format::lower(row.name).find(needle) != std::string::npos ||
               std::to_string(row.npcId).find(needle) != std::string::npos;
    };

    // Columns from the left edge; the track, when there is one, sits between
    // the weight and what the mob counts as. The source tag takes the right end.
    // A narrow window (the replay's) drops the hits, which the name's
    // tooltip carries, and gives the name the room
    const bool narrow = axis == nullptr;
    const char* yours = L("spells.source_yours");
    const char* byDefault = L("mobweight.source_default");
    const char* revert = L("common.use_default");
    const float sourceW = std::max(awlui::CellSourceWidth(yours, revert), awlui::CellSourceWidth(byDefault, nullptr));
    const float sourceR = width - 8.0f * s;
    const float countsR = sourceR - sourceW - 16.0f * s;
    const float block = narrow ? countsR - 80.0f * s : axis->x0 - left - 16.0f * s;
    const float weightW = (narrow ? 120.0f : 156.0f) * s;
    const float weightX = block - weightW;
    const float shareR = weightX - 20.0f * s;
    const float damageR = shareR - 56.0f * s;
    const float hitsR = narrow ? damageR - 72.0f * s : damageR - 88.0f * s;

    int64_t counted = 0;
    for (const CreatureRow& row : rows_) {
        counted += static_cast<int64_t>(std::llround(row.damage * static_cast<double>(settings.weightFor(row.npcId))));
    }
    awlui::MoveTo(ImVec2(left, y));
    const std::string caption = who.empty() ? std::string(L("mobweight.caption_all"))
                                            : LF("mobweight.caption", who.c_str());
    std::string state;
    if (!settings.enabled) {
        state = L("mobweight.state_off");
    } else if (totalDamage_ > 0) {
        state = LF("mobweight.state", awlui::format::formatAmount(counted).c_str(),
                   awlui::format::formatAmount(totalDamage_).c_str(),
                   static_cast<int>(std::lround(100.0 * counted / totalDamage_)));
    }
    awlui::SectionCaption(caption.c_str(), state.c_str(), T::TextMuted, width);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    const float headerTop = awlui::Cursor().y;
    const awlui::ColumnLabel labels[] = {
        {L("mobweight.col_mob"), 12.0f * s, false},
        {narrow ? nullptr : L("common.hits"), hitsR, true},
        {L("common.damage"), damageR, true},
        {L("common.share"), shareR, true},
        {L("mobweight.col_weight"), weightX, false},
        {L("mobweight.col_counts"), countsR, true},
    };
    awlui::ColumnLabels(labels, 6, width, 24.0f * s);
    if (axis) awlui::TimeAxis(*axis, headerTop, 24.0f * s, -1);

    // The footer: put every weight back, asked in place
    const float footerH = settings.weights.empty() ? 0.0f
                          : confirmReset_
                              ? awlui::InlineConfirmHeight(L("mobweight.reset_confirm_msg"), L("mobweight.use_defaults_all"),
                                                           L("spells.keep"), width) + 8.0f * s
                              : 32.0f * s;
    const float areaTop = awlui::Cursor().y;
    awlui::MoveTo(ImVec2(left, areaTop));
    awlui::BeginArea("##mobs", ImVec2(width, std::max(max.y - areaTop - footerH, 1.0f)));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float rowH = 32.0f * s;
    int listed = 0;
    for (const CreatureRow* creaturePtr : ordered) {
        const CreatureRow& creature = *creaturePtr;
        auto it = settings.weights.find(creature.npcId);
        const bool mine = it != settings.weights.end();
        if (tab_ == 1 && !mine) continue;
        if (!matches(creature)) continue;
        ++listed;
        awlui::PushId(static_cast<int>(creature.npcId));
        const awlui::RowState row = awlui::BeginRow("##mob", width, rowH);
        const float nameRight = narrow ? hitsR + 56.0f * s : hitsR - 56.0f * s;
        awlui::CellText(row, 12.0f * s, nameRight - 12.0f * s, TextRole::Subheading, creature.name.c_str());
        const float idX = 12.0f * s + std::min(awlui::TextWidth(TextRole::Subheading, creature.name.c_str()),
                                               nameRight - 12.0f * s) + 8.0f * s;
        awlui::CellText(row, idX, nameRight - idX, TextRole::NumberSmall, std::to_string(creature.npcId).c_str(),
                        T::TextDisabled);
        if (row.hovered && awlui::MouseIn(row.min, ImVec2(row.min.x + nameRight, row.max.y))) {
            std::string tip = LF("mobweight.hits_fmt", creature.hitCount);
            if (creature.spawns > 1) tip += "  " + LF("mobweight.spawns", creature.spawns);
            awlui::ShowTooltip(tip.c_str());
        }
        if (!narrow) awlui::CellFigure(row, hitsR, std::to_string(creature.hitCount).c_str(), T::TextSecondary);
        awlui::CellFigure(row, damageR, awlui::format::formatAmount(creature.damage).c_str(), T::TextSecondary);
        const std::string share = totalDamage_ > 0
            ? std::to_string(static_cast<int>(std::lround(100.0 * creature.damage / totalDamage_))) + "%"
            : std::string();
        awlui::CellFigure(row, shareR, share.c_str(), T::TextSecondary);

        float weight = mine ? it->second : 1.0f;
        awlui::MoveTo(ImVec2(row.min.x + weightX, (row.min.y + row.max.y) * 0.5f - 12.0f * s));
        if (awlui::WeightCell("##weight", &weight, weightW, row.hovered, settings.enabled)) {
            if (weight < 0.9995f) {
                settings.weights[creature.npcId] = weight;
            } else {
                // Back at 100% means full credit - drop the entry
                settings.weights.erase(creature.npcId);
            }
            saveAndFlagChanged();
        }
        if (awlui::LastItemHovered()) {
            awlui::ItemTooltip((std::string(L("mobweight.cell_tip")) + "\n" + L("mobweight.cell_tip_keys")).c_str());
        }
        if (axis) {
            awlui::TrackSpans(*axis, row.min.y, rowH, creature.activity.data(),
                              static_cast<int>(creature.activity.size()), 10.0f * s);
        }
        const float applied = settings.enabled ? weight : 1.0f;
        const int64_t counts = static_cast<int64_t>(std::llround(creature.damage * static_cast<double>(applied)));
        awlui::CellFigure(row, countsR, awlui::format::formatAmount(counts).c_str(),
                          applied < 0.9995f ? T::TextPrimary : T::TextSecondary);
        if (awlui::CellSource(row, sourceR, mine ? yours : byDefault, mine, revert)) {
            settings.weights.erase(creature.npcId);
            saveAndFlagChanged();
        }
        awlui::EndRow();
        awlui::PopId();
    }
    if (listed == 0) {
        const awlui::RowState row = awlui::BeginRow("##none", width, rowH);
        std::string text;
        if (rows_.empty()) {
            text = who.empty() ? std::string(L("empty.select_encounter_hint")) : LF("mobweight.no_mobs", who.c_str());
        } else if (!needle.empty()) {
            text = LF("mobweight.no_match_fmt", search_);
        } else {
            text = L("mobweight.none_changed");
        }
        awlui::CellText(row, 12.0f * s, width - 24.0f * s, TextRole::Body, text.c_str(), T::TextMuted);
        awlui::EndRow();
    }

    // Saved weights for mobs that aren't in this fight, so leftovers from
    // earlier fights can be cleared
    std::vector<uint32_t> others;
    for (const auto& [npcId, weight] : settings.weights) {
        const bool here = std::any_of(rows_.begin(), rows_.end(),
                                      [npcId](const CreatureRow& row) { return row.npcId == npcId; });
        if (!here) others.push_back(npcId);
    }
    std::sort(others.begin(), others.end());
    if (!others.empty()) {
        awlui::Reserve(ImVec2(width, 24.0f * s));
        if (awlui::BeginDisclosure(L("mobweight.not_in_pull"), std::to_string(others.size()).c_str(), &showOthers_)) {
            for (uint32_t npcId : others) {
                awlui::PushId(static_cast<int>(npcId));
                const awlui::RowState row = awlui::BeginRow("##other", width, rowH);
                awlui::CellText(row, 12.0f * s, 0.0f, TextRole::Body, L("mobweight.no_name"), T::TextMuted);
                const float idX = 12.0f * s + awlui::TextWidth(TextRole::Body, L("mobweight.no_name")) + 8.0f * s;
                awlui::CellText(row, idX, 0.0f, TextRole::NumberSmall, std::to_string(npcId).c_str());
                float weight = settings.weights[npcId];
                awlui::MoveTo(ImVec2(row.min.x + weightX, (row.min.y + row.max.y) * 0.5f - 12.0f * s));
                if (awlui::WeightCell("##weight", &weight, weightW, row.hovered, settings.enabled)) {
                    if (weight < 0.9995f) {
                        settings.weights[npcId] = weight;
                    } else {
                        settings.weights.erase(npcId);
                    }
                    saveAndFlagChanged();
                }
                if (awlui::CellSource(row, sourceR, yours, true, revert)) {
                    settings.weights.erase(npcId);
                    saveAndFlagChanged();
                }
                awlui::EndRow();
                awlui::PopId();
            }
        }
        awlui::EndDisclosure();
    }
    awlui::PopSpacing();
    awlui::FadeAreaBottom(24.0f * s, T::Surface0);
    awlui::EndArea();

    // Every saved weight back to 100%, asked in place
    if (!settings.weights.empty()) {
        const float footY = max.y - footerH + 4.0f * s;
        awlui::MoveTo(ImVec2(left, footY));
        if (confirmReset_) {
            const awlui::ConfirmResult answer =
                awlui::InlineConfirm("##reset", L("mobweight.reset_confirm_msg"), L("mobweight.use_defaults_all"),
                                     L("spells.keep"), width, 0.0f);
            if (answer == awlui::ConfirmResult::Confirmed) {
                settings.weights.clear();
                saveAndFlagChanged();
                confirmReset_ = false;
            } else if (answer == awlui::ConfirmResult::Cancelled) {
                confirmReset_ = false;
            }
        } else {
            const char* link = L("mobweight.use_defaults_all");
            awlui::MoveTo(ImVec2(max.x - awlui::ButtonWidth(link, awlui::ButtonSize::Sm, false, false,
                                                             awlui::ButtonVariant::Link),
                                 footY + 4.0f * s));
            if (awlui::Button(link, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) confirmReset_ = true;
        }
    }
    awlui::PopSpacing();
}

void UIMobWeightPanel::rebuildRowsFromEvents(const ExtractedData* data, const std::string& actorGuid) {
    rows_.clear();
    totalDamage_ = 0;
    if (!data) return;

    // An npc id alone doesn't make something a mob to weight: a hunter pet,
    // a Death Knight's ghouls and a shaman's totems all have npc ids and all
    // take damage. The log's own hostility flags separate them.
    //
    // The event's owner field can't stand in for this: it is only set when
    // the log tagged the event as a pet's action, and damage taken by a pet
    // usually carries no owner.
    //
    // Matched by npc id, not by GUID: an import writes the spawn instance
    // into a mob's position GUIDs but not into its damage ones, so the two
    // never compare equal.
    const std::unordered_set<uint32_t> hostileNpcIds = data->hostileNpcIds();
    // Names by npc id for the same reason
    std::unordered_map<uint32_t, const std::string*> nameOf;
    for (const auto& [guid, name] : data->guidToNameMap) {
        const uint32_t npcId = name.empty() ? 0 : data->npcIdOf(guid);
        if (npcId != 0) nameOf.try_emplace(npcId, &name);
    }
    // Never adds to the interner: a player missing from it dealt no damage
    const bool everyone = actorGuid.empty();
    const uint32_t actor = everyone ? StringInterner::INVALID : guidInterner().find(actorGuid);

    // One row per npc id, counting the damage-taken records folded across
    // every spawn of that mob; the damage is the player's own, pets included
    std::unordered_map<uint32_t, CreatureRow> byNpcId;
    std::unordered_map<uint32_t, std::unordered_set<uint32_t>> spawnsOf;
    std::unordered_map<uint32_t, std::vector<int64_t>> binsOf;
    for (const auto& event : data->combatEvents) {
        if (event.event_type != CombatEventType::DamageDealt) continue;

        std::string_view guid = guidInterner().lookup(event.target_guid_id);

        uint32_t npcId = data->npcIdOf(guid);
        if (npcId == 0) continue;   // players, pets without npc ids, etc.
        if (!hostileNpcIds.count(npcId)) continue;

        auto& row = byNpcId[npcId];
        row.npcId = npcId;
        ++row.hitCount;
        spawnsOf[npcId].insert(event.target_guid_id);
        if (row.name.empty()) {
            const auto it = nameOf.find(npcId);
            if (it != nameOf.end()) row.name = *it->second;
        }
        const bool theirs = everyone || (actor != StringInterner::INVALID &&
                                         (event.source_guid_id == actor || event.owner_guid_id == actor));
        if (!theirs || event.timestamp_ms < 0) continue;
        row.damage += event.amount;
        auto& bins = binsOf[npcId];
        const size_t bin = static_cast<size_t>(event.timestamp_ms / kBinMs);
        if (bins.size() <= bin) bins.resize(bin + 1, 0);
        bins[bin] += event.amount;
    }

    rows_.reserve(byNpcId.size());
    for (auto& [npcId, row] : byNpcId) {
        if (row.name.empty()) {
            row.name = std::to_string(npcId);   // No name in the log
        }
        row.spawns = static_cast<int>(spawnsOf[npcId].size());
        row.activity = activityFrom(binsOf[npcId]);
        totalDamage_ += row.damage;
        rows_.push_back(std::move(row));
    }

    // The mobs the player hit hardest first
    std::sort(rows_.begin(), rows_.end(), [](const CreatureRow& a, const CreatureRow& b) {
        if (a.damage != b.damage) return a.damage > b.damage;
        return a.name < b.name;
    });
}

void UIMobWeightPanel::rebuildRows(const CombatDatabase* combatDb,
                                   const std::unordered_map<std::string, std::string>* guidToName) {
    rows_.clear();
    totalDamage_ = 0;
    if (!combatDb) return;

    // Every damaged unit appears as a key in the damage-taken index.
    // Fold spawns of the same npc id into one row.
    const auto& petToOwner = combatDb->getPetToOwnerMap();
    std::unordered_map<uint32_t, CreatureRow> byNpcId;
    for (const auto& [guidId, records] : combatDb->getDamageTakenIndex()) {
        std::string_view guid = guidInterner().lookup(guidId);
        uint32_t npcId = combatDb->creatureIdOf(guid);
        if (npcId == 0) continue;  // players, pets without npc ids, etc.

        // Skip a player's own summons (a hunter pet, a DK's army). They
        // take damage and carry npc ids, but they're not mobs to weight.
        auto ownerIt = petToOwner.find(guidId);
        if (ownerIt != petToOwner.end() &&
            guidInterner().lookup(ownerIt->second).starts_with("Player-")) {
            continue;
        }

        auto& row = byNpcId[npcId];
        row.npcId = npcId;
        row.hitCount += records.size();
        ++row.spawns;
        for (const CombatRecord* record : records) row.damage += record->amount;
    }

    // A report's damage can leave out which spawn was hit, so a mob takes the
    // name of any unit with its npc id
    if (guidToName) {
        for (const auto& [guid, name] : *guidToName) {
            const auto it = byNpcId.find(combatDb->creatureIdOf(guid));
            if (it != byNpcId.end() && it->second.name.empty()) it->second.name = MobWeightSettings::nameWithoutSpawn(name);
        }
    }

    rows_.reserve(byNpcId.size());
    for (auto& [npcId, row] : byNpcId) {
        if (row.name.empty()) {
            // No name in the log - show the npc id instead
            row.name = std::to_string(npcId);
        }
        totalDamage_ += row.damage;
        rows_.push_back(std::move(row));
    }

    std::sort(rows_.begin(), rows_.end(), [](const CreatureRow& a, const CreatureRow& b) {
        if (a.damage != b.damage) return a.damage > b.damage;
        return a.name < b.name;
    });
}

void UIMobWeightPanel::saveAndFlagChanged() {
    auto& cache = SettingsCache::instance();
    cache.get().mobWeightSettingsJson = MobWeightSettings::instance().toJson();
    cache.markDirty();
    weightsChanged_ = true;
}
