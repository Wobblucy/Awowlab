#pragma once
#include "Planner/BossBook.h"

#include <string>

class SpellIconLoader;

namespace planner {

// What a cast is, at the mouse: its icon and name, a line about this one (may be empty) and what the ability does
void showCastTip(SpellIconLoader* icons, uint32_t spell, const std::string& title, const std::string& about, const BossBook::Words* words);

std::string castTimeText(double seconds);   // "1.5 s cast"

}  // namespace planner
