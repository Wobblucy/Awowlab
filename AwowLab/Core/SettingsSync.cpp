#include "SettingsSync.h"

#include "MobWeightSettings.h"
#include "PhaseSettings.h"
#include "UnifiedSettings.h"

namespace awow {

std::vector<std::string> takeSettingsFromOtherProgram() {
    auto& cache = SettingsCache::instance();
    std::vector<std::string> changed = cache.takeOutsideChanges();
    for (const std::string& name : changed) {
        if (name == "phaseSettingsJson") {
            PhaseSettings::instance().fromJson(cache.get().phaseSettingsJson);
        } else if (name == "mobWeightSettingsJson") {
            MobWeightSettings::instance().fromJson(cache.get().mobWeightSettingsJson);
        }
    }
    return changed;
}

}  // namespace awow
