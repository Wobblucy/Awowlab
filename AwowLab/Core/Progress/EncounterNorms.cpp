#include "Core/Progress/EncounterNorms.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <string_view>

namespace progress {

namespace {

std::optional<MarkKind> kindOf(std::string_view name) {
    if (name == "start") return MarkKind::CastStart;
    if (name == "cast") return MarkKind::Cast;
    if (name == "gained") return MarkKind::Gained;
    if (name == "lost") return MarkKind::Lost;
    return std::nullopt;
}

const rapidjson::Value* member(const rapidjson::Value& object, const char* name) {
    if (!object.IsObject()) return nullptr;
    const auto it = object.FindMember(name);
    return it == object.MemberEnd() ? nullptr : &it->value;
}

int intOf(const rapidjson::Value& object, const char* name) {
    const rapidjson::Value* v = member(object, name);
    return v && v->IsInt() ? v->GetInt() : 0;
}

bool flag(const rapidjson::Value& object, const char* name) {
    const rapidjson::Value* v = member(object, name);
    return v && v->IsTrue();
}

float at(const rapidjson::Value& list, rapidjson::SizeType i) {
    return list.IsArray() && i < list.Size() && list[i].IsNumber() ? list[i].GetFloat() : 0.0f;
}

EncounterNorm readDifficulty(const rapidjson::Value& json) {
    EncounterNorm norm;
    norm.kills = intOf(json, "kills");
    norm.lengthSec = intOf(json, "lengthSec");
    norm.phasesRepeat = flag(json, "repeat");
    if (const rapidjson::Value* stages = member(json, "stages"); stages && stages->IsArray()) {
        for (const auto& s : stages->GetArray()) {
            norm.stages[intOf(s, "phase")] = {intOf(s, "number"), flag(s, "intermission")};
        }
    }
    if (const rapidjson::Value* phases = member(json, "phases"); phases && phases->IsArray()) {
        for (const auto& p : phases->GetArray()) {
            const rapidjson::Value* on = member(p, "on");
            const auto kind = on && on->IsString() ? kindOf(on->GetString()) : std::nullopt;
            if (!kind) continue;
            norm.phases.push_back({intOf(p, "phase"), *kind, static_cast<uint32_t>(intOf(p, "spell")),
                                   intOf(p, "shiftMs"), flag(p, "first")});
        }
    }
    if (const rapidjson::Value* spells = member(json, "spells"); spells && spells->IsObject()) {
        for (const auto& entry : spells->GetObj()) {
            SpellNorm& s = norm.spells[static_cast<uint32_t>(std::strtoul(entry.name.GetString(), nullptr, 10))];
            if (const rapidjson::Value* hit = member(entry.value, "hit")) {
                s.nonTanksHit = at(*hit, 0);
                s.tanksHit = at(*hit, 1);
                s.killsSeen = at(*hit, 2);
                s.wide = at(*hit, 3);
            }
            s.soak = flag(entry.value, "soak");
            if (const rapidjson::Value* rates = member(entry.value, "perMin"); rates && rates->IsObject()) {
                for (const auto& r : rates->GetObj()) {
                    s.perMinute[std::atoi(r.name.GetString())] = {at(r.value, 0), at(r.value, 1), at(r.value, 2)};
                }
            }
        }
    }
    return norm;
}

void readNotePhases(const rapidjson::Value& json, EncounterNorm& norm) {
    if (!json.IsArray()) return;
    norm.noteSinglePhase = json.Empty();
    for (const auto& p : json.GetArray()) {
        const rapidjson::Value* on = member(p, "on");
        const rapidjson::Value* number = member(p, "ph");
        const auto kind = on && on->IsString() ? kindOf(on->GetString()) : std::nullopt;
        if (!kind) continue;
        norm.notePhases.push_back({number && number->IsNumber() ? number->GetFloat() : 0.0f, *kind,
                                   static_cast<uint32_t>(intOf(p, "spell")), intOf(p, "shiftMs"), (std::max)(1, intOf(p, "time"))});
    }
}

}  // namespace

bool EncounterNorms::load(const std::string& path) {
    encounters_.clear();
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    rapidjson::Document json;
    json.Parse(text.c_str(), text.size());
    const rapidjson::Value* encounters = json.HasParseError() ? nullptr : member(json, "encounters");
    if (!encounters || !encounters->IsObject()) return false;
    for (const auto& e : encounters->GetObj()) {
        const rapidjson::Value* note = member(e.value, "note");
        const rapidjson::Value* difficulties = member(e.value, "difficulties");
        if (!difficulties || !difficulties->IsObject()) continue;
        auto& known = encounters_[static_cast<uint32_t>(std::strtoul(e.name.GetString(), nullptr, 10))];
        for (const auto& d : difficulties->GetObj()) {
            EncounterNorm& norm = known[static_cast<uint32_t>(std::strtoul(d.name.GetString(), nullptr, 10))];
            norm = readDifficulty(d.value);
            if (note) readNotePhases(*note, norm);
        }
    }
    return true;
}

const EncounterNorm* EncounterNorms::find(uint32_t encounterId, uint32_t difficulty) const {
    const auto encounter = encounters_.find(encounterId);
    if (encounter == encounters_.end() || encounter->second.empty()) return nullptr;
    const auto& known = encounter->second;
    if (const auto it = known.find(difficulty); it != known.end()) return &it->second;
    // Normal is closest to Heroic, Raid Finder to Normal; the numbers run the
    // same way for all but Raid Finder (17), which is easier than Normal (14)
    const uint32_t wanted = difficulty == 17 ? 13 : difficulty;
    const auto nearest = std::ranges::min_element(known, {}, [&](const auto& d) {
        return d.first > wanted ? d.first - wanted : wanted - d.first;
    });
    return &nearest->second;
}

std::vector<PhaseSpan> phasesOf(const PullFacts& pull, const EncounterNorm* norm) {
    std::vector<std::pair<int32_t, int>> starts;
    if (norm) {
        for (const PhaseStart& rule : norm->phases) {
            for (const EnemyMark& m : pull.marks) {
                if (m.spellId != rule.spellId || m.kind != rule.on) continue;
                for (const int32_t ms : m.atMs) {
                    starts.emplace_back((std::max)(0, ms + rule.shiftMs), rule.phase);
                    if (rule.firstOnly) break;
                }
            }
        }
    }
    std::ranges::sort(starts);
    std::vector<PhaseSpan> out{{1, 0, pull.durationMs}};
    for (const auto& [ms, phase] : starts) {
        // The same phase told twice is one
        if (phase == out.back().phase || ms >= pull.durationMs) continue;
        out.back().endMs = ms;
        out.push_back({phase, ms, pull.durationMs});
    }
    return out;
}

}  // namespace progress
