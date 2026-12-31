// Spell names follow the language setting: switching to German and back
// shows English names again, and a spell the German file lacks shows its
// English name rather than its id.

#include <catch2/catch_test_macros.hpp>

#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"

#include <filesystem>
#include <string>
#include <unordered_set>
#include <zlib.h>

namespace fs = std::filesystem;

namespace {

void writeGzip(const fs::path& path, const std::string& text) {
    gzFile file = gzopen(path.string().c_str(), "wb");
    REQUIRE(file != nullptr);
    REQUIRE(gzwrite(file, text.data(), static_cast<unsigned>(text.size())) == static_cast<int>(text.size()));
    gzclose(file);
}

struct NamesFolder {
    fs::path dir;

    explicit NamesFolder(bool withGerman) {
        dir = fs::temp_directory_path() / (withGerman ? "awowlab_spellnames_de" : "awowlab_spellnames_en");
        fs::remove_all(dir);
        fs::create_directories(dir);
        writeGzip(dir / "spell_names.csv.gz",
                  "spell_id,name\n"
                  "100,Sever\n"
                  "200,Fireball\n"
                  "300,\"Shadow Word: Pain\"\n");
        if (withGerman) {
            // No name for 300
            writeGzip(dir / "spell_names_de_DE.csv.gz",
                      "spell_id,name\n"
                      "100,Abtrennen\n"
                      "200,Feuerball\n");
        }
    }
    ~NamesFolder() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

std::string nameOf(uint32_t id) { return SpellNameDatabase::instance().getSpellName(id); }

}  // namespace

TEST_CASE("Spell names come back in English after German", "[spellnames]") {
    NamesFolder folder(true);
    auto& db = SpellNameDatabase::instance();
    db.setDataDirectory(folder.dir.string());
    db.setSpellNameLocale(Locale::en_US);
    db.loadSpellIds({100, 200, 300});
    REQUIRE(nameOf(100) == "Sever");

    db.setSpellNameLocale(Locale::de_DE);
    CHECK(nameOf(100) == "Abtrennen");
    CHECK(nameOf(200) == "Feuerball");
    // Missing from the German file: the English name, not "Spell 300"
    CHECK(nameOf(300) == "Shadow Word: Pain");

    db.setSpellNameLocale(Locale::en_US);
    CHECK(nameOf(100) == "Sever");
    CHECK(nameOf(200) == "Fireball");
    CHECK(nameOf(300) == "Shadow Word: Pain");
}

TEST_CASE("A language without a names file keeps the English names", "[spellnames]") {
    NamesFolder folder(false);
    auto& db = SpellNameDatabase::instance();
    db.setDataDirectory(folder.dir.string());
    db.setSpellNameLocale(Locale::en_US);
    db.loadSpellIds({100, 200});
    REQUIRE(nameOf(100) == "Sever");

    const uint32_t before = db.revision();
    db.setSpellNameLocale(Locale::de_DE);
    CHECK(nameOf(100) == "Sever");
    db.setSpellNameLocale(Locale::en_US);
    CHECK(nameOf(100) == "Sever");
    CHECK(nameOf(200) == "Fireball");
    CHECK(db.revision() == before);
}

TEST_CASE("The names file isn't read through again for a spell it hasn't got", "[spellnames]") {
    NamesFolder folder(false);
    auto& db = SpellNameDatabase::instance();
    db.setDataDirectory(folder.dir.string());
    db.setSpellNameLocale(Locale::en_US);
    db.clearCache();
    CHECK(db.loadSpellIds({100, 987654}) == 1);
    // Only reading it would find this one
    writeGzip(folder.dir / "spell_names.csv.gz", "spell_id,name\r\n987654,Late\r\n");
    CHECK(db.loadSpellIds({987654}) == 0);
    db.clearCache();
    CHECK(db.loadSpellIds({987654}) == 1);
    CHECK(nameOf(987654) == "Late");
}

TEST_CASE("A name with a comma loses its quotes, whatever the line ends", "[spellnames]") {
    NamesFolder folder(false);
    writeGzip(folder.dir / "spell_names.csv.gz",
              "spell_id,name\r\n"
              "100,\"Fire, Then Ice\"\r\n"
              "200,\"\"\"Plucky\"\" Dances\"\r\n"
              "300,Sever\r\n");
    auto& db = SpellNameDatabase::instance();
    db.setDataDirectory(folder.dir.string());
    db.setSpellNameLocale(Locale::en_US);
    db.clearCache();
    db.loadSpellIds({100, 200, 300});
    CHECK(nameOf(100) == "Fire, Then Ice");
    CHECK(nameOf(200) == "\"Plucky\" Dances");
    CHECK(nameOf(300) == "Sever");
}

TEST_CASE("Names made from the player's game show as soon as they are saved", "[spellnames]") {
    NamesFolder folder(false);
    const fs::path own = folder.dir / "own";
    fs::create_directories(own);
    auto& db = SpellNameDatabase::instance();
    db.setDataDirectory(folder.dir.string());
    db.setPlayerDirectory(own);
    db.setSpellNameLocale(Locale::en_US);
    db.clearCache();
    db.loadSpellIds({100, 300});
    db.setSpellNameLocale(Locale::de_DE);
    REQUIRE_FALSE(db.hasLocaleFile(Locale::de_DE));
    REQUIRE(nameOf(100) == "Sever");

    // The version heads the second column, as SpellNames.cpp writes it
    const fs::path file = db.playerFile(Locale::de_DE);
    CHECK(file == own / "spell_names_de_DE.csv.gz");
    writeGzip(file, "spell_id,12.2.0.1\n100,Abtrennen\n");
    db.localeFileChanged(Locale::de_DE);
    CHECK(nameOf(100) == "Abtrennen");
    CHECK(nameOf(300) == "Shadow Word: Pain");

    // After a patch, with the language already in use
    writeGzip(file, "spell_id,12.2.5.1\n100,Trennen\n");
    db.localeFileChanged(Locale::de_DE);
    CHECK(nameOf(100) == "Trennen");

    // It goes before a file that came with the app
    writeGzip(folder.dir / "spell_names_de_DE.csv.gz", "spell_id,name\n100,Alt\n");
    db.localeFileChanged(Locale::de_DE);
    CHECK(nameOf(100) == "Trennen");

    db.setPlayerDirectory({});
    db.setSpellNameLocale(Locale::en_US);
}
