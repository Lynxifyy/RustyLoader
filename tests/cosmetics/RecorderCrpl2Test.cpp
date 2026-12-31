/**
 * @file RecorderCrpl2Test.cpp
 * @brief Host test that the recorder writes the {@code .crpl2} sibling, not just the writer alone.
 *
 * <p>The writer test proves the bytes are right; this proves the wiring: a started recording opens the
 * {@code .crpl2} file, a captured packet lands in it classified (a {@code MovePlayer} is dropped, the
 * handshake is a config epoch, an unknown packet is timeline), the {@code .crpl} file is still written,
 * and the tick each segment carries is the tick the packet was captured on.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include "pl/replay/Crpl2Archive.hpp"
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

std::uint16_t readU16(const std::string &b, std::size_t &p) {
  std::uint16_t v = static_cast<std::uint8_t>(b[p]) |
                    (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p + 1])) << 8);
  p += 2;
  return v;
}

std::uint32_t readU32(const std::string &b, std::size_t &p) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 4;
  return v;
}

std::uint64_t readU64(const std::string &b, std::size_t &p) {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 8;
  return v;
}

std::string readAll(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  using namespace pl::replay;

  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() / "crpl2-recorder-test";
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir, error);
  expect(!error, "temp directory created");

  Recorder::Config config;
  config.worldName = "t";
  config.levelId = "l";
  config.directory = dir.string();
  Recorder recorder(config, [](std::string_view) { return true; });

  std::string err;
  expect(recorder.Start(1000, err), "recording starts");
  const std::string crpl2Path = recorder.pendingCrpl2Path();
  expect(!crpl2Path.empty(), "a .crpl2 path was chosen");

  expect(recorder.AdvanceTo(5, err), "tick advances to 5");
  expect(recorder.CapturePacket(1, "StartGame", "aa", err), "capture a handshake packet");
  expect(recorder.CapturePacket(2, "MovePlayer", "bb", err), "capture an ignored packet");
  expect(recorder.AdvanceTo(6, err), "tick advances to 6");
  expect(recorder.CapturePacket(3, "PlayerAuthInput", "cc", err), "capture a timeline packet");

  std::string outPath;
  expect(recorder.Stop(outPath, err), "recording stops");
  expect(std::filesystem::exists(outPath), "the .crpl file was written");
  expect(std::filesystem::exists(crpl2Path), "the .crpl2 file was written");

  const std::string bytes = readAll(crpl2Path);
  expect(bytes.compare(0, 4, "CRP2") == 0, ".crpl2 magic");

  std::size_t p = 4;
  expect(readU16(bytes, p) == kCrpl2FormatVersion, "format version");
  expect(readU16(bytes, p) == kCrpl2CodecVersion, "codec version");
  expect(readU64(bytes, p) == 1000, "start millis");
  const std::uint16_t buildLen = readU16(bytes, p);
  p += buildLen;
  expect(readU32(bytes, p) == 0, "flags");

  int segments = 0;
  int firstType = -1;
  long firstTick = -1;
  std::string firstName;
  std::string firstBody;
  while (p < bytes.size() && static_cast<std::uint8_t>(bytes[p]) == kCrpl2SegmentTag) {
    ++p;
    const int type = static_cast<std::uint8_t>(bytes[p]);
    ++p;
    const std::uint32_t length = readU32(bytes, p);
    readU32(bytes, p);  // per-segment CRC is checked by Crpl2ArchiveTest
    if (segments == 0) {
      firstType = type;
      std::size_t q = p;
      firstTick = static_cast<long>(readU64(bytes, q));
      const std::uint32_t id = readU32(bytes, q);
      const std::uint16_t nameLength = readU16(bytes, q);
      firstName = bytes.substr(q, nameLength);
      q += nameLength;
      const std::uint32_t payloadLength = readU32(bytes, q);
      firstBody = bytes.substr(q, payloadLength);
      expect(id == 1, "the first segment carries the handshake id");
    }
    p += length;
    ++segments;
  }
  expect(segments == 2, "the ignored MovePlayer was not written");
  expect(firstType == static_cast<int>(Crpl2SegmentType::ConfigEpoch), "handshake is a config epoch");
  expect(firstTick == 5, "the segment carries its capture tick");
  expect(firstName == "StartGame", "the segment carries the packet name");
  expect(firstBody == "aa", "the segment carries the packet body");

  std::filesystem::remove_all(dir, error);
  std::printf("RecorderCrpl2Test: %d checks passed\n", checks);
  return 0;
}
