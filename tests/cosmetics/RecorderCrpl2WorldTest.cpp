/**
 * @file RecorderCrpl2WorldTest.cpp
 * @brief Host test that the recorder writes block-change and environment segments to the .crpl2 file.
 *
 * <p>Proves the wiring end to end: capture before Start is refused, a block change and an
 * environment sample land as their own segments at the current tick, the file still reads complete,
 * and the stats count them.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"
#include "pl/replay/ReplayRecorder.hpp"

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

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "crpl2-world-test";
  std::error_code filesystemError;
  std::filesystem::remove_all(dir, filesystemError);
  std::filesystem::create_directories(dir, filesystemError);
  expect(!filesystemError, "temp directory created");

  Recorder::Config config;
  config.worldName = "w";
  config.levelId = "l";
  config.directory = dir.string();
  Recorder recorder(config, [](std::string_view) { return true; });

  std::string error;
  expect(!recorder.CaptureBlockChange(BlockChangeRecord{}, error), "capture before start is refused");
  expect(recorder.Start(1000, error), "recording starts");
  expect(recorder.AdvanceTo(2, error), "tick advances to 2");

  BlockChangeRecord block;
  block.tick = 2;
  block.x = 1;
  block.y = 2;
  block.z = 3;
  block.layer = 0;
  block.blockHash = 42;
  block.flags = 1;
  expect(recorder.CaptureBlockChange(block, error), "block change captured");

  EnvironmentRecord environment;
  environment.tick = 2;
  environment.worldTime = 6000;
  environment.rainLevel = 0.1f;
  environment.rainTarget = 0.2f;
  environment.lightningLevel = 0.3f;
  environment.lightningTarget = 0.4f;
  expect(recorder.CaptureEnvironment(environment, error), "environment captured");

  const std::string crpl2Path = recorder.pendingCrpl2Path();
  expect(!crpl2Path.empty(), "a .crpl2 path was chosen");

  std::string outPath;
  expect(recorder.Stop(outPath, error), "recording stops");
  expect(std::filesystem::exists(outPath), "the .crpl file was written");
  expect(std::filesystem::exists(crpl2Path), "the .crpl2 file was written");

  Crpl2ReadResult read;
  expect(ReadCrpl2File(crpl2Path, read, error), "the .crpl2 file reads");
  expect(read.complete, "the .crpl2 file is complete");

  int blocks = 0;
  int environments = 0;
  for (const auto &segment : read.segments) {
    if (segment.type == Crpl2SegmentType::BlockChange) {
      BlockChangeRecord decoded;
      expect(DecodeBlockChangeRecord(segment.payload, decoded), "the block segment decodes");
      expect(decoded.tick == 2 && decoded.x == 1 && decoded.y == 2 && decoded.z == 3 &&
                 decoded.blockHash == 42 && decoded.flags == 1,
             "the block segment carries the record");
      ++blocks;
    } else if (segment.type == Crpl2SegmentType::Environment) {
      EnvironmentRecord decoded;
      expect(DecodeEnvironmentRecord(segment.payload, decoded), "the environment segment decodes");
      expect(decoded.tick == 2 && decoded.worldTime == 6000, "the environment segment carries the record");
      ++environments;
    }
  }
  expect(blocks == 1, "exactly one block segment");
  expect(environments == 1, "exactly one environment segment");

  const Recorder::Stats stats = recorder.stats();
  expect(stats.blockChanges == 1, "the stats count the block change");
  expect(stats.environments == 1, "the stats count the environment");

  std::printf("RecorderCrpl2WorldTest: %d checks passed\n", checks);
  return 0;
}
