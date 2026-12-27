#include "jobs.h"

#include <emscripten.h>
#include <emscripten/threading.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace jobs {
namespace {

std::mutex mutex;
std::condition_variable added;
std::deque<std::function<void()>> waiting;
int count = 0;

}  // namespace

void start() {
#ifdef __EMSCRIPTEN_PTHREADS__
    // The same number that build.sh has the page create beforehand.
    count = std::clamp(emscripten_num_logical_cores() - 1, 2, 8);
    for (int i = 0; i < count; ++i) {
        std::thread([] {
            for (;;) {
                std::unique_lock lock(mutex);
                added.wait(lock, [] { return !waiting.empty(); });
                auto work = std::move(waiting.front());
                waiting.pop_front();
                lock.unlock();
                work();
            }
        }).detach();
    }
#endif
}

void add(std::function<void()> work) {
    {
        std::lock_guard lock(mutex);
        waiting.push_back(std::move(work));
    }
    added.notify_one();
}

void run_for(double milliseconds) {
    if (count) return;
    const double end = emscripten_get_now() + milliseconds;
    while (!waiting.empty() && emscripten_get_now() < end) {
        auto work = std::move(waiting.front());
        waiting.pop_front();
        work();
    }
}

int threads() { return count; }

}  // namespace jobs
