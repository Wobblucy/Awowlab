#include "LiveLogEvents.h"
#include "Txttokenizer/Txttokenizer.h"
#include "Parser/Parser.h"
#include "Parser/Parser_Aura.h"
#include "Parser/Parser_Cast.h"
#include "Parser/Parser_Combatant_Info.h"
#include "Parser/Parser_Unit.h"
#include "Core/StringInterner.h"
#include "Core/Utils/ColorUtils.h"  // awow::getActorTypeFromGuid
#include "Database/EmoteText.h"     // awow::emote::emoteTextFromTokens
#include "Database/OutputWriter/CombatLines.h"
#include "Database/OutputWriter/Extractors/DeathResurrectExtractor.h"
#include "Database/OutputWriter/Extractors/DispelInterruptExtractor.h"

#include <algorithm>
#include <fstream>

void LogNames::add(const LogNames& other) {
    for (const auto& entry : other.guidToName) guidToName.insert(entry);
    for (const auto& entry : other.spellIdToName) spellIdToName.insert(entry);
    for (const auto& entry : other.guidToSpecId) guidToSpecId.insert(entry);
    for (const auto& entry : other.petToOwner) petToOwner.insert(entry);
}

bool isCombatEventType(std::string_view eventType) {
    return eventType == "SPELL_DAMAGE" || eventType == "RANGE_DAMAGE" ||
           eventType == "SPELL_PERIODIC_DAMAGE" || eventType == "SWING_DAMAGE_LANDED" ||
           eventType == "DAMAGE_SPLIT" ||
           eventType == "SPELL_HEAL" || eventType == "SPELL_PERIODIC_HEAL" ||
           eventType == "SPELL_DAMAGE_SUPPORT" || eventType == "SPELL_PERIODIC_DAMAGE_SUPPORT" ||
           eventType == "SWING_DAMAGE_LANDED_SUPPORT" ||
           eventType == "SPELL_HEAL_SUPPORT" || eventType == "SPELL_PERIODIC_HEAL_SUPPORT" ||
           eventType == "SPELL_ABSORBED" || eventType == "SPELL_ABSORBED_SUPPORT" ||
           eventType == "SPELL_MISSED" || eventType == "SPELL_PERIODIC_MISSED" ||
           eventType == "RANGE_MISSED" || eventType == "SWING_MISSED" ||
           eventType == "SPELL_DISPEL" || eventType == "SPELL_INTERRUPT" ||
           eventType == "SPELL_STOLEN";
}

void rememberSpec(const std::vector<std::string_view>& tokens, LogNames& names) {
    using Parser = parser::EventParser<parser::CombatantInfoTag>;
    if (tokens.size() < Parser::minimum_token_count()) return;

    const std::string_view playerGuid = Parser::extract_player_guid(tokens);
    const uint16_t specId = Parser::extract_spec_id(tokens);
    if (!playerGuid.empty() && specId > 0) {
        names.guidToSpecId[std::string(playerGuid)] = specId;
    }
}

int64_t logLineTimeMs(std::string_view date, std::string_view time) {
    // The parser's own conversion, so pull times and the parser's encounter
    // timestamps share one epoch base. It caches the date part, so this is
    // cheap per line.
    thread_local std::vector<std::string_view> tokens(2);
    tokens[0] = date;
    tokens[1] = time;
    return static_cast<int64_t>(parser::EventParser<void>::parse_timestamp_ms(tokens));
}

namespace {

// The owner a hit names when that is a player, which rules out the
// "0000000000000000" placeholder and NPC guardians. Otherwise whoever
// summoned the source, or nobody.
uint32_t ownerOf(const CombatEvent& event, const LogNames& names) {
    const std::string_view named = guidInterner().lookup(event.owner_guid_id);
    if (named.starts_with("Player-")) return event.owner_guid_id;

    const auto it = names.petToOwner.find(std::string(guidInterner().lookup(event.source_guid_id)));
    return it != names.petToOwner.end() ? guidInterner().intern(it->second) : 0;
}

// Health and power of the unit the advanced block describes: usually the
// target of a hit, either side of a heal
void storeResources(CombatDataBundle& data, std::string_view source, std::string_view dest,
                    const AdvancedUnitInfo& info, int32_t timestamp_ms) {
    if (info.info_guid.empty() || (info.info_guid != source && info.info_guid != dest)) return;
    if (info.max_hp == 0) return;  // Advanced logging is off

    ResourceStatusRecord record{};
    record.timestamp_ms = timestamp_ms;
    record.current_health = info.current_hp;
    record.max_health = info.max_hp;
    record.current_power = info.current_power;
    record.max_power = info.max_power;
    record.powertype = info.power_type;

    // ResourceDatabase binary-searches this table, so it must stay sorted,
    // which adding in log order keeps it
    data.actorMap[guidInterner().intern(info.info_guid)].resource_status_table.push_back(record);
}

} // namespace

void storeLogLine(CombatDataBundle& data, LogNames& names,
                  const std::unordered_set<uint32_t>& trackedDefensives,
                  const std::vector<std::string_view>& tokens,
                  std::string_view eventType, int32_t timestamp_ms) {
    using namespace awow::extract;

    // The first name seen for a guid or spell id is the one kept
    const auto learnName = [&names](std::string_view guid, std::string_view name) {
        if (!guid.empty() && !name.empty()) {
            names.guidToName.try_emplace(std::string(guid), std::string(name));
        }
    };
    const auto learnSpellName = [&names](uint32_t spellId, std::string_view name) {
        if (spellId > 0 && !name.empty()) {
            names.spellIdToName.try_emplace(spellId, std::string(name));
        }
    };

    // Damage, healing, absorbs and misses, read the same way for the replay.
    // Every event gets this log's own time.
    const auto positioned = [&](const auto& line) {
        learnName(line.source_guid, line.source_name);
        learnName(line.dest_guid, line.dest_name);
        storeResources(data, line.source_guid, line.dest_guid, line.advanced_info, timestamp_ms);
    };
    const auto tableFor = [&data](const CombatEvent& event, uint32_t actor) -> std::vector<CombatRecord>& {
        ActorTable& table = data.actorMap[actor];
        return event.event_type == CombatEventType::HealingDone ? table.healing_done_table
                                                                : table.damage_dealt_table;
    };
    const auto combat = [&](CombatEvent&& event) {
        event.timestamp_ms = timestamp_ms;
        event.owner_guid_id = ownerOf(event, names);
        tableFor(event, event.source_guid_id).push_back(recordOf(event));
    };
    const auto support = [&](CombatEvent&& event, std::string_view sourceGuid, bool isSwing) {
        event.timestamp_ms = timestamp_ms;
        if (const auto source = guidInterner().intern(sourceGuid); source != StringInterner::INVALID) {
            takeShareOffHit(tableFor(event, source), event, isSwing, [](const CombatRecord&) { return true; });
        }
        combat(std::move(event));
    };
    const auto missed = [&](MissedEvent&& event) {
        event.timestamp_ms = timestamp_ms;
        data.missedEvents.push_back(std::move(event));
    };
    const auto absorbed = [&](AbsorbEvent&& event) {
        event.timestamp_ms = timestamp_ms;
        data.absorbEvents.push_back(std::move(event));
    };
    const CombatSink sink{positioned, learnName, learnSpellName, combat, support, missed, absorbed};

    if (readCombatLine(eventType, tokens, sink)) return;
    if (extractDispelInterruptEvent(eventType, tokens, data.dispelEvents, learnSpellName, learnName, timestamp_ms)) return;
    if (extractDeathResurrectEvent(eventType, tokens, data.deathEvents, data.resurrectEvents, learnName, timestamp_ms)) {
        if (!data.deathEvents.empty()) {
            const DeathEvent& last = data.deathEvents.back();
            learnSpellName(last.killing_spell_id, last.killing_spell_name);
        }
        return;
    }

    // Auras are kept only for the spell ids tracked as defensives, so the
    // death recap can tell whether the player had one up. With nothing
    // tracked (the default) these lines are skipped before parsing.
    if (eventType == "SPELL_AURA_APPLIED" || eventType == "SPELL_AURA_REMOVED" ||
             eventType == "SPELL_AURA_REFRESH") {
        if (!trackedDefensives.empty() &&
            tokens.size() >= parser::EventParser<parser::SpellAuraAppliedTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellAuraAppliedTag>::parse_and_return(tokens);
            // Defensives are buffs on players, so debuffs and other
            // targets are skipped
            if (line.aura_type == AuraType::BUFF &&
                line.spell.spell_id > 0 &&
                trackedDefensives.count(line.spell.spell_id) &&
                awow::getActorTypeFromGuid(line.dest_guid) == ActorType::Player) {
                learnName(line.dest_guid, line.dest_name);
                names.spellIdToName.try_emplace(line.spell.spell_id, std::string(line.spell.spell_name));

                AuraEvent aura;
                aura.target_guid = std::string(line.dest_guid);
                aura.source_guid = std::string(line.source_guid);
                aura.spell_id = line.spell.spell_id;
                aura.spell_name = std::string(line.spell.spell_name);
                aura.aura_type = line.aura_type;
                aura.timestamp_ms = timestamp_ms;
                aura.event_type = (eventType == "SPELL_AURA_REMOVED")
                    ? AuraEventType::Removed
                    : (eventType == "SPELL_AURA_REFRESH" ? AuraEventType::Refresh
                                                         : AuraEventType::Applied);
                aura.stacks = 1;
                data.auraEvents.push_back(std::move(aura));
            }
        }
    }
    // For the CC breaks meter
    else if (eventType == "SPELL_AURA_BROKEN") {
        if (tokens.size() >= parser::EventParser<parser::SpellAuraBrokenTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellAuraBrokenTag>::parse_and_return(tokens);
            learnName(line.source_guid, line.source_name);
            learnName(line.dest_guid, line.dest_name);
            learnSpellName(line.spell.spell_id, line.spell.spell_name);
            AuraEvent aura;
            aura.target_guid = std::string(line.dest_guid);
            aura.source_guid = std::string(line.source_guid);
            aura.spell_id = line.spell.spell_id;
            aura.spell_name = std::string(line.spell.spell_name);
            aura.aura_type = line.aura_type;
            aura.timestamp_ms = timestamp_ms;
            aura.event_type = AuraEventType::Broken;
            aura.stacks = 1;
            data.auraEvents.push_back(std::move(aura));
        }
    }
    else if (eventType == "SPELL_AURA_BROKEN_SPELL") {
        if (tokens.size() >= parser::EventParser<parser::SpellAuraBrokenSpellTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellAuraBrokenSpellTag>::parse_and_return(tokens);
            learnName(line.source_guid, line.source_name);
            learnName(line.dest_guid, line.dest_name);
            learnSpellName(line.spell.spell_id, line.spell.spell_name);
            AuraEvent aura;
            aura.target_guid = std::string(line.dest_guid);
            aura.source_guid = std::string(line.source_guid);
            aura.spell_id = line.spell.spell_id;
            aura.spell_name = std::string(line.spell.spell_name);
            aura.aura_type = line.aura_type;
            aura.timestamp_ms = timestamp_ms;
            aura.event_type = AuraEventType::BrokenSpell;
            aura.stacks = 1;
            aura.breaking_spell_id = line.extra_spell_id;
            aura.breaking_spell_name = std::string(line.extra_spell_name);
            data.auraEvents.push_back(std::move(aura));
        }
    }
    // Pet ownership for ownerOf() when a pet's own events have
    // no owner in the advanced block
    else if (eventType == "SPELL_SUMMON") {
        if (tokens.size() >= parser::EventParser<parser::SpellSummonTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellSummonTag>::parse_and_return(tokens);
            learnName(line.source_guid, line.source_name);
            learnName(line.dest_guid, line.dest_name);
            // Player summons of non-players only. WoW also writes
            // SPELL_SUMMON with a player as the target (buff proxies, Time
            // Skip clones), and keeping those would hand that player's
            // damage to the caster.
            if (!line.dest_guid.empty() &&
                line.source_guid.starts_with("Player-") &&
                !line.dest_guid.starts_with("Player-")) {
                names.petToOwner[std::string(line.dest_guid)] = std::string(line.source_guid);
            }
        }
    }
    // "First cast of X" phase rules need only the earliest cast of each
    // spell. The cast-start tag reads just the base and spell fields, so
    // this also works on logs without advanced logging.
    else if (eventType == "SPELL_CAST_SUCCESS") {
        if (tokens.size() >= parser::EventParser<parser::SpellCastStartTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellCastStartTag>::parse_and_return(tokens);
            learnName(line.source_guid, line.source_name);
            learnSpellName(line.spell.spell_id, line.spell.spell_name);
            if (line.spell.spell_id > 0) {
                auto [it, inserted] = data.firstCasts.try_emplace(line.spell.spell_id);
                if (inserted) {
                    it->second.time_ms = timestamp_ms;
                    it->second.spell_name = std::string(line.spell.spell_name);
                    it->second.hostile_source = line.source_flags.isHostile();
                }
            }
        }
        // A pet's cast describes the pet and names its owner. A hunter's pet
        // has no summon line, and its damage lines describe the target.
        if (tokens.size() >= parser::EventParser<parser::SpellCastSuccessTag>::expected_token_count()) {
            auto line = parser::EventParser<parser::SpellCastSuccessTag>::parse_and_return(tokens);
            const uint32_t petOrGuardian = UnitFlagMasks::TYPE_PET | UnitFlagMasks::TYPE_GUARDIAN;
            if ((line.source_flags.raw & petOrGuardian) != 0 &&
                line.advanced_info.info_guid == line.source_guid &&
                !line.source_guid.starts_with("Player-") &&
                line.advanced_info.owner_guid.starts_with("Player-")) {
                std::string petGuid(line.source_guid);
                if (!names.petToOwner.contains(petGuid)) {
                    names.petToOwner.emplace(std::move(petGuid), std::string(line.advanced_info.owner_guid));
                }
            }
        }
    }
    // Boss speech, for "first emote saying X" phase rules and the phase
    // editor's list of split points. EMOTE lines have no flag fields
    // (source guid at [3], text from [7]) and the text is unquoted, so it
    // is rebuilt from the tokens the same way the offline extractor does.
    else if (eventType == "EMOTE") {
        if (tokens.size() >= 8 && data.emotes.size() < CombatDataBundle::kMostEmotes) {
            EmoteEvent emote;
            emote.timestamp_ms = timestamp_ms;
            emote.source_guid = std::string(tokens[3]);
            emote.source_name = std::string(tokens[4]);
            emote.text = awow::emote::emoteTextFromTokens(tokens);
            if (!emote.text.empty()) {
                names.guidToName.try_emplace(emote.source_guid, emote.source_name);
                data.emotes.push_back(std::move(emote));
            }
        }
    }
    // One line per player at each encounter or key start. Only the spec id
    // is read, for class-coloured bars; gear and talents are skipped.
    else if (eventType == "COMBATANT_INFO") {
        rememberSpec(tokens, names);
    }
}

void readLogSegment(const std::filesystem::path& logPath, int64_t logStart_ms,
                    const PullSegment& segment,
                    const std::unordered_set<uint32_t>& trackedDefensives,
                    CombatDataBundle& data, LogNames& names,
                    const std::function<bool()>& wanted) {
    if (segment.startByteOffset >= segment.endByteOffset) return;

    std::ifstream file(logPath, std::ios::binary);
    if (!file) return;

    // Segments start at the start of a line. Should one ever not, the rest of
    // that line is no use.
    bool midLine = false;
    if (segment.startByteOffset > 0) {
        file.seekg(static_cast<std::streamoff>(segment.startByteOffset - 1));
        char before = 0;
        if (!file.get(before)) return;
        midLine = before != '\n';
    }

    // In pieces, so a long pull needs neither its whole text in memory nor
    // its whole time before it can be stopped
    constexpr size_t kPiece = 4 * 1024 * 1024;
    const int64_t segmentStart_ms = logStart_ms + segment.startTime_ms;
    size_t left = segment.endByteOffset - segment.startByteOffset;
    std::string buffer;
    while (left > 0 && (!wanted || wanted())) {
        const size_t have = buffer.size();
        const size_t take = (std::min)(left, kPiece);
        buffer.resize(have + take);
        file.read(buffer.data() + have, static_cast<std::streamsize>(take));
        const size_t got = static_cast<size_t>(file.gcount());
        buffer.resize(have + got);
        if (got == 0) return;
        left -= got;

        if (midLine) {
            const size_t newline = buffer.find('\n');
            if (newline == std::string::npos) continue;
            buffer.erase(0, newline + 1);
            midLine = false;
        }
        const size_t lastNewline = buffer.rfind('\n');
        if (lastNewline == std::string::npos) continue;
        std::string unfinished = buffer.substr(lastNewline + 1);
        buffer.resize(lastNewline + 1);

        tokenized_segment tokenizer;
        for (const auto& tokens : tokenizer.tokenize(buffer.c_str(), buffer.size())) {
            if (tokens.size() < 3) continue;
            const auto timestamp_ms = static_cast<int32_t>(logLineTimeMs(tokens[0], tokens[1]) - segmentStart_ms);
            storeLogLine(data, names, trackedDefensives, tokens, tokens[2], timestamp_ms);
        }
        buffer = std::move(unfinished);
    }
}
