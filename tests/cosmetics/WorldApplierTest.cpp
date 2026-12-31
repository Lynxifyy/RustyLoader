/**
 * @file WorldApplierTest.cpp
 * @brief Host test for applying a WorldPlan: order, duplicate skip, failure handling, environment.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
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

struct BlockCall {
  std::int32_t x, y, z;
  std::int8_t layer;
  std::int32_t blockHash;
  std::int8_t flags;
};

struct FakeSink : pl::replay::WorldSink {
  std::vector<BlockCall> blocks;
  int attempts = 0;
  int failAt = -1;
  bool envCalled = false;
  std::int32_t worldTime = 0;
  float rainLevel = 0, rainTarget = 0, lightningLevel = 0, lightningTarget = 0;

  bool SetBlock(std::int32_t x, std::int32_t y, std::int32_t z, std::int8_t layer,
                std::int32_t blockHash, std::int8_t flags) override {
    const int index = attempts++;
    if (failAt >= 0 && index == failAt) return false;
    blocks.push_back({x, y, z, layer, blockHash, flags});
    return true;
  }

  bool SetEnvironment(std::int32_t time, float rain, float rainTargetValue, float lightning,
                      float lightningTargetValue) override {
    envCalled = true;
    worldTime = time;
    rainLevel = rain;
    rainTarget = rainTargetValue;
    lightningLevel = lightning;
    lightningTarget = lightningTargetValue;
    return true;
  }
};

void addBlock(pl::replay::WorldPlan &plan, std::int32_t x, std::int32_t y, std::int32_t z,
              std::int8_t layer, std::int32_t hash) {
  pl::replay::BlockChangeRecord block;
  block.x = x;
  block.y = y;
  block.z = z;
  block.layer = layer;
  block.blockHash = hash;
  plan.blockChanges.push_back(block);
}

}  // namespace

int main() {
  using namespace pl::replay;

  WorldPlan plan;
  addBlock(plan, 1, 2, 3, 0, 10);
  addBlock(plan, 1, 2, 3, 0, 10);  // repeats the last write: skipped
  addBlock(plan, 1, 2, 3, 0, 11);
  addBlock(plan, 4, 5, 6, 1, 20);
  plan.hasEnvironment = true;
  plan.environment.worldTime = 6000;
  plan.environment.rainLevel = 0.1f;
  plan.environment.rainTarget = 0.2f;
  plan.environment.lightningLevel = 0.3f;
  plan.environment.lightningTarget = 0.4f;

  FakeSink sink;
  const ApplyStats stats = ApplyWorld(plan, sink);
  expect(stats.blocksApplied == 3, "three blocks applied");
  expect(stats.blocksSkipped == 1, "the repeated write was skipped");
  expect(sink.blocks.size() == 3, "the sink saw three writes");
  expect(sink.blocks[0].blockHash == 10 && sink.blocks[1].blockHash == 11 &&
             sink.blocks[2].blockHash == 20,
         "the writes are in recorded order");
  expect(stats.environmentApplied && sink.envCalled, "the environment was applied once");
  expect(sink.worldTime == 6000 && sink.rainLevel == 0.1f && sink.lightningTarget == 0.4f,
         "the environment carries the record");

  WorldPlan retry;
  addBlock(retry, 1, 1, 1, 0, 5);
  addBlock(retry, 1, 1, 1, 0, 5);
  addBlock(retry, 1, 1, 1, 0, 5);
  FakeSink failing;
  failing.failAt = 0;
  const ApplyStats retryStats = ApplyWorld(retry, failing);
  expect(retryStats.blocksApplied == 1, "the retry after a failure applies once");
  expect(retryStats.blocksSkipped == 1, "the third repeats the second and is skipped");
  expect(failing.attempts == 2, "the failed write was attempted again");
  expect(failing.blocks.size() == 1, "the sink stored one write");

  WorldPlan noEnvironment;
  addBlock(noEnvironment, 7, 8, 9, 0, 1);
  FakeSink plain;
  const ApplyStats plainStats = ApplyWorld(noEnvironment, plain);
  expect(!plainStats.environmentApplied && !plain.envCalled, "no environment when the plan has none");

  Crpl2ReadResult read;
  {
    BlockChangeRecord block;
    block.tick = 2;
    block.x = 1;
    Crpl2Segment segment;
    segment.type = Crpl2SegmentType::BlockChange;
    segment.payload = EncodeBlockChangeRecord(block);
    read.segments.push_back(segment);

    EnvironmentRecord environment;
    environment.tick = 5;
    environment.worldTime = 12000;
    Crpl2Segment envSegment;
    envSegment.type = Crpl2SegmentType::Environment;
    envSegment.payload = EncodeEnvironmentRecord(environment);
    read.segments.push_back(envSegment);
  }
  const Crpl2Playback playback(read);
  expect(playback.ok(), "the playback builds");

  FakeSink early;
  const ApplyStats earlyStats = ApplyWorldAt(playback, 3, early);
  expect(earlyStats.blocksApplied == 1, "the block at 2 applies at 3");
  expect(!earlyStats.environmentApplied, "the environment at 5 is not applied at 3");

  FakeSink late;
  const ApplyStats lateStats = ApplyWorldAt(playback, 6, late);
  expect(lateStats.blocksApplied == 1, "the block still applies at 6");
  expect(lateStats.environmentApplied && late.worldTime == 12000, "the environment applies at 6");

  std::printf("WorldApplierTest: %d checks passed\n", checks);
  return 0;
}
