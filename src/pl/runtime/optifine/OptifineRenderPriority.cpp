#include <sched.h>
#include <sys/resource.h>
#include <sys/types.h>

#include <atomic>
#include <cerrno>

#include <string>

#include "pl/Logger.hpp"
#include "pl/runtime/OptifineMode.h"
#include "pl/runtime/optifine/OptifineProcess.h"

/**
 * @file OptifineRenderPriority.cpp
 * @brief Tier-1 render-thread priority boost.
 *
 * The game's render thread is found by name in {@code /proc/self/task}, then asked for
 * {@code SCHED_FIFO} at the lowest real-time priority (1). Priority 1 is deliberate: a
 * real-time thread that outranks everything can starve the rest of the process, so this asks
 * only to run ahead of normal threads, never to run the machine.
 *
 * Fail-safe: the game may not have started its render thread yet (the normal first pass), the
 * kernel may refuse real-time scheduling, or the thread may already be gone. Every case is
 * logged and reported as "deferred"/"skipped"; nothing here can crash. A retry on the next
 * tick picks the thread up once it exists.
 */

namespace pl::runtime {
namespace {

/**
 * Thread names to try, in order. Linux truncates a task's comm to 15 characters, so a longer name can
 * never match ("Minecraft Render" is 16 and was silently dead -- audit item 12). The names are matched
 * exactly (case-insensitively), so "Render" no longer hits Android's HWUI "RenderThread" (item 11).
 */
constexpr const char *kRenderThreadNames[] = {"Render", "render", "MinecraftRend", "RenderThread"};
/** Lowest real-time priority: ahead of normal threads, behind everything else that asks. */
constexpr int kRealtimePriority = 1;
/**
 * Fallback niceness for the render thread.
 *
 * <p>{@code SCHED_FIFO} needs {@code CAP_SYS_NICE}, which a normal Android app does not have, so
 * the request is refused on every stock device. Nice -8 is within the app's {@code RLIMIT_NICE} and
 * still biases the render thread against the background chunk workers, so it is the useful
 * fallback rather than reporting the item as unavailable.
 */
constexpr int kRenderNice = -8;

// Read and written by whichever thread runs the apply pass, so they must be atomic (audit item 14).
std::atomic<pid_t> gRenderTid{-1};
std::atomic_bool gApplied{false};
// Which mechanism actually took effect. The apply pass re-reports the outcome on every later call,
// and reporting "SCHED_FIFO priority 1" after the kernel refused it and the nice fallback ran would
// claim a scheduling class the thread is not in - a truthfulness bug in a module whose contract is
// to report only what it did.
enum class AppliedMode : int { None = 0, Realtime = 1, Nice = 2 };
std::atomic<int> gAppliedMode{static_cast<int>(AppliedMode::None)};

bool TryApplyToThread(pid_t tid, OptifineItemState &state) {
  int oldPolicy = 0;
  int oldPriority = 0;
  GetThreadScheduling(tid, oldPolicy, oldPriority);

  if (!SetThreadScheduling(tid, SCHED_FIFO, kRealtimePriority)) {
    // Refused by the kernel (no CAP_SYS_NICE) or the thread is gone. Try the permitted nice
    // value before reporting the item as unavailable; nice -8 is still a real boost over the
    // game's normal threads.
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), kRenderNice) == 0) {
      gApplied.store(true, std::memory_order_relaxed);
      gAppliedMode.store(static_cast<int>(AppliedMode::Nice), std::memory_order_relaxed);
      state.needsRestart = false;
      MarkOptifineActive(state, "render thread niceness -8 (SCHED_FIFO refused)");
      rustyLoaderLogger.info(
          "Optifine render priority: tid {} SCHED_FIFO refused; niceness set to {}", tid,
          kRenderNice);
      return true;
    }
    // The game runs fine on the default scheduler; say so rather than pretending the item applied.
    MarkOptifineSkipped(state, "render thread found, real-time scheduling and nice refused");
    rustyLoaderLogger.warn(
        "Optifine render priority: SCHED_FIFO and nice {} refused for tid {} (errno {})", kRenderNice,
        tid, errno);
    return false;
  }

  int newPolicy = 0;
  int newPriority = 0;
  GetThreadScheduling(tid, newPolicy, newPriority);
  gApplied.store(true, std::memory_order_relaxed);
  gAppliedMode.store(static_cast<int>(AppliedMode::Realtime), std::memory_order_relaxed);
  state.needsRestart = false;
  MarkOptifineActive(state, "render thread SCHED_FIFO priority 1");
  rustyLoaderLogger.info(
      "Optifine render priority: tid {} {}->{} policy {}->{}", tid, oldPriority,
      newPriority, oldPolicy, newPolicy);
  return true;
}

void ApplyRenderPriority(bool enabled, OptifineItemState &state) {
  if (!enabled) return;
  const pid_t cached = gRenderTid.load(std::memory_order_relaxed);
  if (gApplied.load(std::memory_order_relaxed) && cached > 0) {
    // Revalidate the cached tid: the render thread can be recreated and the kernel can recycle a
    // tid, so a stale one must not be reported Active (audit item 13).
    bool stillRender = false;
    for (const char *name : kRenderThreadNames) {
      if (ThreadNameMatches(cached, name)) {
        stillRender = true;
        break;
      }
    }
    if (stillRender) {
      // Report what was actually applied. Re-asserting SCHED_FIFO after the nice fallback claimed a
      // scheduling class the thread did not have.
      if (gAppliedMode.load(std::memory_order_relaxed) ==
          static_cast<int>(AppliedMode::Realtime)) {
        MarkOptifineActive(state, "render thread SCHED_FIFO priority 1");
      } else {
        MarkOptifineActive(state, "render thread niceness -8 (SCHED_FIFO refused)");
      }
      return;
    }
    gApplied.store(false, std::memory_order_relaxed);
    gAppliedMode.store(static_cast<int>(AppliedMode::None), std::memory_order_relaxed);
    gRenderTid.store(-1, std::memory_order_relaxed);
  }

  for (const char *name : kRenderThreadNames) {
    const pid_t tid = FindThreadByName(name);
    if (tid > 0) {
      gRenderTid.store(tid, std::memory_order_relaxed);
      TryApplyToThread(tid, state);
      return;
    }
  }

  // The render thread is created when the game starts drawing, which is after this first
  // pass. Report "deferred" so the launcher retries rather than claiming success.
  MarkOptifineSkipped(state, "waiting for the render thread to start");
}

struct Registrar {
  Registrar() {
    RegisterOptifineItem(OptifineItem::RenderPriority, false, &ApplyRenderPriority);
  }
};
Registrar gRegistrar;

} // namespace
} // namespace pl::runtime
