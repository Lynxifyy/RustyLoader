/**
 * @file Crpl2ArchiveTest.cpp
 * @brief Host test for the {@code .crpl2} writer: framing, CRC, and the footer.
 *
 * <p>The format is only useful if the launcher's reader accepts what the recorder wrote, so this
 * parses the writer's own output with an independent reader (its own little-endian helpers and its
 * own CRC) and checks every field: magic, versions, build id, each segment's tag/type/length/CRC, and
 * the footer's tag, count and CRC. A framing drift here is exactly what would make a recording
 * unreadable on the device.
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

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

std::uint32_t crc32(std::string_view bytes) {
  std::uint32_t c = 0xFFFFFFFFu;
  for (unsigned char b : bytes) {
    c ^= b;
    for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
  }
  return c ^ 0xFFFFFFFFu;
}

std::uint16_t readU16(const std::string &b, std::size_t &p) {
  std::uint16_t v = static_cast<std::uint8_t>(b[p]) |
                    (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p + 1])) << 8);
  p += 2;
  return v;
}

std::uint32_t readU32(const std::string &b, std::size_t &p) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  }
  p += 4;
  return v;
}

std::uint64_t readU64(const std::string &b, std::size_t &p) {
  std::uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  }
  p += 8;
  return v;
}

}  // namespace

int main() {
  using namespace pl::replay;

  // Classification: the noise is dropped, the handshake is a config epoch, registries are snapshots,
  // an unknown packet stays timeline data.
  expect(!ClassifyPacketForReplay("MovePlayer").has_value(), "MovePlayer is ignored");
  expect(!ClassifyPacketForReplay("InventoryContent").has_value(), "container UI is ignored");
  expect(ClassifyPacketForReplay("StartGame") == Crpl2SegmentType::ConfigEpoch,
         "StartGame is a config epoch");
  expect(ClassifyPacketForReplay("BiomeDefinitionList") == Crpl2SegmentType::Snapshot,
         "a registry is a snapshot");
  expect(ClassifyPacketForReplay("PlayerAuthInput") == Crpl2SegmentType::Timeline,
         "an unknown packet is timeline");

  // Record encoding: tick u64 | id u32 | nameLen u16 | name | payloadLen u32 | payload.
  const std::string record = EncodePacketRecord(42, 7, "StartGame", std::string("\x01\x02", 2));
  expect(record.size() == 8 + 4 + 2 + 9 + 4 + 2, "record length matches its fields");
  {
    std::size_t p = 0;
    expect(readU64(record, p) == 42, "record tick");
    expect(readU32(record, p) == 7, "record id");
    expect(readU16(record, p) == 9, "record name length");
    expect(record.compare(p, 9, "StartGame") == 0, "record name");
    p += 9;
    expect(readU32(record, p) == 2, "record payload length");
    expect(record.compare(p, 2, std::string("\x01\x02", 2)) == 0, "record payload");
  }

  // Write three segments and a footer, then parse the file back.
  const auto path = std::filesystem::temp_directory_path() / "crpl2-archive-test.crpl2";
  {
    Crpl2Writer writer(path.string(), Crpl2Header{1234, "1.26.60.4", 0});
    expect(writer.ok(), "writer opens and writes its header");
    std::string error;
    expect(writer.Append(Crpl2SegmentType::ConfigEpoch,
                         EncodePacketRecord(1, 1, "StartGame", "aa"), error),
           "append a config segment");
    expect(writer.Append(Crpl2SegmentType::Snapshot,
                         EncodePacketRecord(2, 2, "BiomeDefinitionList", "bb"), error),
           "append a snapshot segment");
    expect(writer.Append(Crpl2SegmentType::Timeline,
                         EncodePacketRecord(3, 3, "PlayerAuthInput", "cc"), error),
           "append a timeline segment");
    expect(writer.Finish(error), "finish writes the footer");
  }

  std::ifstream in(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  expect(bytes.size() > 4, "the file has content");
  expect(bytes.compare(0, 4, "CRP2") == 0, "magic is CRP2");

  std::size_t p = 4;
  expect(readU16(bytes, p) == kCrpl2FormatVersion, "format version");
  expect(readU16(bytes, p) == kCrpl2CodecVersion, "codec version");
  expect(readU64(bytes, p) == 1234, "start millis");
  const std::uint16_t buildLen = readU16(bytes, p);
  expect(bytes.compare(p, buildLen, "1.26.60.4") == 0, "build id");
  p += buildLen;
  expect(readU32(bytes, p) == 0, "flags");

  int segments = 0;
  while (p < bytes.size() && static_cast<std::uint8_t>(bytes[p]) == kCrpl2SegmentTag) {
    ++p;
    const auto type = static_cast<std::uint8_t>(bytes[p]);
    ++p;
    const std::uint32_t length = readU32(bytes, p);
    const std::uint32_t storedCrc = readU32(bytes, p);
    expect(length <= bytes.size() - p, "segment length fits the file");
    expect(storedCrc == crc32(std::string_view(bytes.data() + p, length)), "segment CRC matches");
    expect(type >= 1 && type <= 8, "segment type is in range");
    p += length;
    ++segments;
  }
  expect(segments == 3, "three segments were written");

  expect(p < bytes.size() && static_cast<std::uint8_t>(bytes[p]) == kCrpl2FooterTag,
         "footer tag present");
  ++p;
  expect(bytes.compare(p, 3, "IDX") == 0, "footer marker");
  const std::size_t crcBody = p;  // "IDX" + count, the 7 bytes the footer CRC covers
  p += 3;
  const std::uint32_t count = readU32(bytes, p);
  expect(count == 3, "footer count matches the segments");
  const std::uint32_t footerCrc = readU32(bytes, p);
  expect(footerCrc == crc32(std::string_view(bytes.data() + crcBody, 7)), "footer CRC matches");
  expect(p == bytes.size(), "the file ends after the footer");

  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  std::printf("Crpl2ArchiveTest: %d checks passed\n", checks);
  return 0;
}
