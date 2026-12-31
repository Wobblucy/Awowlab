#pragma once

#include <string>

namespace awow {
namespace FileAssociation {

// Whether AwowLab already opens .awsnap and .awplan files for this user
bool isRegistered();

// Make it so, in HKEY_CURRENT_USER (no admin required)
// Returns true on success
bool registerAssociation();

// Undo that
// Returns true on success
bool unregisterAssociation();

// Get the current executable path
std::string getExecutablePath();

} // namespace FileAssociation
} // namespace awow
