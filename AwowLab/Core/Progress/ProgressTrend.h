#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// How a player does at one thing from pull to pull, and
// what can be said about it for certain. Everybody makes mistakes while a
// fight is new, so older pulls count for less and less, and a player is held
// to what the others did after as many pulls.
namespace progress {

constexpr int kFadePulls = 20;     // a pull this many pulls back counts half
constexpr int kLeastTries = 20;    // before anything is said about a change

// One pull in which it could have happened
struct Try {
    uint16_t pull = 0;         // index into ProgressReport::pulls
    float amount = 0.0f;       // a mistake: 1 when it happened, less for half a one. Too long: how many hits
    float of = 1.0f;           // a mistake: 1. Too long: minutes alive while it was about
    // What to expect of anyone alive as long, as far into the fight. A longer
    // pull has more chances for a mistake, and that isn't getting worse.
    float expected = 0.0f;
    float most = 0.0f;         // what is a lot in kills
};

// Several of them together
struct Stretch {
    int pulls = 0;
    float amount = 0.0f;
    float of = 0.0f;
    float expected = 0.0f;
    float most = 0.0f;

    float rate() const { return of > 0.0f ? amount / of : 0.0f; }          // a share of pulls, or hits a minute
    float ratio() const { return expected > 0.0f ? amount / expected : 0.0f; }
};

enum class Trend : uint8_t {
    TooFew,                    // not enough pulls to say
    Learning,                  // the same, and others have had enough: no judging them by that
    Same,
    Better,
    Worse,
};

struct Course {
    Stretch all;
    Stretch now;               // the same with older pulls fading
    Stretch latest;            // the last kFadePulls, as they are
    float others = 0.0f;       // the others after as many pulls, fading alike, as `now.rate()`
    float othersBefore = 0.0f; // the part of theirs that has faded
    // How likely it is to come out this much above the others and above
    // kills when nothing sets it apart
    double luck = 1.0;
    Trend trend = Trend::TooFew;
    double trendLuck = 1.0;    // the same for a change this clear
    bool trendAsked = false;   // whether it happened enough, over all pulls, to ask about a change

    struct Step {
        Stretch own;
        float others = 0.0f;
    };
    int stepPulls = 0;
    std::vector<Step> steps;   // for a chart, the first pulls first

    Stretch before() const;    // the part of `all` that has faded
    bool lately() const;       // whether the latest pulls, too, are above the others
    bool judged() const { return trend != Trend::Learning; }
};

enum class Measure : uint8_t {
    Happened,                  // yes or no in each pull, or something between
    Amount,                    // hits a minute; many hits can come from one moment
};

// For each player, by their tries in time order. Only `compared` players say
// what is normal; tanks stand elsewhere. `usual` is the share in kills.
std::vector<Course> coursesOf(const std::vector<std::vector<Try>>& tries, const std::vector<bool>& compared, Measure measure,
                              float usual = 0.0f);

// Of many chances of luck, up to which one can be believed when at most
// `wrong` of those believed may be luck after all (Benjamini and Hochberg)
double believable(std::vector<double> lucks, double wrong);

}  // namespace progress
