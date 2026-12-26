#include <catch2/catch_test_macros.hpp>
#include "GameFiles/ArtExtractor.h"
#include "GameFiles/ArtSetup.h"
#include "GameFiles/CascStorage.h"
#include "GameFiles/SpellNames.h"
#include "Core/Utils/OldCodePage.h"
#include <zlib.h>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <iterator>
#include <map>
#include <random>
#include <thread>

using namespace game_files;

namespace {

std::string setting(const char* name) {
    char* value = nullptr;
    size_t size = 0;
    _dupenv_s(&value, &size, name);
    std::string s = value ? value : "";
    std::free(value);
    return s;
}

std::vector<uint8_t> bytesOf(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(f.tellg()));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

struct Bytes {
    std::vector<uint8_t> data;
    template <typename T>
    Bytes& put(T v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        data.insert(data.end(), p, p + sizeof(T));
        return *this;
    }
    Bytes& text(const std::string& s) {
        put(static_cast<uint16_t>(s.size()));
        data.insert(data.end(), s.begin(), s.end());
        return *this;
    }
};

// One made model, one the game would have to supply and one in a creature's skin
std::vector<uint8_t> smallRecipe() {
    Bytes b;
    b.data = {'A', 'W', 'R', 'C'};
    b.put(3u).put(6u).put(3547u).put(0u).text("12.2.0.1").text("Boss").put(2u).put(uint16_t(7));
    b.put(3u);
    b.put(0x20000001u).put(uint8_t(2)).put(1u).put(uint8_t(9)).put(0u).put(0u).put(uint16_t(0));
    b.put(5u).put(uint8_t(0)).put(5u).put(uint16_t(1)).put(uint16_t(0));
    b.put(6u).put(uint8_t(3)).put(5u).put(1u).put(2u).put(0u).put(0u).put(uint16_t(1)).put(uint16_t(0));
    b.put(1u).put(5u);
    for (int i = 0; i < 16; ++i) b.put(uint8_t(0));
    b.put(uint8_t(1)).put(128u).put(1000u);
    for (int i = 0; i < 16; ++i) b.put(uint8_t(0));
    return b.data;
}

}  // namespace

TEST_CASE("md5 matches the known value", "[gamefiles]") {
    const uint8_t abc[] = {'a', 'b', 'c'};
    REQUIRE(toHex(md5(abc)) == "900150983cd24fb0d6963f7d28e17f72");
}

TEST_CASE("a folder without the game has no products and doesn't open", "[gamefiles]") {
    const auto empty = std::filesystem::temp_directory_path() / "awowlab_no_game_here";
    REQUIRE(installedProducts(empty).empty());
    CascStorage storage;
    const uint32_t wanted[] = {1};
    REQUIRE_FALSE(storage.open(empty, {"wow", "1.0.0.1", "00112233445566778899aabbccddeeff"}, wanted));
    REQUIRE_FALSE(storage.error().empty());
    std::vector<uint8_t> out;
    REQUIRE(storage.read(1, out) == ReadResult::NotInGame);
}

// AWOWLAB_WOW_INSTALL is a game folder, AWOWLAB_WOW_FILES a folder of <fileDataID>.bin
// that another tool read from the same build
TEST_CASE("files from a real install match what another reader got", "[gamefiles][install]") {
    const std::string install = setting("AWOWLAB_WOW_INSTALL"), folder = setting("AWOWLAB_WOW_FILES");
    if (install.empty() || folder.empty()) SKIP("AWOWLAB_WOW_INSTALL and AWOWLAB_WOW_FILES are not set");

    std::vector<uint32_t> ids;
    for (const auto& e : std::filesystem::directory_iterator(folder)) {
        if (e.path().extension() == ".bin") ids.push_back(static_cast<uint32_t>(std::stoul(e.path().stem().string())));
    }
    ids.push_back(0xFFFFFFF0);
    const auto products = installedProducts(install);
    REQUIRE_FALSE(products.empty());
    for (const Product& p : products) WARN(p.name << " " << p.version);

    const auto start = std::chrono::steady_clock::now();
    const auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    CascStorage storage;
    const bool opened = storage.open(install, products.front(), ids);
    INFO(storage.error());
    REQUIRE(opened);
    WARN("opened in " << seconds() << " s");

    int same = 0, different = 0, results[5] = {};
    std::vector<uint8_t> got;
    for (const uint32_t id : ids) {
        const ReadResult r = storage.read(id, got);
        ++results[static_cast<int>(r)];
        if (r != ReadResult::Ok) { if (results[static_cast<int>(r)] < 6) WARN("file " << id << " result " << static_cast<int>(r)); continue; }
        ++(bytesOf(std::filesystem::path(folder) / (std::to_string(id) + ".bin")) == got ? same : different);
    }
    WARN(same << " the same, " << different << " different, " << results[1] << " not in game, " << results[2]
              << " not installed, " << results[3] << " encrypted, " << results[4] << " damaged, in " << seconds() << " s");
    REQUIRE(different == 0);
    REQUIRE(results[4] == 0);
    REQUIRE(same > 0);
}

TEST_CASE("a recipe says which model file each of its creatures is", "[gamefiles][recipe]") {
    Bytes b;
    b.data = {'A', 'W', 'R', 'C'};
    b.put(3u).put(6u).put(3547u).put(0u).text("12.2.0.1").text("Boss").put(0u);
    b.put(2u);
    b.put(5u).put(uint8_t(0)).put(5u).put(uint16_t(0));                                          // an effect
    b.put(0x40000009u).put(uint8_t(1)).put(777u).put(1u).put(2u).put(0u).put(0u)                 // a creature
        .put(uint16_t(2)).put(uint16_t(0)).put(uint16_t(5));                                     // and how it moves
    b.put(0u).put(uint8_t(1)).put(128u).put(1000u);
    for (int i = 0; i < 16; ++i) b.put(uint8_t(0));
    Recipe r;
    REQUIRE(r.load(b.data));
    REQUIRE(r.creatures() == std::vector<std::pair<uint32_t, uint32_t>>{{0x40000009u, 777u}});
    REQUIRE_FALSE(Recipe{}.load(std::filesystem::path("no such recipe.awrc")));
}

TEST_CASE("a recipe reads back, and a cut short one is refused", "[gamefiles][recipe]") {
    const auto bytes = smallRecipe();
    Recipe r;
    REQUIRE(r.load(bytes));
    REQUIRE(r.encounterId() == 3547);
    REQUIRE(r.name() == "Boss");
    REQUIRE(r.build() == "12.2.0.1");
    REQUIRE(r.files() == std::vector<uint32_t>{5});
    REQUIRE(r.qualities().size() == 1);
    REQUIRE(r.qualities()[0].largestTexture == 128);
    REQUIRE(r.qualities()[0].packBytes == 1000);
    for (size_t n = 0; n < bytes.size(); ++n) REQUIRE_FALSE(Recipe{}.load(std::span(bytes).first(n)));
}

TEST_CASE("every recipe that ships can be read", "[gamefiles][recipe]") {
    int recipes = 0;
    for (const auto& e : std::filesystem::directory_iterator(AWOWLAB_SHIPPED_RECIPES)) {
        if (e.path().extension() != ".awrc") continue;
        INFO(e.path().string());
        Recipe r;
        REQUIRE(r.load(bytesOf(e.path())));
        REQUIRE(e.path().stem() == std::to_string(r.encounterId()));
        ++recipes;
    }
    REQUIRE(recipes > 0);
}

TEST_CASE("files the game doesn't have are counted and left out", "[gamefiles][recipe]") {
    Recipe r;
    REQUIRE(r.load(smallRecipe()));
    std::atomic<bool> stop{false};
    const Extraction e = Extraction::run(r, r.qualities()[0], CascStorage{}, stop);
    REQUIRE(e.files[static_cast<size_t>(ReadResult::NotInGame)] == 1);
    REQUIRE_FALSE(e.pack.empty());
    REQUIRE(e.pack[12] == 0);          // abilities
    REQUIRE(e.pack[16] == 1);          // the model that needs nothing from the game
    REQUIRE_FALSE(e.shouldBeExact());

    stop = true;
    REQUIRE(Extraction::run(r, r.qualities()[0], CascStorage{}, stop).pack.empty());
}

TEST_CASE("junk doesn't convert", "[gamefiles][recipe]") {
    const std::vector<uint8_t> junk(400, 0x41);
    ConvertedTexture t;
    REQUIRE_FALSE(convertTexture(junk, 128, t));
    ConvertedModel m;
    REQUIRE_FALSE(convertModel({5, {0}}, [&](uint32_t, std::vector<uint8_t>& out) { out = junk; return true; }, m));
    REQUIRE_FALSE(convertModel({5, {0}}, [](uint32_t, std::vector<uint8_t>&) { return false; }, m));
}

// AWOWLAB_RECIPES is a folder of <encounter>.awrc made from the installed build
TEST_CASE("recipes make exactly the packs they were made with", "[gamefiles][install]") {
    const std::string install = setting("AWOWLAB_WOW_INSTALL"), folder = setting("AWOWLAB_RECIPES");
    if (install.empty() || folder.empty()) SKIP("AWOWLAB_WOW_INSTALL and AWOWLAB_RECIPES are not set");
    const auto products = installedProducts(install);
    REQUIRE_FALSE(products.empty());
    int recipes = 0;
    for (const auto& e : std::filesystem::directory_iterator(folder)) {
        if (e.path().extension() != ".awrc") continue;
        Recipe r;
        REQUIRE(r.load(bytesOf(e.path())));
        CascStorage storage;
        REQUIRE(storage.open(install, products.front(), r.files()));
        const std::atomic<bool> stop{false};
        for (const Recipe::Quality& q : r.qualities()) {
            const Extraction made = Extraction::run(r, q, storage, stop);
            INFO(r.name() << " at " << q.largestTexture);
            REQUIRE(made.failed == 0);
            if (made.shouldBeExact()) REQUIRE(made.exact);
        }
        ++recipes;
    }
    REQUIRE(recipes > 0);
}

namespace {

// A folder that looks installed, as far as its list of versions goes
struct FakeInstall {
    std::filesystem::path root = std::filesystem::temp_directory_path() / ("awowlab_install_" + std::to_string(std::random_device{}()));
    FakeInstall() {
        std::filesystem::create_directories(root / "_retail_" / "Logs");
        std::ofstream(root / ".build.info") << "Build Key!HEX:16|Version!STRING:0|Product!STRING:0\n"
                                               "00112233445566778899aabbccddeeff|12.1.0.9|wow\n"
                                               "00112233445566778899aabbccddeef0|12.10.0.1|wowt\n"
                                               "00112233445566778899aabbccddeef1|12.2.0.71601|wowxptr\n";
    }
    ~FakeInstall() { std::error_code e; std::filesystem::remove_all(root, e); }
};

ArtSetup::Report finished(ArtSetup& setup) {
    while (setup.running()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return setup.report();
}

}  // namespace

TEST_CASE("any folder inside the game leads to its install", "[gamefiles][setup]") {
    const FakeInstall game;
    REQUIRE(installAround(game.root) == game.root);
    REQUIRE(installAround(game.root / "_retail_" / "Logs") == game.root);
    REQUIRE(installAround(game.root.parent_path()).empty());
    REQUIRE(installAround({}).empty());
}

TEST_CASE("the version offered first is the recipes' own, or the newest", "[gamefiles][setup]") {
    const FakeInstall game;
    const auto products = installedProducts(game.root);
    REQUIRE(products.size() == 3);
    REQUIRE(products[bestProduct(products, "12.2.0.71601")].name == "wowxptr");
    REQUIRE(products[bestProduct(products, "12.3.0.1")].name == "wowt");   // 12.10 is newer than 12.2
    REQUIRE(bestProduct({}, "12.2.0.71601") == -1);
}

TEST_CASE("setting up from a broken install says so and leaves nothing behind", "[gamefiles][setup]") {
    const FakeInstall game;
    const auto recipes = game.root / "recipes", packs = game.root / "packs";
    std::filesystem::create_directories(recipes);
    const std::vector<uint8_t> recipe = smallRecipe();
    std::ofstream(recipes / "3547.awrc", std::ios::binary).write(reinterpret_cast<const char*>(recipe.data()), static_cast<std::streamsize>(recipe.size()));
    std::ofstream(recipes / "junk.awrc") << "junk";

    ArtSetup setup;
    setup.loadRecipes(recipes);
    REQUIRE(setup.recipes().size() == 1);
    REQUIRE(setup.packBytes(0) == 1000);
    REQUIRE(setup.packBytes(9) == 1000);                   // past the last quality is the last
    setup.start(game.root, installedProducts(game.root).front(), 0, packs);
    const ArtSetup::Report report = finished(setup);
    REQUIRE(report.problem == ArtSetup::Problem::Unreadable);
    REQUIRE_FALSE(report.why.empty());
    REQUIRE(report.made == 0);
    REQUIRE(std::filesystem::is_empty(packs));
}

// Needs AWOWLAB_WOW_INSTALL and AWOWLAB_RECIPES, as above. AWOWLAB_PRODUCT picks a version by name.
TEST_CASE("setting up from a real install makes every pack", "[gamefiles][install][setup]") {
    const std::string install = setting("AWOWLAB_WOW_INSTALL"), folder = setting("AWOWLAB_RECIPES");
    if (install.empty() || folder.empty()) SKIP("AWOWLAB_WOW_INSTALL and AWOWLAB_RECIPES are not set");
    const auto packs = std::filesystem::temp_directory_path() / ("awowlab_packs_" + std::to_string(std::random_device{}()));
    ArtSetup setup;
    setup.loadRecipes(folder);
    REQUIRE_FALSE(setup.recipes().empty());
    const auto products = installedProducts(install);
    int product = bestProduct(products, setup.recipes()[0].build());
    const std::string named = setting("AWOWLAB_PRODUCT");
    for (int i = 0; i < static_cast<int>(products.size()); ++i) if (products[i].name == named) product = i;
    REQUIRE(product >= 0);

    // Stopped at once: nothing half done
    setup.start(install, products[product], 0, packs);
    setup.stop();
    REQUIRE(finished(setup).stopped);
    for (const auto& e : std::filesystem::directory_iterator(packs)) REQUIRE(e.path().extension() == ".awap");

    const auto start = std::chrono::steady_clock::now();
    setup.start(install, products[product], 0, packs);
    const ArtSetup::Report report = finished(setup);
    INFO(report.why);
    WARN(products[product].version << ": " << report.made << " made, " << report.notInGame << " not in the game, " << report.wrong
         << " wrong, files " << report.files[0] << " ok " << report.files[1] << " not in game " << report.files[2] << " not installed "
         << report.files[3] << " encrypted " << report.files[4] << " damaged, in "
         << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s");
    REQUIRE(report.problem == ArtSetup::Problem::None);
    REQUIRE(report.wrong == 0);
    if (products[product].version == setup.recipes()[0].build()) REQUIRE(report.made == setup.recipes().size());
    std::error_code e;
    std::filesystem::remove_all(packs, e);
}

// --- Spell names -------------------------------------------------------------

namespace {

struct TableSection {
    uint64_t key = 0;
    std::vector<std::pair<uint32_t, std::string>> rows;
    std::vector<std::pair<uint32_t, uint32_t>> copies;
};

// The game's Spell table: four texts a row, of which only the name is filled in
std::vector<uint8_t> spellTable(const std::vector<TableSection>& sections, uint32_t layout = 0xAF96561F) {
    uint32_t rows = 0;
    for (const auto& s : sections) rows += static_cast<uint32_t>(s.rows.size());
    Bytes head;
    head.data = {'W', 'D', 'C', '5'};
    head.put(5u);
    head.data.resize(8 + 128);
    head.put(rows).put(4u).put(16u).put(0u).put(0u).put(layout).put(0u).put(0u).put(1u);
    head.put(uint16_t(4)).put(uint16_t(0)).put(4u).put(0u).put(0u).put(96u).put(0u).put(0u);
    head.put(static_cast<uint32_t>(sections.size()));

    Bytes body, table;
    const size_t start = head.data.size() + sections.size() * 40 + 16 + 96;
    size_t row = 0, stringsBefore = 0;
    for (const auto& s : sections) {
        std::string strings(1, '\0');
        Bytes places;
        for (const auto& [id, name] : s.rows) {
            const size_t text = rows * 16 + stringsBefore + strings.size();
            places.put(static_cast<uint32_t>(text - row * 16)).put(0u).put(0u).put(0u);
            strings += name + '\0';
            ++row;
        }
        table.put(s.key).put(static_cast<uint32_t>(start + body.data.size())).put(static_cast<uint32_t>(s.rows.size()));
        table.put(static_cast<uint32_t>(strings.size())).put(0u).put(static_cast<uint32_t>(s.rows.size() * 4));
        table.put(0u).put(0u).put(static_cast<uint32_t>(s.copies.size()));
        const size_t from = body.data.size();
        body.data.insert(body.data.end(), places.data.begin(), places.data.end());
        body.data.insert(body.data.end(), strings.begin(), strings.end());
        for (const auto& [id, name] : s.rows) body.put(id);
        for (const auto& [id, of] : s.copies) body.put(id).put(of);
        // What a file with a missing key comes out as
        if (s.key) std::fill(body.data.begin() + static_cast<std::ptrdiff_t>(from), body.data.end(), uint8_t(0));
        stringsBefore += strings.size();
    }
    head.data.insert(head.data.end(), table.data.begin(), table.data.end());
    for (uint16_t i = 0; i < 4; ++i) head.put(uint16_t(0)).put(uint16_t(i * 4));
    for (uint16_t i = 0; i < 4; ++i) head.put(uint16_t(i * 32)).put(uint16_t(32)).put(0u).put(0u).put(0u).put(0u).put(0u);
    head.data.insert(head.data.end(), body.data.begin(), body.data.end());
    return head.data;
}

}  // namespace

TEST_CASE("spell names come out of the game's table", "[gamefiles][names]") {
    const std::vector<TableSection> sections = {
        {0, {{17, "Power Word: Shield"}, {53, "Meucheln"}}, {{99, 53}, {100, 7}}},
        {123, {{200, "Not released"}}, {}},
        {0, {{12, "\xED\x99\x94\xEC\x97\xBC"}}, {{300, 12}}}};
    std::vector<SpellName> names;
    std::string why;
    REQUIRE(parseSpellNames(spellTable(sections), names, why));
    std::vector<std::pair<uint32_t, std::string>> got;
    for (const auto& n : names) got.emplace_back(n.id, n.name);
    CHECK(got == std::vector<std::pair<uint32_t, std::string>>{{12, "\xED\x99\x94\xEC\x97\xBC"},
                                                               {17, "Power Word: Shield"},
                                                               {53, "Meucheln"},
                                                               {99, "Meucheln"},
                                                               {300, "\xED\x99\x94\xEC\x97\xBC"}});

    // A column may have moved: nothing rather than the wrong text
    CHECK_FALSE(parseSpellNames(spellTable(sections, 0x782EE721), names, why));
    CHECK(names.empty());
    CHECK(why.find("layout") != std::string::npos);
}

TEST_CASE("a damaged spell table gives no names and does no harm", "[gamefiles][names]") {
    const auto whole = spellTable({{0, {{1, "One"}, {2, "Two"}}, {{3, 1}}}, {9, {{4, "Four"}}, {}}});
    std::vector<SpellName> names;
    std::string why;
    for (size_t size = 0; size < whole.size(); ++size) {
        parseSpellNames(std::span(whole).first(size), names, why);
    }
    std::mt19937 random(7);
    for (int i = 0; i < 20000; ++i) {
        auto bad = whole;
        for (int n = 0; n < 3; ++n) bad[random() % bad.size()] = static_cast<uint8_t>(random());
        parseSpellNames(bad, names, why);
    }
    SUCCEED();
}

TEST_CASE("the player's game is asked for the right language", "[gamefiles][names]") {
    Product live{"wow", "12.2.0.1", "a", {"deDE", "esES"}}, ptr{"wowt", "12.2.5.1", "b", {"deDE", "koKR", "ptBR"}};
    CHECK(gameLanguageFor(live, "de_DE") == "deDE");
    CHECK(gameLanguageFor(live, "es_MX") == "esES");   // the closest there is
    CHECK(gameLanguageFor(live, "ko_KR").empty());
    CHECK(gameLanguageFor(ptr, "pt_BR") == "ptBR");
    CHECK(gameLanguageFor(live, "").empty());
    CHECK(productWithLanguage({ptr, live}, "de_DE") == 1);   // the live game, though older
    CHECK(productWithLanguage({live, ptr}, "ko_KR") == 1);
    CHECK(productWithLanguage({live, ptr}, "fr_FR") == -1);
    CHECK(languageFlag("koKR") == 0x4);
    CHECK(languageFlag("xxXX") == 0);
}

TEST_CASE("names are read again after a patch, and kept when that fails", "[gamefiles][names]") {
    const auto root = std::filesystem::temp_directory_path() / "awowlab_names_setup";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    // Says it has German, but holds no game files
    std::ofstream(root / ".build.info")
        << "Build Key!HEX:16|Tags!STRING:0|Version!STRING:0|Product!STRING:0\n"
           "00112233445566778899aabbccddeeff|Windows x86_64 EU? deDE speech?:Windows x86_64 EU? deDE text?|12.2.0.9|wow\n";
    const auto file = root / "names" / "spell_names_de_DE.csv.gz";
    const auto saveAs = [&](const char* version) {
        std::filesystem::create_directories(file.parent_path());
        gzFile out = gzopen_w(file.c_str(), "wb");
        gzputs(out, (std::string("spell_id,") + version + "\n17,Schild\n").c_str());
        gzclose(out);
    };
    const auto wait = [](SpellNameSetup& setup, std::string& locale) {
        for (;;) {
            if (const auto outcome = setup.poll(locale); outcome != SpellNameSetup::Outcome::None) return outcome;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    CHECK(installedProducts(root).at(0).languages == std::vector<std::string>{"deDE"});

    std::string locale;
    SpellNameSetup setup;
    setup.look({}, "de_DE", file);
    CHECK(setup.missing() == SpellNameSetup::Missing::Game);
    setup.look(root, "ko_KR", root / "names" / "spell_names_ko_KR.csv.gz");
    CHECK_FALSE(setup.available());
    CHECK(setup.missing() == SpellNameSetup::Missing::Language);
    setup.look(root, "de_DE", file);
    CHECK(setup.available());
    CHECK(setup.missing() == SpellNameSetup::Missing::Nothing);
    CHECK_FALSE(setup.running());   // nothing until the player asks
    setup.start();
    CHECK(wait(setup, locale) == SpellNameSetup::Outcome::Failed);
    CHECK(locale == "de_DE");
    CHECK_FALSE(setup.error().empty());
    CHECK_FALSE(std::filesystem::exists(file));

    saveAs("12.2.0.9");
    CHECK(spellNamesVersion(file) == "12.2.0.9");
    setup.look(root, "de_DE", file);
    CHECK_FALSE(setup.running());   // up to date
    saveAs("12.1.7.1");
    setup.look(root, "de_DE", file);
    CHECK(setup.running());         // from before the patch
    CHECK(wait(setup, locale) == SpellNameSetup::Outcome::Failed);
    CHECK(spellNamesVersion(file) == "12.1.7.1");
    setup.look({}, {}, {});
    CHECK_FALSE(setup.available());
    std::filesystem::remove_all(root, error);
}

TEST_CASE("the game folder the player chose comes first", "[gamefiles]") {
    if (!setting("AWOWLAB_WOW_INSTALL").empty()) SKIP("AWOWLAB_WOW_INSTALL names the folder instead");
    const auto root = std::filesystem::temp_directory_path() / u8"awowlab_chosen_J\u00F6rg";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "_retail_");
    const auto found = likelyInstall();
    CHECK(likelyInstall(root / "_retail_") == found);   // not the game, so as if none was chosen
    std::ofstream(root / ".build.info") << "Product!STRING:0\nwow\n";
    CHECK(likelyInstall(root / "_retail_") == root);
    std::filesystem::remove_all(root, error);
}

TEST_CASE("paths saved by older versions become UTF-8", "[gamefiles][codepage]") {
    CHECK(awow::oldcodepage::toUtf8("") == "");
    CHECK(awow::oldcodepage::toUtf8("C:\\Logs") == "C:\\Logs");
    CHECK(awow::oldcodepage::toUtf8("J\xC3\xB6rg") == "J\xC3\xB6rg");
    if (awow::oldcodepage::read("\xF6") == L"\u00F6") CHECK(awow::oldcodepage::toUtf8("J\xF6rg") == "J\xC3\xB6rg");
}

// AWOWLAB_WOW_INSTALL is the World of Warcraft folder and AWOWLAB_SPELL_NAMES
// the names another reader got from the same version, in English or else in
// AWOWLAB_SPELL_NAMES_LOCALE
TEST_CASE("spell names from a real install match another reader's", "[gamefiles][names][install]") {
    const std::string install = setting("AWOWLAB_WOW_INSTALL"), other = setting("AWOWLAB_SPELL_NAMES");
    if (install.empty() || other.empty()) SKIP("AWOWLAB_WOW_INSTALL and AWOWLAB_SPELL_NAMES are not set");
    const std::string language = setting("AWOWLAB_SPELL_NAMES_LOCALE"), locale = language.empty() ? "en_US" : language;
    const auto products = installedProducts(install);
    const int index = productWithLanguage(products, locale);
    REQUIRE(index >= 0);
    const auto file = std::filesystem::temp_directory_path() / "awowlab_names" / ("spell_names_" + locale + ".csv.gz");
    const auto start = std::chrono::steady_clock::now();
    std::string why;
    const bool saved = saveSpellNames(install, products[static_cast<size_t>(index)], locale, file, why);
    INFO(why);
    REQUIRE(saved);
    WARN("saved in " << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << " s");
    CHECK(spellNamesVersion(file) == products[static_cast<size_t>(index)].version);

    const auto rows = [](const std::filesystem::path& path) {
        std::map<std::string, std::string> out;
        gzFile in = gzopen_w(path.c_str(), "rb");
        REQUIRE(in);
        char line[4096];
        while (gzgets(in, line, sizeof(line))) {
            std::string text = line;
            // The other reader cuts spaces at the end of a name
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
            const size_t comma = text.find(',');
            if (comma != std::string::npos) out[text.substr(0, comma)] = text.substr(comma + 1);
        }
        gzclose(in);
        out.erase("spell_id");
        return out;
    };
    const auto mine = rows(file), theirs = rows(other);
    int different = 0, missing = 0, extra = 0;
    for (const auto& [id, name] : theirs) {
        const auto it = mine.find(id);
        if (it == mine.end()) { if (++missing <= 5) WARN("missing " << id << " " << name); }
        else if (it->second != name) { if (++different <= 5) WARN(id << " is " << it->second << ", not " << name); }
    }
    for (const auto& [id, name] : mine) {
        if (!theirs.contains(id) && ++extra <= 5) WARN("extra " << id << " " << name);
    }
    WARN(mine.size() << " names, " << different << " different, " << missing << " missing, " << extra << " extra");
    CHECK(different == 0);
    CHECK(extra == 0);
    CHECK(missing < 500);   // those it had a key for

    // A language that isn't installed says so instead of handing over English
    Product korean = products[static_cast<size_t>(index)];
    if (std::ranges::find(korean.languages, "koKR") == korean.languages.end()) {
        korean.languages.push_back("koKR");
        CHECK_FALSE(saveSpellNames(install, korean, "ko_KR", file.parent_path() / "ko.csv.gz", why));
        WARN("asked for Korean: " << why);
        CHECK_FALSE(std::filesystem::exists(file.parent_path() / "ko.csv.gz"));
    }
    std::error_code error;
    std::filesystem::remove_all(file.parent_path(), error);
}
