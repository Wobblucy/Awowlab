#pragma once
#include "GameFiles/SpellNames.h"

// Reading spell names from the player's game takes a few seconds. The home page
// starts it, and it goes on when the player opens a fight meanwhile.
game_files::SpellNameSetup& gameSpellNames();

// Call once a frame. When the reading has just ended, shows the names in the
// language the app is in, or logs why there are none. `current` is whether it
// was for that language, which may have changed since.
game_files::SpellNameSetup::Outcome pollGameSpellNames(bool* current = nullptr);
