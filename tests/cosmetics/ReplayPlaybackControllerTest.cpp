/**
 * @file ReplayPlaybackControllerTest.cpp
 * @brief Host test for the player wiring: packets go to the dispatcher, the world to the sink.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
#include "pl/replay/ReplayPlaybackController.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

class FakeDispatcher final : public pl::replay::PacketDispatcher {
 public:
  FakeDispatcher(std::vector<pl::replay::PlaybackPacket> *seen, int *failAt)
      : seen_(seen), failAt_(failAt) {}

  bool Dispatch(const pl::replay::PlaybackPacket &packet, std::string &error) override {
    ++count_;
    if (failAt_ != nullptr && *failAt_ == count_) {
      error = "refused";
      return false;
    }
    seen_->push_back(packet);
    return true;
  }

 private:
  std::vector<pl::replay::PlaybackPacket> *seen_;
  int *failAt_;
  int count_ = 0;
};

class FakeSink final : public pl::replay::WorldSink {
 public:
  bool SetBlock(std::int32_t, std::int32_t, std::int32_t, std::int8_t, std::int32_t,
                std::int8_t) override {
    ++blocks;
    return true;
  }
  bool SetEnvironment(std::int32_t, float, float, float, float) override { return true; }

  int blocks = 0;
};

pl::replay::Crpl2ReadResult SampleRead() {
  using namespace pl::replay;
  Crpl2ReadResult read;
  read.complete = true;
  for (std::uint64_t tick = 1; tick <= 3; ++tick) {
    Crpl2Segment packet;
    packet.type = Crpl2SegmentType::Timeline;
    packet.payload = EncodePacketRecord(tick, static_cast<std::uint32_t>(tick), "PlayerAuthInput", "p");
    read.segments.push_back(packet);
  }
  BlockChangeRecord block;
  block.tick = 2;
  Crpl2Segment blockSegment;
  blockSegment.type = Crpl2SegmentType::BlockChange;
  blockSegment.payload = EncodeBlockChangeRecord(block);
  read.segments.push_back(blockSegment);
  return read;
}

}  // namespace

int main() {
  using namespace pl::replay;

  const Crpl2Playback playback(SampleRead());
  expect(playback.ok(), "the sample playback is valid");

  {
    std::vector<PlaybackPacket> seen;
    auto sink = std::make_unique<FakeSink>();
    FakeSink *observed = sink.get();
    ReplayPlaybackController controller(playback, std::make_unique<FakeDispatcher>(&seen, nullptr),
                                        std::move(sink));

    std::string error;
    expect(controller.Show(2, error), "showing tick 2 succeeds");
    expect(seen.size() == 2, "the packets up to tick 2 are dispatched");
    expect(observed->blocks == 1, "the block change at tick 2 reaches the sink");
    expect(controller.lastWorld().blocksApplied == 1, "the applied world is reported");
    expect(controller.position() == 2, "the position is the shown tick");

    seen.clear();
    observed->blocks = 0;
    expect(controller.Show(1, error), "showing tick 1 succeeds");
    expect(seen.size() == 1, "only the packet at tick 1 is dispatched");
    expect(observed->blocks == 0, "no block change exists at tick 1");

    seen.clear();
    observed->blocks = 0;
    expect(controller.Show(3, error), "showing tick 3 succeeds");
    expect(seen.size() == 3, "every packet is dispatched");
    expect(observed->blocks == 1, "the one block change is applied once");
  }

  {
    std::vector<PlaybackPacket> seen;
    int failAt = 1;
    ReplayPlaybackController controller(playback, std::make_unique<FakeDispatcher>(&seen, &failAt),
                                        std::make_unique<RefusingWorldSink>());
    std::string error;
    expect(!controller.Show(1, error), "a refused packet stops the show");
    expect(error == "refused", "the refusal carries the dispatcher's error");
    expect(seen.empty(), "a refused packet is not counted as dispatched");
    expect(controller.lastWorld().blocksApplied == 0, "the world is not applied after a refusal");
  }

  {
    std::vector<PlaybackPacket> seen;
    auto sink = std::make_unique<FakeSink>();
    FakeSink *observed = sink.get();
    ReplayPlaybackController controller(playback, std::make_unique<FakeDispatcher>(&seen, nullptr),
                                        std::move(sink));
    std::string error;
    expect(controller.Show(2, error), "packets alone can show a tick");
    expect(observed->blocks == 1, "a working sink is still driven");
  }

  {
    std::vector<PlaybackPacket> seen;
    ReplayPlaybackController controller(playback, std::make_unique<FakeDispatcher>(&seen, nullptr),
                                        std::make_unique<RefusingWorldSink>());
    std::string error;
    expect(controller.Show(2, error), "a refusing sink does not stop packet playback");
    expect(controller.lastWorld().blocksApplied == 0, "a refusing sink applies nothing");
  }

  {
    std::string reason;
    expect(MakeReplayPlaybackController(playback, nullptr, std::make_unique<FakeSink>(), reason) ==
               nullptr,
           "a missing dispatcher refuses the controller");
    expect(reason.find("dispatcher") != std::string::npos, "the refusal names the dispatcher");

    reason.clear();
    std::vector<PlaybackPacket> seen;
    expect(MakeReplayPlaybackController(playback, std::make_unique<FakeDispatcher>(&seen, nullptr),
                                        nullptr, reason) == nullptr,
           "a missing sink refuses the controller");
    expect(reason.find("sink") != std::string::npos, "the refusal names the sink");

    reason.clear();
    Crpl2ReadResult broken;
    Crpl2Segment badSegment;
    badSegment.type = Crpl2SegmentType::Timeline;
    badSegment.payload = "x";
    broken.segments.push_back(badSegment);
    const Crpl2Playback bad(broken);
    expect(!bad.ok(), "the malformed playback is invalid");
    expect(MakeReplayPlaybackController(bad, std::make_unique<FakeDispatcher>(&seen, nullptr),
                                        std::make_unique<FakeSink>(), reason) == nullptr,
           "an invalid playback refuses the controller");

    reason.clear();
    auto good = MakeReplayPlaybackController(
        playback, std::make_unique<FakeDispatcher>(&seen, nullptr), std::make_unique<FakeSink>(),
        reason);
    expect(good != nullptr, "a complete controller is built");
    std::string error;
    expect(good->Show(3, error), "the built controller shows a tick");
  }

  std::printf("ReplayPlaybackControllerTest: %d checks passed\n", checks);
  return 0;
}
