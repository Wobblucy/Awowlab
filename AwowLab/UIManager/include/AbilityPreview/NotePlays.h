#pragma once
#include "AbilityPreview/EffectScene.h"
#include "AnnotationManager/include/AutoAnnotationTypes.h"
#include "AnnotationManager/include/TriggerEvaluators/TriggerEvaluatorCommon.h"
#include <cstdint>
#include <memory>
#include <vector>

// Works out what to play for the automatic map notes that ask for the real
// effect: which part of an ability, when, for how long and where. No Vulkan.
namespace ability_preview {

// One showing of an ability's effect in a pull
struct NotePlay {
    int32_t startMs = 0, endMs = 0;                // log time; startMs is the ability's 0
    std::shared_ptr<const Ability> ability;        // cut and stretched to fit the note
    MapStage stage;                                // its places' ms count from startMs

    // The same thing at the same time and place, so one that is playing can go on
    bool operator==(const NotePlay& other) const;
};

// Whether the pack has something to show for this note
bool canPlay(const PreviewPack& pack, const AutoAnnotationTrigger& note);

// Every showing in the pull, by start. `events` is the notes' own cache, so an
// effect is always where and when its shape would be.
std::vector<NotePlay> notePlays(const PreviewPack& pack, const std::vector<AutoAnnotationTrigger>& notes,
                                const std::vector<CachedAnnotationEvent>& events);

}  // namespace ability_preview
