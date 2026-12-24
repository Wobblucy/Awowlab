#pragma once

#include <string>
#include <vector>

namespace awow {

// The app and the overlay are separate programs sharing one settings file.
// Takes what the other one saved since the last call and puts it into the
// parts that keep their own copy: phase rules and mob weights. Returns the
// names of the settings that changed, so the caller can refresh its own
// parts (the language, anything cached from a setting).
std::vector<std::string> takeSettingsFromOtherProgram();

}  // namespace awow
