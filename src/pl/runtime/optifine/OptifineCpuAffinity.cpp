#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>

#include <string>

#include "pl/Logger.hpp"
#include "pl/runtime/OptifineMode.h"
#include "pl/runtime/RegisterAwareHook.h"
#include "pl/runtime/optifine/OptifineDeviceRules.h"
#include "pl/runtime/optifine/OptifineProcess.h"

/**
 * @file OptifineCpuAffinity.cpp
 * @brief Tier-1 CPU affinity pinning.
 *
 * Big.LITTLE devices schedule the game's main thread onto little cores under load, which shows
 * up as stutter even when a big core is idle. This reads the per-core maximum frequencies from
 * sysfs, identifies the performance cluster, and pins the main (game) thread to it.
 *
 * The rules live in {@link OptifineDeviceRules} and are unit-tested. This file is the platform
 * half. Default ON only where it is worth doing: fewer than four performance cores and the
 * device is left alone (a 4-little-core budget phone gains nothing and loses thermal headroom).
 *
 * Fail-safe: an unreadable frequency table, an unavailable syscall, or an unsupported kernel
 * all report "skipped" and never crash.
 */

namespace pl::runtime {
namespace {

// Read and written by whichever thread runs the apply pass, so they must be atomic (audit item 14).
std::atomic_bool gApplied{false};
std::atomic<unsigned long long> gAppliedMask{0};

void ApplyCpuAffinity(bool enabled, OptifineItemState &state) {
  if (!enabled) return;
  if (gApplied.load(std::memory_order_relaxed)) {
    MarkOptifineActive(state, "render thread pinned to performance cores");
    return;
  }

  int coreIndices[kOptifineMaxCores] = {};
  const int performanceCount = ReadPerformanceCoreIndices(coreIndices, kOptifineMaxCores);
  if (performanceCount == 0) {
    MarkOptifineSkipped(state, "no performance-core frequency data");
    return;
  }
  if (!ShouldPinToPerformanceCores(performanceCount)) {
    MarkOptifineSkipped(
        state, std::to_string(performanceCount) + " performance cores (need 4+)");
    return;
  }

  const unsigned long long mask = BuildCoreMask(coreIndices, performanceCount);
  if (mask == 0) {
    MarkOptifineSkipped(state, "no pinnable cores");
    return;
  }

  // Pin the thread that actually renders. The present veneer records the render thread's TID; when
  // that is not known yet (no present hook, e.g. a Vulkan-only build), fall back to the process main
  // thread only if the apply pass is running on it. Pinning an arbitrary thread would leave the game
  // thread unpinned while the item reports Active (audit item 15).
  pid_t target = static_cast<pid_t>(pl_runtime_render_tid.load(std::memory_order_relaxed));
  const bool isRenderThread = target > 0;
  if (target <= 0) {
    const pid_t self = static_cast<pid_t>(::gettid());
    if (self != ::getpid()) {
      MarkOptifineSkipped(state,
                          "render thread not seen yet and apply pass is not on the main thread");
      return;
    }
    target = self;
  }
  if (!SetThreadAffinity(target, mask)) {
    MarkOptifineSkipped(state, "sched_setaffinity refused");
    rustyLoaderLogger.warn("Optifine affinity: sched_setaffinity failed (errno {})", errno);
    return;
  }

  gApplied.store(true, std::memory_order_relaxed);
  gAppliedMask.store(mask, std::memory_order_relaxed);
  MarkOptifineActive(state,
                     std::to_string(performanceCount) + " performance cores pinned");
  rustyLoaderLogger.info("Optifine affinity: {} thread pinned, mask 0x{:x}",
                         isRenderThread ? "render" : "main", mask);
}

struct Registrar {
  Registrar() { RegisterOptifineItem(OptifineItem::CpuAffinity, false, &ApplyCpuAffinity); }
};
Registrar gRegistrar;

} // namespace
} // namespace pl::runtime
