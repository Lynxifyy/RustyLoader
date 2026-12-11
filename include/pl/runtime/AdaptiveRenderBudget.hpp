#pragma once

#include <algorithm>

/**
 * @file AdaptiveRenderBudget.hpp
 * @brief The pure adaptive-quality rule: shed the cheapest work first, restore it last.
 *
 * The rule is deliberately asymmetric. A sustained over-budget frame time lowers the resolution
 * scale before it touches render distance, because the scale is the cheapest lever for a GPU-bound
 * frame. Quality comes back only after a long, sustained recovery, so the picture does not oscillate
 * around the threshold. Shedding the optional present-frame pass is immediate and reversible, so it
 * does not wait for the dwell.
 *
 * This header is the in-process mirror of `rust/preloader-core/src/budget.rs`, which is the
 * reference implementation and carries the host tests. The C++ copy exists because the present hook
 * runs on the game's render thread and the preloader cdylib is not packaged into the client yet;
 * both are pure and are tested against the same sequences.
 */
namespace pl::runtime {

struct AdaptiveBudgetConfig {
  int targetFps{60};
  float minScale{0.55f};
  float maxScale{1.0f};
  float scaleStep{0.05f};
  int minDistance{4};
  int maxDistance{12};
  int distanceStep{1};
  long long dropSustainMs{1500};
  long long restoreSustainMs{12000};
  long long minDwellMs{4000};
  int sampleWindow{30};
};

struct AdaptiveBudgetState {
  float ewmaFrameMs{0.f};
  float resolutionScale{1.f};
  int renderDistance{0};
  bool effectsAllowed{true};
  long long belowSinceMs{0};
  long long aboveSinceMs{0};
  long long lastChangeMs{0};
  int changeCount{0};
  bool initialized{false};
};

struct AdaptiveBudgetDecision {
  float resolutionScale{1.f};
  int renderDistance{0};
  bool effectsAllowed{true};
  bool changed{false};
};

/**
 * @brief Feeds one frame time in milliseconds and returns the budget to use now.
 *
 * A sample outside `(0, 250]` ms is ignored: a loading screen, a resume or a backgrounded app is
 * not a rendering cost, and treating it as one would shed quality for a stall the game did not
 * cause.
 */
AdaptiveBudgetDecision StepAdaptiveBudget(const AdaptiveBudgetConfig &config,
                                          AdaptiveBudgetState &state, float frameMs,
                                          long long nowMs) {
  const float minScale = config.minScale > 0.1f ? config.minScale : 0.1f;
  const float maxScale = config.maxScale > minScale ? config.maxScale : minScale;
  const int minDistance = config.minDistance > 1 ? config.minDistance : 1;
  const int maxDistance = config.maxDistance > minDistance ? config.maxDistance : minDistance;

  if (!state.initialized) {
    state.resolutionScale = maxScale;
    state.renderDistance = maxDistance;
    state.effectsAllowed = true;
    state.lastChangeMs = nowMs;
    state.initialized = true;
  }
  state.resolutionScale = std::clamp(state.resolutionScale, minScale, maxScale);
  state.renderDistance = std::clamp(state.renderDistance, minDistance, maxDistance);

  const bool usable = frameMs > 0.f && frameMs <= 250.f;
  if (!usable) {
    return {state.resolutionScale, state.renderDistance, state.effectsAllowed, false};
  }

  const float window = static_cast<float>(config.sampleWindow > 1 ? config.sampleWindow : 1);
  const float alpha = 2.f / (window + 1.f);
  state.ewmaFrameMs = state.ewmaFrameMs <= 0.f
                          ? frameMs
                          : state.ewmaFrameMs + alpha * (frameMs - state.ewmaFrameMs);

  const float targetMs = 1000.f / static_cast<float>(config.targetFps > 1 ? config.targetFps : 1);
  const bool over = state.ewmaFrameMs > targetMs * 1.12f;
  const bool under = state.ewmaFrameMs < targetMs * 0.82f;

  // The optional fullscreen pass is the one lever that costs nothing to reverse, so it is shed on
  // the first over-budget sample rather than after the dwell.
  state.effectsAllowed = !over;

  const bool dwellElapsed =
      config.minDwellMs <= 0 || nowMs - state.lastChangeMs >= config.minDwellMs;
  bool changed = false;

  if (over) {
    state.aboveSinceMs = 0;
    if (state.belowSinceMs == 0) state.belowSinceMs = nowMs;
    if (dwellElapsed && nowMs - state.belowSinceMs >= config.dropSustainMs) {
      if (state.resolutionScale > minScale + 0.0001f) {
        state.resolutionScale =
            std::max(minScale, state.resolutionScale - std::max(0.f, config.scaleStep));
        changed = true;
      } else if (state.renderDistance > minDistance) {
        state.renderDistance =
            std::max(minDistance, state.renderDistance - std::max(1, config.distanceStep));
        changed = true;
      }
      if (changed) {
        state.lastChangeMs = nowMs;
        ++state.changeCount;
      }
      state.belowSinceMs = nowMs;
    }
  } else if (under) {
    state.belowSinceMs = 0;
    if (state.aboveSinceMs == 0) state.aboveSinceMs = nowMs;
    if (dwellElapsed && nowMs - state.aboveSinceMs >= config.restoreSustainMs) {
      if (state.resolutionScale < maxScale - 0.0001f) {
        state.resolutionScale =
            std::min(maxScale, state.resolutionScale + std::max(0.f, config.scaleStep));
        changed = true;
      } else if (state.renderDistance < maxDistance) {
        state.renderDistance =
            std::min(maxDistance, state.renderDistance + std::max(1, config.distanceStep));
        changed = true;
      }
      if (changed) {
        state.lastChangeMs = nowMs;
        ++state.changeCount;
      }
      state.aboveSinceMs = nowMs;
    }
  } else {
    // Inside the dead band neither timer may keep running, or a value that hovers just over the
    // restore threshold would eventually restore on accumulated time it did not earn.
    state.belowSinceMs = 0;
    state.aboveSinceMs = 0;
  }

  return {state.resolutionScale, state.renderDistance, state.effectsAllowed, changed};
}

} // namespace pl::runtime
