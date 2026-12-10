#ifndef SP_TIMER_H
#define SP_TIMER_H

#include <functional>

namespace space {
namespace timer {

/// Runs `task` on the UI thread once, `delayMs` from now.
using Scheduler = std::function<void(int delayMs, std::function<void()> task)>;

/// Installed by the UI backend at start-up (Win32 SetTimer, wxTimer).
void setScheduler(Scheduler scheduler);

/// Runs `task` on the UI thread after `delayMs`. False, without running it,
/// when no backend has installed a scheduler (e.g. in tests).
bool after(int delayMs, std::function<void()> task);

} // namespace timer
} // namespace space

#endif // SP_TIMER_H
