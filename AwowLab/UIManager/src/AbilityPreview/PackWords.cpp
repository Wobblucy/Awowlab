#include "AbilityPreview/PreviewPack.h"
#include "GameFiles/ArtExtractor.h"

#include <cstring>
#include <memory>

namespace ability_preview {

bool PreviewPack::loadWords(const std::filesystem::path& recipeFile) {
    game_files::Recipe recipe;
    if (!recipe.load(recipeFile)) return false;
    const std::vector<uint8_t> words = recipe.wordsOnly();
    // Whole numbers are read where they lie, so on a boundary of four
    const auto room = std::make_shared<std::vector<uint32_t>>(words.size() / 4 + 1);
    std::memcpy(room->data(), words.data(), words.size());
    return load(std::shared_ptr<const uint8_t>(room, reinterpret_cast<const uint8_t*>(room->data())), words.size());
}

}  // namespace ability_preview
