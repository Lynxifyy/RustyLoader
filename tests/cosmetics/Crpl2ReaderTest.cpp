/**
 * @file Crpl2ReaderTest.cpp
 * @brief Host test for the .crpl2 reader: a valid file, a cut-off file, a corrupt segment, and a
 *        wrong magic.
 *
 * <p>The reader is the playback side's only input, so the two cases that matter are pinned here: a
 * file cut off mid-recording keeps its complete prefix (a crash must not lose the whole clip), and a
 * segment whose CRC fails stops the walk before the bad bytes reach the game.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "pl/replay/Crpl2Archive.hpp"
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

std::string readAll(const std::filesystem::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  using namespace pl::replay;

  const auto path = std::filesystem::temp_directory_path() / "crpl2-reader-test.crpl2";
  const std::string rec1 = EncodePacketRecord(1, 1, "StartGame", "aa");
  const std::string rec2 = EncodePacketRecord(2, 2, "PlayerAuthInput", "bb");
  {
    Crpl2Writer writer(path.string(), Crpl2Header{777, "1.26.60.4", 0});
    std::string error;
    expect(writer.Append(Crpl2SegmentType::ConfigEpoch, rec1, error), "append config");
    expect(writer.Append(Crpl2SegmentType::Timeline, rec2, error), "append timeline");
    expect(writer.Finish(error), "finish");
  }

  const std::string bytes = readAll(path);
  Crpl2ReadResult result;
  std::string error;
  expect(ReadCrpl2(bytes, result, error), "a valid file reads");
  expect(result.complete, "the valid file is complete");
  expect(result.segments.size() == 2, "two segments");
  expect(result.header.startUnixMillis == 777, "start millis");
  expect(result.header.buildId == "1.26.60.4", "build id");
  expect(result.segments[0].type == Crpl2SegmentType::ConfigEpoch, "first type");
  expect(result.segments[1].type == Crpl2SegmentType::Timeline, "second type");
  expect(result.segments[0].payload == rec1, "first payload");

  // Cut off the last byte: the footer is incomplete, every segment survives.
  Crpl2ReadResult cut;
  expect(ReadCrpl2(bytes.substr(0, bytes.size() - 1), cut, error),
         "a cut-off file is recoverable, not an error");
  expect(!cut.complete, "a cut-off file is not complete");
  expect(cut.segments.size() == 2, "every segment before the cut survives");

  // Corrupt the second segment's payload: the first survives, the bad one stops the walk.
  std::string corrupt = bytes;
  const std::size_t headerSize = 4 + 2 + 2 + 8 + 2 + 10 + 4;  // build id is 10 bytes
  const std::size_t secondPayload = headerSize + (10 + rec1.size()) + 10;
  corrupt[secondPayload] = static_cast<char>(corrupt[secondPayload] ^ 0xFF);
  Crpl2ReadResult corruptResult;
  expect(ReadCrpl2(corrupt, corruptResult, error), "a corrupt segment is recoverable");
  expect(corruptResult.hasCorrupt, "the corrupt segment is reported");
  expect(corruptResult.corruptIndex == 1, "the corruption is at index 1");
  expect(corruptResult.segments.size() == 1, "the segment before the corruption survives");

  // Wrong magic: not a replay at all.
  std::string wrong = bytes;
  wrong[0] = 'X';
  Crpl2ReadResult wrongResult;
  expect(!ReadCrpl2(wrong, wrongResult, error), "wrong magic is rejected");

  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  std::printf("Crpl2ReaderTest: %d checks passed\n", checks);
  return 0;
}
