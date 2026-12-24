#include <atomic>
#include <mutex>
#include <string>

#include "pl/runtime/AdaptiveRenderBudget.hpp"
#include "pl/runtime/OptifineMode.h"
#include "pl/runtime/optifine/OptifineGovernor.h"

/**
 * @file OptifineRenderDistance.cpp
 * @brief Tier-2 dynamic render distance: step the distance down under sustained low FPS.
 *
 * The hysteresis rule lives in {@link OptifineGovernor} and is unit-tested. This file is the
 * item wiring: it owns the state and the bounds, and exposes a sample entry point the game tick
 * (or the launcher, when it has a frame-rate reading) can feed.
 *
 * **Honest limitation.** Actually changing the game's render distance needs a native setter on
 * the options object, which this build does not expose (game classes export no symbols). So this
 * item computes the distance the governor *would* choose and reports it; it does not yet push it
 * into the game. The UI labels it accordingly, and it defaults OFF so a user is never told a
 * distance changed when it did not. The moment a verified options setter exists, it is one call
 * from here.
 *
 * Fail-safe: with no FPS feed the governor never steps and the item reports "waiting for a
 * frame-rate reading".
 */

namespace pl::runtime {
namespace {

std::mutex gMutex;
RenderDistanceState gState{};
RenderDistanceConfig gConfig{};
bool gHasReading = false;
int gLastDistance = 0;
int gLastFps = 0;
// The last accepted distance, readable without gMutex. The present path samples under a try-lock and
// falls back to this value when the lock is busy, so a diagnostics or launcher call can never stall
// the render thread on this item.
std::atomic<int> gPublishedDistance{0};
// Set by the item handler: the governor only samples while the item is on, so a disabled item
// costs one relaxed load per presented frame instead of a lock.
std::atomic_bool gGovernorEnabled{false};
// The budget is independent of the distance governor: a player can leave dynamic distance off and
// still want the resolution lever. ConfigureAdaptiveBudget arms it; the governor's own item only
// arms gGovernorEnabled.
std::atomic_bool gBudgetEnabled{false};
std::atomic_bool gJoinGrace{false};

AdaptiveBudgetConfig gBudgetConfig{};
AdaptiveBudgetState gBudgetState{};
// Published without gMutex so the present path and the HUD can read the last decision even while a
// launcher call holds the lock. The scale is stored in thousandths because a relaxed float atomic
// is not lock-free on every 32-bit target.
std::atomic<int> gPublishedScalePermille{1000};
std::atomic_bool gBudgetEffectsAllowed{true};
// The previous present timestamp, at file scope so a reconfigure can clear it. A function-static
// could not be reset, so the first delta after a pause/resume or a reconfigure could be stale.
std::atomic<long long> gLastPresentUs{0};

struct Registrar {
  Registrar() {
    RegisterOptifineItem(OptifineItem::DynamicRenderDistance, true, &ApplyRenderDistance);
  }

  static void ApplyRenderDistance(bool enabled, OptifineItemState &state) {
    gGovernorEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) return;
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gHasReading) {
      MarkOptifineSkipped(state, "waiting for a frame-rate reading");
      return;
    }
    // The detail carries the current distance and how many times the governor has
    // moved it, so the Settings row reports each change rather than only the latest value.
    const int scalePermille = gPublishedScalePermille.load(std::memory_order_relaxed);
    MarkOptifineActive(state, "adaptive budget: " + std::to_string(gLastDistance) +
                                  " chunks, " + std::to_string(scalePermille / 10) +
                                  "% resolution at " + std::to_string(gLastFps) + " fps, " +
                                  std::to_string(gState.changeCount) + " changes");
  }
};
Registrar gRegistrar;

} // namespace

namespace {

/** @brief Feeds one sample to both rules while {@link gMutex} is held. */
int SampleOptifineFrameLocked(int fps, float frameMs, long long nowMs) {
  gHasReading = true;
  gLastFps = fps;
  if (gGovernorEnabled.load(std::memory_order_relaxed)) {
    gLastDistance = StepRenderDistance(gConfig, gState, fps, nowMs);
    // Only the governor owns the published distance: with the governor off but the budget on,
    // publishing gLastDistance would report a distance of 0 chunks.
    gPublishedDistance.store(gLastDistance, std::memory_order_relaxed);
  }
  const AdaptiveBudgetDecision budget = StepAdaptiveBudget(gBudgetConfig, gBudgetState, frameMs, nowMs);
  gPublishedScalePermille.store(static_cast<int>(budget.resolutionScale * 1000.f + 0.5f),
                                std::memory_order_relaxed);
  gBudgetEffectsAllowed.store(budget.effectsAllowed, std::memory_order_relaxed);
  return gLastDistance;
}

} // namespace

/** @brief Feeds one FPS sample; returns the effective distance the governor chose. */
int SampleOptifineRenderDistance(int fps, long long nowMs) {
  // This runs from the present hook, on the render thread. A blocking lock here would let a launcher
  // poll or a reconfigure stall a frame, which is exactly what the module forbids on a render path.
  // A busy lock means someone is reconfiguring or reading the state; skip this one sample (the next
  // present is ~16 ms away) and hand back the last published distance.
  std::unique_lock<std::mutex> lock(gMutex, std::try_to_lock);
  if (!lock.owns_lock()) {
    return gPublishedDistance.load(std::memory_order_relaxed);
  }
  const float frameMs = fps > 0 ? 1000.f / static_cast<float>(fps) : 0.f;
  return SampleOptifineFrameLocked(fps, frameMs, nowMs);
}

/**
 * @brief Feeds the governor from the present hook: one sample per presented frame.
 *
 * This is what makes the item an in-game item. Before it existed nothing called
 * {@link SampleOptifineRenderDistance}, so the governor never ran and the Settings row could only
 * ever say "waiting for a frame-rate reading" - the launcher had no way to supply a frame rate
 * from inside the game.
 *
 * @param nowUs The present timestamp the swap veneer already stamped, in microseconds.
 */
void NotePresentFrame(long long nowUs) {
  if (!gGovernorEnabled.load(std::memory_order_relaxed)
      && !gBudgetEnabled.load(std::memory_order_relaxed)) {
    return;
  }
  const long long previous = gLastPresentUs.exchange(nowUs, std::memory_order_relaxed);
  if (previous <= 0 || nowUs <= previous) return;
  const long long deltaUs = nowUs - previous;
  // A frame interval, not a pause: the first present after a resume, a loading screen or a
  // backgrounded app is hundreds of milliseconds long, and feeding that as "0 fps" would step the
  // distance down for a stall that was not a rendering cost.
  if (deltaUs < 4000 || deltaUs > 250000) return;
  const int fps = static_cast<int>((1000000LL + deltaUs / 2) / deltaUs);
  const float frameMs = static_cast<float>(deltaUs) / 1000.f;
  // A busy lock means a launcher call is reconfiguring; skip this sample rather than stall a frame.
  std::unique_lock<std::mutex> lock(gMutex, std::try_to_lock);
  if (!lock.owns_lock()) return;
  SampleOptifineFrameLocked(fps, frameMs, nowUs / 1000);
}

/** @brief Configures the governor bounds and step rule from the launcher's sub-option values. */
void ConfigureOptifineRenderDistance(int minDistance, int maxDistance, int fpsThreshold,
                                     int stepSize, long long minDwellMs) {
  std::lock_guard<std::mutex> lock(gMutex);
  gConfig.minDistance = minDistance;
  gConfig.maxDistance = maxDistance;
  gConfig.fpsThreshold = fpsThreshold;
  gConfig.stepSize = stepSize;
  gConfig.minDwellMs = minDwellMs;
  gState = RenderDistanceState{};
  gBudgetConfig.minDistance = minDistance;
  gBudgetConfig.maxDistance = maxDistance;
  gBudgetConfig.targetFps = fpsThreshold > 1 ? fpsThreshold : 60;
  gBudgetConfig.dropSustainMs = 1500;
  gBudgetConfig.restoreSustainMs = 12000;
  gBudgetConfig.minDwellMs = minDwellMs;
  gBudgetState = AdaptiveBudgetState{};
  gPublishedDistance.store(0, std::memory_order_relaxed);
  gPublishedScalePermille.store(1000, std::memory_order_relaxed);
  gBudgetEffectsAllowed.store(true, std::memory_order_relaxed);
  gLastPresentUs.store(0, std::memory_order_relaxed);
}

void ConfigureAdaptiveBudget(int targetFps, float minScale, float maxScale, float scaleStep) {
  std::lock_guard<std::mutex> lock(gMutex);
  gBudgetEnabled.store(true, std::memory_order_relaxed);
  gBudgetConfig.targetFps = targetFps > 1 ? targetFps : 60;
  gBudgetConfig.minScale = minScale > 0.1f ? minScale : 0.1f;
  gBudgetConfig.maxScale = maxScale > gBudgetConfig.minScale ? maxScale : gBudgetConfig.minScale;
  gBudgetConfig.scaleStep = scaleStep > 0.f ? scaleStep : 0.05f;
  gBudgetState = AdaptiveBudgetState{};
  gPublishedScalePermille.store(1000, std::memory_order_relaxed);
  gBudgetEffectsAllowed.store(true, std::memory_order_relaxed);
  gLastPresentUs.store(0, std::memory_order_relaxed);
}

AdaptiveBudgetReading ReadAdaptiveBudget() {
  std::lock_guard<std::mutex> lock(gMutex);
  AdaptiveBudgetReading reading;
  reading.resolutionScale = gBudgetState.initialized ? gBudgetState.resolutionScale : 1.f;
  reading.renderDistance = gBudgetState.initialized ? gBudgetState.renderDistance : 0;
  reading.effectsAllowed = gBudgetEffectsAllowed.load(std::memory_order_relaxed);
  reading.changeCount = gBudgetState.changeCount;
  reading.ewmaFrameMs = gBudgetState.ewmaFrameMs;
  return reading;
}

void SetJoinGrace(bool active) { gJoinGrace.store(active, std::memory_order_relaxed); }

bool JoinGraceActive() { return gJoinGrace.load(std::memory_order_relaxed); }

bool AdaptiveEffectsAllowed() {
  if (gJoinGrace.load(std::memory_order_relaxed)) return false;
  if (!gGovernorEnabled.load(std::memory_order_relaxed)
      && !gBudgetEnabled.load(std::memory_order_relaxed)) {
    return true;
  }
  return gBudgetEffectsAllowed.load(std::memory_order_relaxed);
}

/** @brief The number of accepted render-distance changes so far. */
int RenderDistanceChangeCount() {
  std::lock_guard<std::mutex> lock(gMutex);
  return gState.changeCount;
}

} // namespace pl::runtime
