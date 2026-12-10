#include "SPTimer.h"

#include <utility>

namespace space {
namespace timer {

namespace {
Scheduler& scheduler() {
    static Scheduler installed;
    return installed;
}
} // namespace

void setScheduler(Scheduler value) {
    scheduler() = std::move(value);
}

bool after(int delayMs, std::function<void()> task) {
    if (!scheduler() || !task) return false;
    scheduler()(delayMs < 0 ? 0 : delayMs, std::move(task));
    return true;
}

} // namespace timer
} // namespace space
