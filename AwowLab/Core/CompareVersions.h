#pragma once

#include <sstream>
#include <string>
#include <tuple>

namespace awow {

// Compares "major.minor.patch" versions: below 0 when a is older than b, above
// 0 when it is newer. Parts that are missing count as 0.
inline int compareVersions(const std::string& a, const std::string& b) {
    const auto parse = [](const std::string& version) {
        int major = 0;
        int minor = 0;
        int patch = 0;
        char dot = 0;
        std::stringstream in(version);
        in >> major;
        if (in >> dot >> minor) in >> dot >> patch;
        return std::tuple(major, minor, patch);
    };
    const auto left = parse(a);
    const auto right = parse(b);
    if (left == right) return 0;
    return left < right ? -1 : 1;
}

}  // namespace awow
