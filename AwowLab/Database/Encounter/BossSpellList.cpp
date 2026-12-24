#include "Encounter/BossSpellList.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string_view>

namespace boss_spells {

namespace {

SpellKind kindFrom(std::string_view kind) {
    if (kind == "buff") return SpellKind::Buff;
    if (kind == "debuff") return SpellKind::Debuff;
    if (kind == "raid") return SpellKind::Raid;
    if (kind == "tank") return SpellKind::Tank;
    if (kind == "target") return SpellKind::Target;
    if (kind == "script") return SpellKind::Script;
    return SpellKind::Unknown;
}

uint32_t idOf(const rapidjson::Value& row, const char* key) {
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsUint() ? it->value.GetUint() : 0;
}

bool flagOf(const rapidjson::Value& row, const char* key, bool missing) {
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsBool() ? it->value.GetBool() : missing;
}

std::string textOf(const rapidjson::Value& row, const char* key) {
    const auto it = row.FindMember(key);
    return it != row.MemberEnd() && it->value.IsString() ? it->value.GetString() : std::string();
}

}  // namespace

GuideSpells loadGuideSpells(const std::string& path) {
    GuideSpells bosses;
    std::ifstream file(path, std::ios::binary);
    if (!file) return bosses;
    std::stringstream text;
    text << file.rdbuf();
    rapidjson::Document doc;
    if (doc.Parse(text.str().c_str()).HasParseError() || !doc.IsObject()) return bosses;
    const auto abilities = doc.FindMember("abilities");
    if (abilities == doc.MemberEnd() || !abilities->value.IsObject()) return bosses;

    for (auto boss = abilities->value.MemberBegin(); boss != abilities->value.MemberEnd(); ++boss) {
        const uint32_t encounter = static_cast<uint32_t>(std::strtoul(boss->name.GetString(), nullptr, 10));
        if (encounter == 0 || !boss->value.IsArray()) continue;
        std::vector<BossSpell>& spells = bosses[encounter];
        for (const rapidjson::Value& row : boss->value.GetArray()) {
            if (!row.IsObject()) continue;
            BossSpell spell;
            spell.spellId = idOf(row, "spell");
            if (spell.spellId == 0) continue;
            spell.parentId = idOf(row, "of");
            spell.drawnById = idOf(row, "drawnBy");
            spell.caster = textOf(row, "caster");
            spell.kind = kindFrom(textOf(row, "kind"));
            spell.wholeRaid = flagOf(row, "raid", false);
            spell.logged = flagOf(row, "logged", true);
            spell.inGuide = true;
            spells.push_back(std::move(spell));
        }
    }
    return bosses;
}

std::vector<std::string> hintFiles(const std::string& dataDir) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dataDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("boss_spell_hints_") && name.ends_with(".json")) files.push_back(dataDir + "/" + name);
    }
    std::sort(files.begin(), files.end(), std::greater<>());
    return files;
}

std::vector<BossSpell> listSpells(const std::vector<BossSpell>& guide, const std::vector<BossSpell>& seen) {
    std::vector<BossSpell> list;
    std::unordered_map<uint32_t, size_t> at;
    list.reserve(guide.size() + seen.size());
    for (const BossSpell& spell : guide) {
        if (at.emplace(spell.spellId, list.size()).second) list.push_back(spell);
    }
    for (const BossSpell& spell : seen) {
        if (spell.spellId == 0) continue;
        const auto [it, added] = at.emplace(spell.spellId, list.size());
        if (added) {
            list.push_back(spell);
            continue;
        }
        BossSpell& known = list[it->second];
        known.cast |= spell.cast;
        known.debuff |= spell.debuff;
        known.hit |= spell.hit;
        known.buff |= spell.buff;
        if (known.caster.empty()) known.caster = spell.caster;
    }
    return list;
}

}  // namespace boss_spells
