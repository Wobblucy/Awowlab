#pragma once

#include <future>
#include <thread>
#include <utility>

// Starts work on a thread of its own and hands back its result to come. Unlike
// a std::async one, this future can be let go of before the work is done: it
// doesn't wait for it. The work must own everything it uses, and gets cut off
// when the app closes, so it must not be anything that has to finish.
template <typename Work>
auto runDetached(Work work) {
    std::packaged_task<decltype(work())()> task(std::move(work));
    auto result = task.get_future();
    std::thread(std::move(task)).detach();
    return result;
}
