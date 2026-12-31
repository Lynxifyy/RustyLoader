/**
 * @file ReplayUiModelTest.cpp
 * @brief Host test for the Replay tab's model: load, inspect, seek clamp, transport, labels.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "pl/replay/Crpl2Archive.hpp"
#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
#include "pl/replay/ReplayUiModel.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

pl::replay::Crpl2ReadResult SampleRead() {
  using namespace pl::replay;
  Crpl2ReadResult read;
  read.complete = true;

  Crpl2Segment config;
  config.type = Crpl2SegmentType::ConfigEpoch;
  config.payload = EncodePacketRecord(1, 1, "StartGame", "g");
  read.segments.push_back(config);

  Crpl2Segment snapshot;
  snapshot.type = Crpl2SegmentType::Snapshot;
  snapshot.payload = EncodePacketRecord(1, 2, "BiomeDefinitionList", "b");
  read.segments.push_back(snapshot);

  BlockChangeRecord block;
  block.tick = 2;
  Crpl2Segment blockSegment;
  blockSegment.type = Crpl2SegmentType::BlockChange;
  blockSegment.payload = EncodeBlockChangeRecord(block);
  read.segments.push_back(blockSegment);

  EnvironmentRecord environment;
  environment.tick = 3;
  Crpl2Segment envSegment;
  envSegment.type = Crpl2SegmentType::Environment;
  envSegment.payload = EncodeEnvironmentRecord(environment);
  read.segments.push_back(envSegment);

  Crpl2Segment timeline;
  timeline.type = Crpl2SegmentType::Timeline;
  timeline.payload = EncodePacketRecord(5, 4, "PlayerAuthInput", "a");
  read.segments.push_back(timeline);
  return read;
}

}  // namespace

int main() {
  using namespace pl::replay;

  ReplayUiModel model;
  std::string error;
  expect(model.LoadFromResult("a.crpl2", SampleRead(), error), "a sample recording loads");
  expect(model.loaded(), "the model reports loaded");
  expect(model.info().name == "a.crpl2", "the name is kept");
  expect(model.info().blockChanges == 1 && model.info().environments == 1,
         "the world records are counted");
  expect(model.info().firstTick == 1 && model.info().lastTick == 5, "the tick range is read");
  expect(model.info().complete, "the clean-close flag is carried");
  expect(model.position() == 1, "the position starts at the first tick");
  expect(model.state() == ReplayUiState::Idle, "the state starts idle");

  expect(model.Seek(0) == 1, "a seek below the range clamps to the first tick");
  expect(model.Seek(99) == 5, "a seek above the range clamps to the last tick");
  expect(model.Seek(3) == 3, "a seek inside the range lands on the tick");

  model.Play();
  expect(model.state() == ReplayUiState::Playing, "play starts playback");
  expect(model.Advance(1) == 4, "advancing moves the position");
  expect(model.Advance(10) == 5, "advancing stops at the last tick");
  expect(model.state() == ReplayUiState::Finished, "reaching the end finishes");
  expect(model.Advance(5) == 5, "a finished replay does not advance further");

  model.Play();
  expect(model.state() == ReplayUiState::Playing && model.position() == 1,
         "playing a finished replay restarts at the first tick");
  model.Pause();
  expect(model.state() == ReplayUiState::Paused, "pause stops the clock");
  expect(model.Advance(3) == 1, "a paused replay does not advance");
  model.Stop();
  expect(model.state() == ReplayUiState::Idle && model.position() == 1,
         "stop returns to the first tick");

  expect(ReplayUiModel::FormatTicks(0) == "0:00", "0 ticks is 0:00");
  expect(ReplayUiModel::FormatTicks(20) == "0:01", "20 ticks is 0:01");
  expect(ReplayUiModel::FormatTicks(1200) == "1:00", "1200 ticks is 1:00");
  expect(model.StatusText().rfind("Idle", 0) == 0, "the status starts with the state");
  expect(model.MetadataText().find("ticks 1-5") != std::string::npos,
         "the metadata names the tick range");

  Crpl2ReadResult corrupt;
  Crpl2Segment bad;
  bad.type = Crpl2SegmentType::Timeline;
  bad.payload = "x";
  corrupt.segments.push_back(bad);
  ReplayUiModel refused;
  expect(!refused.LoadFromResult("bad.crpl2", corrupt, error), "a corrupt recording is refused");
  expect(!refused.loaded() && !error.empty(), "the refusal keeps an error");
  expect(refused.StatusText() == error, "the status shows the error");

  const std::string path = "/tmp/pl_replay_ui_model_test.crpl2";
  Crpl2Header header;
  header.buildId = "test";
  Crpl2Writer writer(path, header);
  expect(writer.ok(), "the writer opens");
  std::string writeError;
  expect(writer.Append(Crpl2SegmentType::Timeline, EncodePacketRecord(5, 1, "PlayerAuthInput", "a"),
                       writeError),
         "the writer appends a segment");
  expect(writer.Finish(writeError), "the writer finishes");

  std::ifstream in(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  ReplayUiModel fromBytes;
  expect(fromBytes.Load("file.crpl2", bytes, error), "a written container loads from bytes");
  expect(fromBytes.info().lastTick == 5, "the written container's last tick is read");
  std::remove(path.c_str());

  ReplayUiModel unreadable;
  unreadable.SetError("x.crpl2", "Could not read the file");
  expect(!unreadable.loaded() && unreadable.StatusText() == "Could not read the file",
         "an unreadable file shows its error");

  // The playback hook is the game side: seeking and advancing call it; a refusal pauses and shows.
  std::vector<std::uint64_t> shown;
  model.SetPlaybackHook([&](std::uint64_t tick, std::string &) {
    shown.push_back(tick);
    return true;
  });
  model.Seek(3);
  expect(!shown.empty() && shown.back() == 3, "a seek shows the tick through the hook");
  model.Play();
  model.Advance(1);
  expect(shown.back() == 4, "advancing shows the new tick through the hook");
  model.SetPlaybackHook([](std::uint64_t, std::string &error) {
    error = "The game refused";
    return false;
  });
  model.Seek(2);
  expect(model.state() == ReplayUiState::Paused, "a refused show pauses");
  expect(model.lastError() == "The game refused", "the refusal keeps its error");
  expect(model.StatusText().find("The game refused") != std::string::npos,
         "the status shows the refusal");

  model.Close();
  expect(!model.loaded(), "close unloads the model");

  std::printf("ReplayUiModelTest: %d checks passed\n", checks);
  return 0;
}
