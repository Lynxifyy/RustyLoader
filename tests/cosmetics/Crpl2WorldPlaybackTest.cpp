/**
 * @file Crpl2WorldPlaybackTest.cpp
 * @brief Host test for the world half of the playback model.
 *
 * <p>Block deltas are cumulative up to the tick; the environment is the latest sample at or before
 * it; both count toward first/last tick; a malformed world segment fails the playback rather than
 * being skipped.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

}  // namespace

int main() {
  using namespace pl::replay;

  Crpl2ReadResult read;
  {
    Crpl2Segment packet;
    packet.type = Crpl2SegmentType::Timeline;
    packet.payload = EncodePacketRecord(3, 1, "StartGame", "x");
    read.segments.push_back(packet);

    for (const std::uint64_t tick : {2u, 7u}) {
      BlockChangeRecord block;
      block.tick = tick;
      block.x = static_cast<std::int32_t>(tick);
      Crpl2Segment segment;
      segment.type = Crpl2SegmentType::BlockChange;
      segment.payload = EncodeBlockChangeRecord(block);
      read.segments.push_back(segment);
    }
    for (const std::uint64_t tick : {1u, 5u}) {
      EnvironmentRecord environment;
      environment.tick = tick;
      environment.worldTime = static_cast<std::int32_t>(tick * 100);
      Crpl2Segment segment;
      segment.type = Crpl2SegmentType::Environment;
      segment.payload = EncodeEnvironmentRecord(environment);
      read.segments.push_back(segment);
    }
  }

  const Crpl2Playback playback(read);
  expect(playback.ok(), "the sample builds");
  expect(playback.blockChangeCount() == 2, "two block changes");
  expect(playback.environmentCount() == 2, "two environment samples");
  expect(playback.firstTick() == 1, "first tick covers the environment");
  expect(playback.lastTick() == 7, "last tick covers the block change");

  const WorldPlan atFour = playback.PlanWorld(4);
  expect(atFour.blockChanges.size() == 1, "one block change up to 4");
  expect(atFour.blockChanges[0].tick == 2, "the block change at 2 is included");
  expect(atFour.hasEnvironment, "an environment is available at 4");
  expect(atFour.environment.tick == 1 && atFour.environment.worldTime == 100,
         "the environment at 1 is the latest at 4");

  const WorldPlan atSix = playback.PlanWorld(6);
  expect(atSix.blockChanges.size() == 1, "still one block change up to 6");
  expect(atSix.environment.tick == 5, "the environment at 5 is the latest at 6");

  const WorldPlan atTen = playback.PlanWorld(10);
  expect(atTen.blockChanges.size() == 2, "both block changes up to 10");
  expect(atTen.blockChanges[1].tick == 7, "the block change at 7 is included");
  expect(atTen.environment.tick == 5, "the environment stays at 5");

  expect(playback.BlockChangesUpTo(0).empty(), "nothing before the first block change");

  Crpl2ReadResult malformed;
  Crpl2Segment bad;
  bad.type = Crpl2SegmentType::BlockChange;
  bad.payload = "short";
  malformed.segments.push_back(bad);
  const Crpl2Playback broken(malformed);
  expect(!broken.ok(), "a malformed block-change segment fails the playback");

  std::printf("Crpl2WorldPlaybackTest: %d checks passed\n", checks);
  return 0;
}
