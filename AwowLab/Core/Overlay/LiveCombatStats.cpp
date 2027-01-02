#include "LiveCombatStats.h"

std::shared_ptr<const CombatView> CombatView::make(
    std::shared_ptr<const LiveLogSession::Snapshot> log, std::optional<PullSegment> past,
    CombatDataBundle data, LogNames names) {
    auto view = std::make_shared<CombatView>();
    view->log = std::move(log);
    view->past = std::move(past);

    view->names = std::move(names);
    view->nameViews.reserve(view->names.guidToName.size());
    for (const auto& [guid, name] : view->names.guidToName) view->nameViews.emplace(guid, name);

    view->firstCasts = std::move(data.firstCasts);
    view->emotes = std::move(data.emotes);

    // The pet owners let summoned pets (a Death Knight's army, say) merge into
    // their player even when their hits carry no owner
    std::unordered_map<StringInterner::Id, StringInterner::Id> petOwners;
    petOwners.reserve(view->names.petToOwner.size());
    for (const auto& [pet, owner] : view->names.petToOwner) {
        petOwners[guidInterner().intern(pet)] = guidInterner().intern(owner);
    }
    view->actors_ = std::move(data.actorMap);
    view->combat.loadFromActorMap(&view->actors_, &petOwners);
    view->resources.loadFromActorMap(&view->actors_);

    view->absorbs.loadFromEvents(std::move(data.absorbEvents));
    view->dispels.loadFromEvents(std::move(data.dispelEvents));
    view->avoidance.loadFromEvents(std::move(data.missedEvents));
    view->deaths.loadEvents(data.deathEvents, data.resurrectEvents);
    view->auras.loadFromEvents(std::move(data.auraEvents));
    return view;
}

namespace {

// An open pull ends at INT32_MAX rather than at the last hit. Interrupts,
// deaths and CC breaks often land just after it; each meter clamps the window
// to its own events.
std::pair<int32_t, int32_t> pullWindow(const PullSegment& pull) {
    return {pull.startTime_ms, pull.isInProgress() ? INT32_MAX : pull.endTime_ms};
}

} // namespace

std::pair<int32_t, int32_t> CombatView::window() const {
    if (past) return {0, past->getDurationMs()};

    const PullSegment& pull = log->currentPull;

    // Every boss pull and trash block opens a fresh segment, and moving the
    // live meter to it at once would make the numbers blink to near-empty. The
    // previous one stays until the new one has some substance.
    constexpr int32_t kMinSegmentAgeMs = 3000;
    const int32_t age = combat.getMaxTimestamp() - pull.startTime_ms;
    if (!log->pullHistory.empty() && age >= 0 && age < kMinSegmentAgeMs) {
        return pullWindow(log->pullHistory.back());
    }

    // A boss's records may only be written at the kill. Until then there is
    // nothing in the boss's own window, so the meter stays on everything it
    // has: the trash before the boss, which startNewPull() left in place.
    if (pull.isEncounter && age < 0) {
        if (combat.empty()) return {0, INT32_MAX};
        return {combat.getMinTimestamp(), combat.getMaxTimestamp()};
    }
    return pullWindow(pull);
}

LiveCombatStats::LiveCombatStats() {
    reset();
}

LiveCombatStats::~LiveCombatStats() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        ++selection_;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void LiveCombatStats::refresh(const LiveLogSession& session) {
    // The session goes on adding to its data, so the view gets a copy
    auto view = CombatView::make(session.snapshot(), std::nullopt, session.data(), session.names());
    std::lock_guard<std::mutex> lock(mutex_);
    live_ = std::move(view);
}

void LiveCombatStats::reset() {
    auto empty = CombatView::make(std::make_shared<const LiveLogSession::Snapshot>(), std::nullopt, {}, {});
    selectLive();
    std::lock_guard<std::mutex> lock(mutex_);
    live_ = std::move(empty);
}

void LiveCombatStats::selectPastPull(size_t pullIndex, std::unordered_set<uint32_t> trackedDefensives) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto& pulls = live_->log->pullHistory;
        if (pullIndex >= pulls.size()) return;
        showsPast_ = true;
        past_ = nullptr;
        wanted_ = Reading{live_->log, pulls[pullIndex], std::move(trackedDefensives), ++selection_};
        if (!worker_.joinable()) worker_ = std::thread(&LiveCombatStats::readPastPulls, this);
    }
    wake_.notify_all();
}

void LiveCombatStats::selectLive() {
    std::lock_guard<std::mutex> lock(mutex_);
    showsPast_ = false;
    past_ = nullptr;
    wanted_.reset();
    ++selection_;
}

std::shared_ptr<const CombatView> LiveCombatStats::live() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return live_;
}

std::shared_ptr<const CombatView> LiveCombatStats::shown() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return showsPast_ ? past_ : live_;
}

void LiveCombatStats::readPastPulls() {
    // Each segment adds to the names, so a pet summoned in an earlier one
    // still has its owner in the next
    LogNames learned;
    uint32_t learnedFrom = 0;

    for (;;) {
        Reading reading;
        std::shared_ptr<const CombatView> live;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || wanted_; });
            if (stopping_) return;
            reading = std::move(*wanted_);
            wanted_.reset();
            live = live_;
        }
        const auto wanted = [&] {
            std::lock_guard<std::mutex> lock(mutex_);
            return selection_ == reading.number;
        };

        if (learnedFrom != reading.log->logNumber) learned = {};
        learnedFrom = reading.log->logNumber;
        if (live->log->logNumber == learnedFrom) learned.add(live->names);

        CombatDataBundle data;
        readLogSegment(reading.log->logPath, reading.log->logStart_ms, reading.segment,
                       reading.trackedDefensives, data, learned, wanted);
        if (!wanted()) continue;

        auto view = CombatView::make(reading.log, reading.segment, std::move(data), learned);
        std::lock_guard<std::mutex> lock(mutex_);
        if (selection_ == reading.number) past_ = std::move(view);
    }
}
