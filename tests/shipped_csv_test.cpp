#include <catch2/catch_test_macros.hpp>
#include "LocalizationManager.h"
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// Guards the shipped en_US.csv itself: keys the app asks for must resolve to
// real text, not echo back as the key name.
TEST_CASE("shipped en_US.csv covers the keys the app asks for", "[localization][shipped]") {
    auto& mgr = LocalizationManager::instance();
    REQUIRE(std::filesystem::exists(LANG_DIR "/en_US.csv"));
    REQUIRE(mgr.loadTranslations(LANG_DIR));

    const char* keys[] = {
        "common.cancel",
        "common.casts",
        "common.damage",
        "mapnotes.menu.on_map",
        "mapnotes.menu.placed",
        "mapnotes.menu.automatic",
        "benchmark.window_mentor_end",
    };
    for (const char* k : keys) {
        INFO("key: " << k);
        std::string text = mgr.get(k);
        CHECK(text != k);        // echoing the key back means the row is missing
        CHECK_FALSE(text.empty());
    }

    // Neighbouring menu rows must be distinct text, not one repeated label
    std::string a = mgr.get("mapnotes.menu.on_map");
    std::string b = mgr.get("mapnotes.menu.placed");
    std::string c = mgr.get("mapnotes.menu.automatic");
    CHECK(a == "On the map");
    CHECK(b == "Placed notes");
    CHECK(c == "Automatic notes");

    // Values containing a comma survive the split-on-first-comma parser
    CHECK(std::string(mgr.get("benchmark.window_mentor_end"))
          == "Full pull - %s, capped by the reference");
}

namespace {

std::vector<std::string> shippedKeys() {
    std::vector<std::string> keys;
    std::ifstream file(LANG_DIR "/en_US.csv");
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#' || line.rfind("key,value", 0) == 0) continue;
        const size_t comma = line.find(',');
        if (comma != std::string::npos) keys.push_back(line.substr(0, comma));
    }
    return keys;
}

}  // namespace

// Every en_US row costs a translation in eight languages, so a row the code no
// longer names has to go. A key counts as used when the app source names it as
// a string literal, or names a literal prefix it is built from ("mapnotes.rule."
// + timing word).
TEST_CASE("shipped en_US.csv holds no keys the app never uses", "[localization][shipped]") {
    REQUIRE(std::filesystem::exists(APP_SOURCE_DIR));

    std::set<std::string> literals;
    std::vector<std::string> prefixes;
    const std::regex literal(R"re("([A-Za-z0-9_.]+)")re");
    const std::filesystem::path langDir = std::filesystem::path(LANG_DIR).lexically_normal();
    for (const auto& entry : std::filesystem::recursive_directory_iterator(APP_SOURCE_DIR)) {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension();
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl" && ext != ".json") continue;
        if (entry.path().lexically_normal().parent_path() == langDir) continue;
        std::ifstream file(entry.path(), std::ios::binary);
        std::stringstream text;
        text << file.rdbuf();
        const std::string source = text.str();
        for (std::sregex_iterator it(source.begin(), source.end(), literal), end; it != end; ++it) {
            const std::string word = (*it)[1].str();
            literals.insert(word);
            if (word.size() > 2 && (word.back() == '.' || word.back() == '_')) prefixes.push_back(word);
        }
    }

    std::vector<std::string> unused;
    for (const std::string& key : shippedKeys()) {
        if (literals.count(key)) continue;
        bool built = false;
        for (const std::string& prefix : prefixes) {
            if (key.rfind(prefix, 0) == 0) { built = true; break; }
        }
        if (!built) unused.push_back(key);
    }

    for (const std::string& key : unused) UNSCOPED_INFO("unused key: " << key);
    CHECK(unused.empty());
}

TEST_CASE("no text in en_US.csv has the key of another", "[localization][shipped]") {
    // The later line wins without a word, and the first one's place shows the wrong text
    std::ifstream file(LANG_DIR "/en_US.csv");
    REQUIRE(file);
    std::set<std::string> seen;
    for (std::string line; std::getline(file, line);) {
        const size_t comma = line.find(',');
        if (line.starts_with('#') || comma == std::string::npos) continue;
        INFO(line);
        CHECK(seen.insert(line.substr(0, comma)).second);
    }
    CHECK(seen.size() > 1000);
}
