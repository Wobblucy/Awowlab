#pragma once
#include <array>
#include <cstdint>

// What each specialization does in a group, by the game's spec ids
namespace spec_jobs {

enum class Job : uint8_t { Tank, Healer, Damage };

struct Spec {
    uint16_t id;
    uint8_t wowClass;                // the game's number
    Job job;
    bool melee;
};

// Melee and ranged as the raid-note add-on tells them apart, evokers with the melee
inline constexpr std::array kSpecs = {
    Spec{71, 1, Job::Damage, true},    Spec{72, 1, Job::Damage, true},    Spec{73, 1, Job::Tank, true},
    Spec{65, 2, Job::Healer, true},    Spec{66, 2, Job::Tank, true},      Spec{70, 2, Job::Damage, true},
    Spec{253, 3, Job::Damage, false},  Spec{254, 3, Job::Damage, false},  Spec{255, 3, Job::Damage, true},
    Spec{259, 4, Job::Damage, true},   Spec{260, 4, Job::Damage, true},   Spec{261, 4, Job::Damage, true},
    Spec{256, 5, Job::Healer, false},  Spec{257, 5, Job::Healer, false},  Spec{258, 5, Job::Damage, false},
    Spec{250, 6, Job::Tank, true},     Spec{251, 6, Job::Damage, true},   Spec{252, 6, Job::Damage, true},
    Spec{262, 7, Job::Damage, false},  Spec{263, 7, Job::Damage, true},   Spec{264, 7, Job::Healer, false},
    Spec{62, 8, Job::Damage, false},   Spec{63, 8, Job::Damage, false},   Spec{64, 8, Job::Damage, false},
    Spec{265, 9, Job::Damage, false},  Spec{266, 9, Job::Damage, false},  Spec{267, 9, Job::Damage, false},
    Spec{268, 10, Job::Tank, true},    Spec{269, 10, Job::Damage, true},  Spec{270, 10, Job::Healer, true},
    Spec{102, 11, Job::Damage, false}, Spec{103, 11, Job::Damage, true},  Spec{104, 11, Job::Tank, true},
    Spec{105, 11, Job::Healer, false}, Spec{577, 12, Job::Damage, true},  Spec{581, 12, Job::Tank, true},
    Spec{1480, 12, Job::Damage, false}, Spec{1467, 13, Job::Damage, true}, Spec{1468, 13, Job::Healer, false},
    Spec{1473, 13, Job::Damage, true},
};

inline constexpr uint8_t kEvoker = 13;

constexpr const Spec* find(uint16_t id) {
    for (const Spec& spec : kSpecs) {
        if (spec.id == id) return &spec;
    }
    return nullptr;
}

}  // namespace spec_jobs
