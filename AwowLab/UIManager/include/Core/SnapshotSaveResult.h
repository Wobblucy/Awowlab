#pragma once

#include <cstddef>
#include <string>

// What saving a replay snapshot came to, for the strip that says where the
// file went
struct SnapshotSaveResult {
    enum class Outcome { Saved, Cancelled, Failed };
    Outcome outcome = Outcome::Cancelled;
    std::string path;          // the file written
    size_t bytes = 0;          // its size on disk
    std::string error;         // why it failed, in plain words
};
