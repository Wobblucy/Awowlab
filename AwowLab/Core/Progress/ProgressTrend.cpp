#include "Core/Progress/ProgressTrend.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace progress {

namespace {

constexpr size_t kMostSteps = 12;
constexpr size_t kLeastOthers = 5;        // tries of someone else, to compare with
constexpr float kClearlyLess = 0.7f;      // of what it was
constexpr float kClearlyMore = 1.25f;     // times the others', to be worth a warning
constexpr float kLeastTimes = 5.0f;       // before asking whether something changed
constexpr int kNotRare = 20;              // this many times are close enough to a normal curve
constexpr int kLevels = 100;              // how finely weights are told apart when counting outcomes

using Tries = std::span<const Try>;

// By how many tries came after it
float weight(size_t since) { return std::exp2(-static_cast<float>(since) / static_cast<float>(kFadePulls)); }

Stretch sum(Tries tries, bool fading = false) {
    Stretch out;
    for (size_t i = 0; i < tries.size(); ++i) {
        const float w = fading ? weight(tries.size() - 1 - i) : 1.0f;
        ++out.pulls;
        out.amount += w * tries[i].amount;
        out.of += w * tries[i].of;
        out.expected += w * tries[i].expected;
        out.most += w * tries[i].most;
    }
    return out;
}

// How many times what was expected the others had. Mistakes are too rare for
// a middle player to say anything, so those are put together, without the
// worst tenth: one careless player shouldn't make the next look normal.
// `spare` hits more are for how little a few pulls say.
float othersRatio(std::vector<Stretch> others, Measure measure, float spare = 0.0f) {
    if (measure == Measure::Happened) {
        std::ranges::sort(others, {}, &Stretch::ratio);
        if (others.size() >= 5) others.resize(others.size() - (others.size() + 9) / 10);
        Stretch all;
        for (const Stretch& s : others) {
            all.amount += s.amount;
            all.expected += s.expected;
        }
        all.amount += spare;
        return all.ratio();
    }
    std::vector<float> ratios;
    for (const Stretch& s : others) {
        if (s.expected > 0.0f) ratios.push_back(s.ratio());
    }
    if (ratios.empty()) return 0.0f;
    const auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
    std::nth_element(ratios.begin(), middle, ratios.end());
    return *middle;
}

float asRate(const Stretch& own, float ratio) { return own.of > 0.0f ? ratio * own.expected / own.of : 0.0f; }

double above(double z) { return 0.5 * std::erfc(z / std::sqrt(2.0)); }

// The chance of `k` or more, which need not be whole, when `mean` are
// expected: the regularised lower incomplete gamma function
double thisMany(double k, double mean) {
    if (k <= 0.0) return 1.0;
    if (mean <= 0.0) return 0.0;
    const double front = std::exp(k * std::log(mean) - mean - std::lgamma(k));
    if (mean < k + 1.0) {
        double term = 1.0 / k, total = term;
        for (int n = 1; n < 500 && term > total * 1e-12; ++n) {
            term *= mean / (k + n);
            total += term;
        }
        return (std::min)(1.0, front * total);
    }
    double b = mean + 1.0 - k, c = 1e300, d = 1.0 / b, h = d;
    for (int n = 1; n < 500; ++n) {
        const double a = -n * (n - k);
        b += 2.0;
        d = 1.0 / (a * d + b);
        c = b + a / c;
        h *= d * c;
        if (std::abs(d * c - 1.0) < 1e-12) break;
    }
    return std::clamp(1.0 - front * h, 0.0, 1.0);
}

// How likely this much or more is by luck. `expect` gives a try's normal amount.
template <typename Expect>
double luckOf(Tries tries, Measure measure, Expect expect) {
    double got = 0.0, normal = 0.0, spread = 0.0, weights = 0.0, squares = 0.0;
    for (size_t i = 0; i < tries.size(); ++i) {
        const double w = weight(tries.size() - 1 - i), e = expect(tries[i]), off = tries[i].amount - e;
        got += w * tries[i].amount;
        normal += w * e;
        // How far a yes or no strays is known; amounts tell it themselves
        spread += w * w * (measure == Measure::Happened ? e : off * off);
        weights += w;
        squares += w * w;
    }
    if (got <= normal || spread <= 0.0) return got > normal ? 0.0 : 1.0;
    if (measure == Measure::Happened) {
        // A weighted count, as a plain one of the same mean and spread (Fay and Feuer)
        const double each = spread / normal;
        return thisMany(got / each, normal / each);
    }
    const double t = (got - normal) / std::sqrt(spread), free = weights * weights / squares - 1.0;
    if (free < 2.0) return 1.0;
    // Student's t as a normal curve
    return above(t * (1.0 - 1.0 / (4.0 * free)) / std::sqrt(1.0 + t * t / (2.0 * free)));
}

struct Change {
    double lower = 1.0;        // the chance of it leaning this much to the first pulls
    double upper = 1.0;        // and to the latest
};

// Whether the times it happened lean to one end. Each could have been in any
// try, as likely as that try expects; with few of them all outcomes are counted.
// Half a mistake leans half as much.
Change changeHappened(Tries tries) {
    double all = 0.0, amounts = 0.0, squares = 0.0;
    int times = 0;
    for (const Try& t : tries) {
        all += t.expected;
        amounts += t.amount;
        squares += static_cast<double>(t.amount) * t.amount;
        times += t.amount > 0.0f ? 1 : 0;
    }
    if (times == 0 || all <= 0.0) return {};
    const auto part = [](int level, float amount) { return static_cast<int>(std::lround(static_cast<float>(level) * amount)); };
    std::vector<double> one(kLevels + 1, 0.0);
    int got = 0;
    double leaning = 0.0, mean = 0.0, square = 0.0;
    for (size_t i = 0; i < tries.size(); ++i) {
        const int level = static_cast<int>(std::lround(weight(tries.size() - 1 - i) * kLevels));
        const double p = tries[i].expected / all;
        one[static_cast<size_t>(level)] += p;
        mean += p * level;
        square += p * level * level;
        got += part(level, tries[i].amount);
        leaning += static_cast<double>(tries[i].amount) * level;
    }
    if (times > kNotRare) {
        const double spread = std::sqrt((std::max)(0.0, square - mean * mean) * squares);
        if (spread <= 0.0) return {};
        const double z = (leaning - mean * amounts) / spread;
        return {above(-z), above(z)};
    }
    std::vector<double> together{1.0};
    for (const Try& t : tries) {
        if (t.amount <= 0.0f) continue;
        std::vector<double> next(together.size() + kLevels, 0.0);
        for (int level = 0; level <= kLevels; ++level) {
            const double p = one[static_cast<size_t>(level)];
            if (p <= 0.0) continue;
            for (size_t i = 0; i < together.size(); ++i) next[i + static_cast<size_t>(part(level, t.amount))] += p * together[i];
        }
        together = std::move(next);
    }
    Change out{0.0, 0.0};
    for (size_t i = 0; i < together.size(); ++i) {
        if (static_cast<int>(i) <= got) out.lower += together[i];
        if (static_cast<int>(i) >= got) out.upper += together[i];
    }
    return out;
}

// The same for amounts, by their order, so one very bad pull is only one
Change changeAmount(Tries tries) {
    struct Point {
        float ratio = 0.0f;
        double weight = 0.0;
        double rank = 0.0;
    };
    std::vector<Point> points;
    for (size_t i = 0; i < tries.size(); ++i) {
        if (tries[i].expected > 0.0f) points.push_back({tries[i].amount / tries[i].expected, weight(tries.size() - 1 - i)});
    }
    if (points.size() < 3) return {};
    std::ranges::sort(points, {}, &Point::ratio);
    for (size_t i = 0; i < points.size();) {
        size_t end = i;
        while (end < points.size() && points[end].ratio == points[i].ratio) ++end;
        const double rank = static_cast<double>(i + end + 1) / 2.0;
        for (; i < end; ++i) points[i].rank = rank;
    }
    const double n = static_cast<double>(points.size()), middle = (n + 1.0) / 2.0;
    double weights = 0.0;
    for (const Point& p : points) weights += p.weight / n;
    double lean = 0.0, a = 0.0, b = 0.0;
    for (const Point& p : points) {
        lean += (p.weight - weights) * (p.rank - middle);
        a += (p.weight - weights) * (p.weight - weights);
        b += (p.rank - middle) * (p.rank - middle);
    }
    if (a <= 0.0 || b <= 0.0) return {};
    const double z = lean / std::sqrt(a * b / (n - 1.0));
    return {above(-z), above(z)};
}

// Fills in the trend. Someone who never had more than the others has nothing
// to learn, whichever way their numbers go; `overall`, `others` and `before`
// are the others' ratios over all pulls, now and before. Leaving people out by
// their total is fair, as it says nothing about when it happened.
void findTrend(Course& course, Tries tries, Measure measure, float overall, float others, float before) {
    if (tries.size() < static_cast<size_t>(kLeastTries)) return;
    course.trend = Trend::Same;
    if (course.all.amount < kLeastTimes || course.all.ratio() < overall * kClearlyMore) return;
    course.trendAsked = true;
    const Change change = measure == Measure::Happened ? changeHappened(tries) : changeAmount(tries);
    course.trendLuck = (std::min)(1.0, 2.0 * (std::min)(change.lower, change.upper));
    const float was = course.before().ratio(), now = course.now.ratio();
    if (change.lower < change.upper && now <= was * kClearlyLess && was > before) course.trend = Trend::Better;
    if (change.upper < change.lower && was <= now * kClearlyLess && now >= others * kClearlyMore) course.trend = Trend::Worse;
}

size_t stepFor(size_t tries) {
    for (const size_t step : {size_t{10}, size_t{20}, size_t{25}, size_t{50}, size_t{100}}) {
        if (tries <= step * kMostSteps) return step;
    }
    return tries / kMostSteps + 1;
}

template <typename Others>
void findSteps(Course& course, Tries tries, Others others) {
    if (tries.size() < static_cast<size_t>(kLeastTries)) return;
    const size_t step = stepFor(tries.size());
    course.stepPulls = static_cast<int>(step);
    for (size_t from = 0; from < tries.size(); from += step) {
        const size_t length = (std::min)(step, tries.size() - from);
        Course::Step& s = course.steps.emplace_back();
        s.own = sum(tries.subspan(from, length));
        s.others = asRate(s.own, others(from, length));
    }
}

Stretch faded(const Stretch& all, const Stretch& now) {
    return {all.pulls, (std::max)(0.0f, all.amount - now.amount), (std::max)(0.0f, all.of - now.of),
            (std::max)(0.0f, all.expected - now.expected), (std::max)(0.0f, all.most - now.most)};
}

void addUp(Course& course, Tries tries) {
    course.all = sum(tries);
    course.now = sum(tries, true);
    course.latest = sum(tries.last((std::min)(tries.size(), static_cast<size_t>(kFadePulls))));
}

}  // namespace

Stretch Course::before() const { return faded(all, now); }

bool Course::lately() const {
    const float ratio = now.expected > 0.0f ? others * now.of / now.expected : 0.0f;
    return latest.amount > ratio * latest.expected;
}

std::vector<Course> coursesOf(const std::vector<std::vector<Try>>& tries, const std::vector<bool>& compared, Measure measure,
                              float usual) {
    std::vector<Course> out(tries.size());
    const bool anyoneLearned = std::ranges::any_of(tries, [](const auto& t) { return t.size() >= static_cast<size_t>(kLeastTries); });
    for (size_t p = 0; p < tries.size(); ++p) {
        const Tries own = tries[p];
        Course& course = out[p];
        if (own.empty()) continue;
        addUp(course, own);

        std::vector<Stretch> all, now, before;
        for (size_t q = 0; q < tries.size(); ++q) {
            if (q == p || !compared[q] || tries[q].size() < kLeastOthers) continue;
            const Tries theirs = Tries(tries[q]).first((std::min)(own.size(), tries[q].size()));
            all.push_back(sum(theirs));
            now.push_back(sum(theirs, true));
            before.push_back(faded(all.back(), now.back()));
        }
        const float ratio = othersRatio(now, measure), was = othersRatio(before, measure);
        course.others = asRate(course.now, ratio);
        course.othersBefore = asRate(course.before(), was);
        if (own.size() < static_cast<size_t>(kLeastTries) && anyoneLearned) {
            course.trend = Trend::Learning;
            continue;
        }
        if (!now.empty()) {
            const float normal = measure == Measure::Happened ? othersRatio(now, measure, 1.0f) : ratio;
            course.luck = luckOf(own, measure, [&](const Try& t) {
                return static_cast<double>(measure == Measure::Happened ? (std::max)(normal * t.expected, usual) : normal * t.expected);
            });
        }
        findTrend(course, own, measure, othersRatio(all, measure), ratio, was);
        findSteps(course, own, [&](size_t from, size_t length) {
            std::vector<Stretch> sums;
            for (size_t q = 0; q < tries.size(); ++q) {
                if (q == p || !compared[q] || from >= tries[q].size()) continue;
                sums.push_back(sum(Tries(tries[q]).subspan(from, (std::min)(length, tries[q].size() - from))));
            }
            return othersRatio(std::move(sums), measure);
        });
    }
    return out;
}

double believable(std::vector<double> lucks, double wrong) {
    std::ranges::sort(lucks);
    double limit = -1.0;
    for (size_t i = 0; i < lucks.size(); ++i) {
        if (lucks[i] <= wrong * static_cast<double>(i + 1) / static_cast<double>(lucks.size())) limit = lucks[i];
    }
    return limit;
}

}  // namespace progress
