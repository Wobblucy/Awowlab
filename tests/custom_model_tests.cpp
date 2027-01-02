// Models people download and put in custom_models: whatever is in the file, it
// must not read outside its own lists or look outside its own folder.
#include <catch2/catch_test_macros.hpp>

#include "Geometry/CustomModelLoader.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

struct ModelFolder {
    fs::path dir = fs::temp_directory_path() / "awowlab_models_test";
    ModelFolder() {
        fs::remove_all(dir);
        fs::create_directories(dir / "mine" / "textures");
    }
    ~ModelFolder() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream(dir / name, std::ios::binary) << text;
        return (dir / name).string();
    }
};

const std::string kPoints = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvn 0 1 0\nvt 0 0\n";

}  // namespace

TEST_CASE("A model whose faces use points that aren't there is refused", "[models]") {
    const ModelFolder folder;
    CustomModelLoader loader;
    CHECK(loader.loadModel(folder.write("good.obj", kPoints + "f 1/1/1 2/1/1 3/1/1\n")));
    for (const char* face : {"f 1 2 99999999\n", "f 1//1 2//1 3//99999999\n", "f 1/1 2/1 3/99999999\n", "f 1 2 4\n"}) {
        INFO(face);
        const size_t before = loader.getErrors().size();
        CHECK_FALSE(loader.loadModel(folder.write("bad.obj", kPoints + face)));
        CHECK(loader.getErrors().size() == before + 1);
    }
}

TEST_CASE("A model's texture is only looked for beside the model", "[models]") {
    const ModelFolder folder;
    folder.write("outside.png", "x");
    folder.write("mine/textures/skin.png", "x");
    const std::string model = folder.write("mine/it.obj", "mtllib it.mtl\n" + kPoints + "usemtl skin\nf 1/1 2/1 3/1\n");
    const auto textureOf = [&](const std::string& name) {
        folder.write("mine/it.mtl", "newmtl skin\nmap_Kd " + name + "\n");
        const auto loaded = CustomModelLoader().loadModel(model);
        REQUIRE(loaded);
        return loaded->diffuseTexturePath;
    };
    CHECK(fs::path(textureOf("textures/skin.png")).filename() == "skin.png");
    CHECK(textureOf("../outside.png").empty());
    CHECK(textureOf("textures/../../outside.png").empty());
    CHECK(textureOf((folder.dir / "outside.png").string()).empty());
    CHECK(textureOf("\\\\localhost\\share\\a.png").empty());
    CHECK(textureOf("//localhost/share/a.png").empty());
}
