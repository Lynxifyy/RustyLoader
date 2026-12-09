/**
 * @file FrameCallCounterTest.cpp
 * @brief Pins the per-frame call rule that feeds {@code callsThisFrame}.
 *
 * The render entry runs once per rendered player model, so several calls land inside one frame. The
 * present-hook path used to reset the count to 1 on every call, which made the documented
 * "callsThisFrame > 1 means non-local players were drawn" reading impossible to observe. The rule
 * is pinned here: a frame-starting call begins at 1, and later calls in the frame increment.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "pl/render/FrameCallCounter.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

} // namespace

int main() {
  pl::render::FrameCallCounter counter;

  expect(counter.callsThisFrame() == 0, "no calls before the first frame");
  expect(counter.totalFrames() == 0, "no frames before the first call");

  expect(counter.onCall(true) == 1, "first call of a frame counts one");
  expect(counter.onCall(false) == 2, "a second model in the same frame counts two");
  expect(counter.onCall(false) == 3, "a third model in the same frame counts three");
  expect(counter.totalFrames() == 1, "one frame so far");

  expect(counter.onCall(true) == 1, "a new frame resets the per-frame count");
  expect(counter.totalFrames() == 2, "two frames so far");

  // The bug: with the present hook live the second call of a frame reset the count to 1. A caller
  // that stores this value must read 2 here, not 1.
  expect(counter.onCall(false) == 2, "same-frame call does not reset the count");

  counter.reset();
  expect(counter.callsThisFrame() == 0, "reset clears the per-frame count");
  expect(counter.totalFrames() == 0, "reset clears the frame count");

  std::printf("FrameCallCounterTest: %d checks passed\n", checks);
  return 0;
}
