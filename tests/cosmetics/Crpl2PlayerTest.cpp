/**
 * @file Crpl2PlayerTest.cpp
 * @brief Host test for the player driving a playback into a dispatcher.
 *
 * <p>The device dispatcher needs the game, so the ordering is tested here with a fake: Seek(T)
 * dispatches the handshake, the latest snapshot at or before T and the ordered events up to T, in
 * that order; PlayToEnd reaches the last tick; a refused packet stops the walk and reports why.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Player.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/PacketDispatcher.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

class RecordingDispatcher : public pl::replay::PacketDispatcher {
 public:
  bool Dispatch(const pl::replay::PlaybackPacket &packet, std::string &) override {
    names.push_back(packet.name);
    return true;
  }
  std::vector<std::string> names;
};

class FailingDispatcher : public pl::replay::PacketDispatcher {
 public:
  bool Dispatch(const pl::replay::PlaybackPacket &packet, std::string &error) override {
    if (packet.name == "LevelChunk") {
      error = "refused LevelChunk";
      return false;
    }
    return true;
  }
};

pl::replay::Crpl2ReadResult sample() {
  using namespace pl::replay;
  Crpl2ReadResult read;
  const auto add = [&read](Crpl2SegmentType type, std::uint64_t tick, std::uint32_t id,
                           std::string_view name) {
    Crpl2Segment segment;
    segment.type = type;
    segment.payload = EncodePacketRecord(tick, id, name, "x");
    read.segments.push_back(std::move(segment));
  };
  add(Crpl2SegmentType::ConfigEpoch, 1, 1, "StartGame");
  add(Crpl2SegmentType::Snapshot, 2, 2, "BiomeDefinitionList");
  add(Crpl2SegmentType::Snapshot, 5, 2, "BiomeDefinitionList");
  add(Crpl2SegmentType::Snapshot, 3, 3, "CraftingData");
  add(Crpl2SegmentType::Timeline, 3, 4, "PlayerAuthInput");
  add(Crpl2SegmentType::Timeline, 7, 5, "LevelChunk");
  return read;
}

}  // namespace

int main() {
  using namespace pl::replay;

  const Crpl2ReadResult read = sample();
  const Crpl2Playback playback(read);
  expect(playback.ok(), "the sample builds");

  RecordingDispatcher recorder;
  Crpl2Player player(playback, recorder);
  std::string seekError;
  expect(player.Seek(4, seekError), "seek to 4 dispatches");
  expect(recorder.names.size() == 4, "seek(4) dispatched four packets");
  expect(recorder.names[0] == "StartGame", "the handshake is first");
  expect(recorder.names[1] == "BiomeDefinitionList", "the snapshot is next");
  expect(recorder.names[2] == "CraftingData", "ordered state follows");
  expect(recorder.names[3] == "PlayerAuthInput", "the event follows");
  expect(player.position() == 4, "position is the seek target");

  std::string error;
  expect(player.PlayToEnd(error), "play to end dispatches");
  expect(recorder.names.size() == 9, "play-to-end appended the remaining five");
  expect(recorder.names.back() == "LevelChunk", "the last event is last");

  FailingDispatcher failing;
  Crpl2Player refusing(playback, failing);
  std::string refusal;
  expect(!refusing.Seek(10, refusal), "a refused packet stops the seek");
  expect(refusal == "refused LevelChunk", "the refusal reason is reported");

  std::printf("Crpl2PlayerTest: %d checks passed\n", checks);
  return 0;
}
