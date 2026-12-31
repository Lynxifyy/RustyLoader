/**
 * @file SeamWorldSinkTest.cpp
 * @brief Host test for the seam-backed world sink: it dispatches through real callbacks and refuses
 *        until the seam is complete, the signatures are verified and a level is supplied.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "pl/replay/SeamWorldSink.hpp"
#include "pl/replay/WorldApplier.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

struct Calls {
  int blocks = 0;
  std::int32_t lastX = 0;
  std::int32_t lastHash = 0;
  std::int32_t lastTime = -1;
  float lastRain = -1;
  void *lastLevel = nullptr;
} g;

bool FakeSetBlock(void *level, std::int32_t x, std::int32_t y, std::int32_t z, std::int8_t layer,
                  std::int32_t hash, std::int8_t flags) {
  ++g.blocks;
  g.lastX = x;
  g.lastHash = hash;
  g.lastLevel = level;
  return true;
}

void FakeSetTime(void *level, std::int32_t time) {
  g.lastTime = time;
  g.lastLevel = level;
}

void FakeSetWeather(void *level, float rain, float, float, float) {
  g.lastRain = rain;
  g.lastLevel = level;
}

pl::replay::WorldSeam FullSeam() {
  pl::replay::WorldSeam seam;
  seam.setBlock = reinterpret_cast<std::uintptr_t>(&FakeSetBlock);
  seam.setTime = reinterpret_cast<std::uintptr_t>(&FakeSetTime);
  seam.getTime = 0x1;  // never called by the sink; only its presence matters
  return seam;
}

pl::replay::WorldOffsets GoodOffsets() {
  pl::replay::WorldOffsets offsets;
  offsets.blockClass = "Level";
  offsets.setBlockSlot = 1;
  offsets.setTimeSlot = 2;
  offsets.getTimeSlot = 3;
  offsets.signaturesVerified = true;
  return offsets;
}

}  // namespace

int main() {
  using namespace pl::replay;

  const WorldSeam seam = FullSeam();
  const WorldOffsets offsets = GoodOffsets();
  void *const level = reinterpret_cast<void *>(0x1000);

  SeamWorldSink sink(seam, offsets, level, &FakeSetWeather);
  expect(sink.ready(), "ready when complete, verified and a level is present");
  expect(sink.SetBlock(1, 2, 3, 0, 42, 1), "SetBlock returns the callback result");
  expect(g.blocks == 1 && g.lastX == 1 && g.lastHash == 42 && g.lastLevel == level,
         "SetBlock dispatches to the callback with the level");
  expect(sink.SetEnvironment(6000, 0.1f, 0.2f, 0.3f, 0.4f), "SetEnvironment applies");
  expect(g.lastTime == 6000 && g.lastRain == 0.1f, "time and weather reach the callbacks");

  WorldOffsets unverified = offsets;
  unverified.signaturesVerified = false;
  SeamWorldSink refused(seam, unverified, level, &FakeSetWeather);
  expect(!refused.ready(), "unverified signatures are not ready");
  g.blocks = 0;
  expect(!refused.SetBlock(1, 2, 3, 0, 1, 0), "an unverified sink refuses the write");
  expect(g.blocks == 0, "no call reached the game");

  SeamWorldSink noLevel(seam, offsets, nullptr, &FakeSetWeather);
  expect(!noLevel.ready(), "no level is not ready");

  SeamWorldSink noWeather(seam, offsets, level, nullptr);
  expect(noWeather.ready(), "blocks still work without a weather setter");
  expect(!noWeather.SetEnvironment(1, 0, 0, 0, 0), "the environment refuses without a weather setter");

  expect(MakeSeamWorldSink(seam, offsets, level, &FakeSetWeather) != nullptr,
         "the factory returns a ready sink");
  expect(MakeSeamWorldSink(seam, unverified, level, &FakeSetWeather) == nullptr,
         "the factory refuses an unverified sink");

  WorldPlan plan;
  BlockChangeRecord first;
  first.x = 1;
  first.blockHash = 7;
  plan.blockChanges.push_back(first);
  BlockChangeRecord second;
  second.x = 2;
  second.blockHash = 8;
  plan.blockChanges.push_back(second);
  plan.hasEnvironment = true;
  plan.environment.worldTime = 100;
  plan.environment.rainLevel = 0.5f;

  g.blocks = 0;
  g.lastTime = -1;
  const ApplyStats stats = ApplyWorld(plan, sink);
  expect(stats.blocksApplied == 2 && g.blocks == 2, "ApplyWorld drives the seam sink");
  expect(stats.environmentApplied && g.lastTime == 100, "the environment is applied through the sink");

  std::printf("SeamWorldSinkTest: %d checks passed\n", checks);
  return 0;
}
