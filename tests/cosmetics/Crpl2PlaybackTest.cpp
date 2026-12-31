/**
 * @file Crpl2PlaybackTest.cpp
 * @brief Host test for the playback model: what a seek to tick T dispatches.
 *
 * <p>Pins the three rules that make a replay show the right world: the handshake goes first, a
 * registry is dispatched in its latest form at or before the tick, and the ordered events up to the
 * tick follow. A future packet must not be dispatched, and an order-sensitive snapshot keeps its
 * place in the timeline rather than collapsing to the latest.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

const pl::replay::PlaybackPacket *findByName(const std::vector<pl::replay::PlaybackPacket> &plan,
                                             std::string_view name) {
  for (const auto &packet : plan) {
    if (packet.name == name) return &packet;
  }
  return nullptr;
}

}  // namespace

int main() {
  using namespace pl::replay;

  Crpl2ReadResult read;
  const auto add = [&read](Crpl2SegmentType type, std::uint64_t tick, std::uint32_t id,
                           std::string_view name, std::string_view body) {
    Crpl2Segment segment;
    segment.type = type;
    segment.payload = EncodePacketRecord(tick, id, name, body);
    read.segments.push_back(std::move(segment));
  };
  add(Crpl2SegmentType::ConfigEpoch, 1, 1, "StartGame", "g");
  add(Crpl2SegmentType::Snapshot, 2, 2, "BiomeDefinitionList", "b2");
  add(Crpl2SegmentType::Snapshot, 5, 2, "BiomeDefinitionList", "b5");
  add(Crpl2SegmentType::Snapshot, 3, 3, "CraftingData", "c3");  // order-sensitive
  add(Crpl2SegmentType::Timeline, 3, 4, "PlayerAuthInput", "a3");
  add(Crpl2SegmentType::Timeline, 7, 5, "LevelChunk", "l7");
  {
    BlockChangeRecord block;
    block.tick = 4;
    Crpl2Segment segment;
    segment.type = Crpl2SegmentType::BlockChange;
    segment.payload = EncodeBlockChangeRecord(block);
    read.segments.push_back(std::move(segment));
  }
  {
    EnvironmentRecord environment;
    environment.tick = 4;
    Crpl2Segment segment;
    segment.type = Crpl2SegmentType::Environment;
    segment.payload = EncodeEnvironmentRecord(environment);
    read.segments.push_back(std::move(segment));
  }

  const Crpl2Playback playback(read);
  expect(playback.ok(), "the playback model builds");
  expect(playback.packetCount() == 6, "six packets");
  expect(playback.blockChangeCount() == 1, "one block change");
  expect(playback.environmentCount() == 1, "one environment sample");
  expect(playback.firstTick() == 1, "first tick is the handshake");
  expect(playback.lastTick() == 7, "last tick is the final packet");

  const auto plan4 = playback.Plan(4);
  expect(plan4.size() == 4, "plan(4) has config + snapshot + two events");
  expect(!plan4.empty() && plan4[0].name == "StartGame", "the handshake goes first");
  const PlaybackPacket *biome4 = findByName(plan4, "BiomeDefinitionList");
  expect(biome4 != nullptr && biome4->tick == 2, "the latest snapshot at or before tick 4 is tick 2");
  expect(findByName(plan4, "LevelChunk") == nullptr, "a packet after the tick is not dispatched");
  expect(findByName(plan4, "CraftingData") != nullptr, "an order-sensitive snapshot is kept");

  const auto plan10 = playback.Plan(10);
  expect(plan10.size() == 5, "plan(10) has every packet");
  const PlaybackPacket *biome10 = findByName(plan10, "BiomeDefinitionList");
  expect(biome10 != nullptr && biome10->tick == 5, "the latest snapshot at or before tick 10 is tick 5");
  expect(findByName(plan10, "LevelChunk") != nullptr, "a packet within the tick is dispatched");

  Crpl2ReadResult malformed;
  Crpl2Segment bad;
  bad.type = Crpl2SegmentType::Timeline;
  bad.payload = "xx";
  malformed.segments.push_back(bad);
  const Crpl2Playback badPlayback(malformed);
  expect(!badPlayback.ok(), "a malformed packet segment fails the model");

  std::printf("Crpl2PlaybackTest: %d checks passed\n", checks);
  return 0;
}
