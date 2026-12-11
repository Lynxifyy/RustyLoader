/**
 * @file AdaptiveRenderBudgetTest.cpp
 * @brief Pins the adaptive-budget rule against the same sequences as the Rust reference.
 */

#include <cmath>
#include <cstdio>

#include "pl/runtime/AdaptiveRenderBudget.hpp"

namespace {

int gChecks = 0;

void expect(bool condition, const char *what) {
  ++gChecks;
  if (!condition) {
    std::printf("FAIL %s\n", what);
  }
}

pl::runtime::AdaptiveBudgetConfig TestConfig() {
  pl::runtime::AdaptiveBudgetConfig config;
  config.targetFps = 60;
  config.minScale = 0.5f;
  config.maxScale = 1.0f;
  config.scaleStep = 0.1f;
  config.minDistance = 4;
  config.maxDistance = 12;
  config.distanceStep = 1;
  config.dropSustainMs = 1000;
  config.restoreSustainMs = 10000;
  config.minDwellMs = 0;
  config.sampleWindow = 1;
  return config;
}

bool Near(float a, float b) { return std::fabs(a - b) < 0.001f; }

} // namespace

int main() {
  using pl::runtime::AdaptiveBudgetState;
  using pl::runtime::StepAdaptiveBudget;

  {
    AdaptiveBudgetState state;
    const auto decision = StepAdaptiveBudget(TestConfig(), state, 16.f, 0);
    expect(Near(decision.resolutionScale, 1.f), "starts at full scale");
    expect(decision.renderDistance == 12, "starts at max distance");
    expect(decision.effectsAllowed, "starts with effects allowed");
  }

  {
    AdaptiveBudgetState state;
    const auto config = TestConfig();
    StepAdaptiveBudget(config, state, 16.f, 0);
    const auto decision = StepAdaptiveBudget(config, state, 40.f, 100);
    expect(!decision.effectsAllowed, "one over-budget frame sheds the extra pass");
  }

  {
    AdaptiveBudgetState state;
    const auto config = TestConfig();
    StepAdaptiveBudget(config, state, 16.f, 0);
    StepAdaptiveBudget(config, state, 40.f, 100);
    const auto decision = StepAdaptiveBudget(config, state, 40.f, 1100);
    expect(decision.resolutionScale < 1.f, "a sustained dip lowers scale first");
    expect(decision.renderDistance == 12, "distance is untouched while scale can move");
  }

  {
    AdaptiveBudgetState state;
    auto config = TestConfig();
    config.minScale = 0.9f;
    StepAdaptiveBudget(config, state, 16.f, 0);
    StepAdaptiveBudget(config, state, 40.f, 100);
    const auto first = StepAdaptiveBudget(config, state, 40.f, 1100);
    expect(Near(first.resolutionScale, 0.9f), "scale reaches its floor");
    expect(first.renderDistance == 12, "one lever moves per accepted change");
    const auto second = StepAdaptiveBudget(config, state, 40.f, 2100);
    expect(second.renderDistance == 11, "distance moves once scale is at its floor");
  }

  {
    AdaptiveBudgetState state;
    const auto config = TestConfig();
    StepAdaptiveBudget(config, state, 16.f, 0);
    StepAdaptiveBudget(config, state, 40.f, 100);
    StepAdaptiveBudget(config, state, 40.f, 1100);
    const auto early = StepAdaptiveBudget(config, state, 10.f, 1200);
    expect(early.resolutionScale < 1.f, "a single good frame does not restore");
    const auto late = StepAdaptiveBudget(config, state, 10.f, 11200);
    expect(late.resolutionScale > early.resolutionScale, "sustained recovery restores one step");
  }

  {
    AdaptiveBudgetState state;
    const auto config = TestConfig();
    StepAdaptiveBudget(config, state, 16.f, 0);
    const auto decision = StepAdaptiveBudget(config, state, 900.f, 100);
    expect(decision.effectsAllowed, "a load-screen pause is not a rendering cost");
    expect(Near(decision.resolutionScale, 1.f), "a load-screen pause does not lower quality");
  }

  {
    AdaptiveBudgetState state;
    auto config = TestConfig();
    config.minScale = 0.9f;
    StepAdaptiveBudget(config, state, 16.f, 0);
    StepAdaptiveBudget(config, state, 40.f, 100);
    StepAdaptiveBudget(config, state, 40.f, 1100);
    for (long long now = 1200; now < 20000; now += 100) {
      StepAdaptiveBudget(config, state, 14.f, now);
    }
    expect(Near(state.resolutionScale, 0.9f), "the dead band does not bank restore time");
  }

  std::printf("AdaptiveRenderBudgetTest: %d checks passed\n", gChecks);
  return 0;
}
