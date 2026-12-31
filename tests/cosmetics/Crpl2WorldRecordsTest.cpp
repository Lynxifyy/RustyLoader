/**
 * @file Crpl2WorldRecordsTest.cpp
 * @brief Host test for the block-change and environment record codecs.
 *
 * <p>Pins the byte layout the launcher's Crpl2PacketRecorder writes: 26 and 28 bytes, little-endian,
 * with the fields in the documented order, and a short payload refused.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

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

unsigned char byte(const std::string &s, std::size_t i) {
  return static_cast<unsigned char>(s[i]);
}

}  // namespace

int main() {
  using namespace pl::replay;

  BlockChangeRecord block;
  block.tick = 1;
  block.x = 2;
  block.y = 3;
  block.z = 4;
  block.layer = 5;
  block.blockHash = 0x0A0B0C0D;
  block.flags = 6;
  const std::string encodedBlock = EncodeBlockChangeRecord(block);
  expect(encodedBlock.size() == kBlockChangeRecordSize, "block change is 26 bytes");
  expect(byte(encodedBlock, 0) == 1, "tick is little-endian at offset 0");
  expect(byte(encodedBlock, 8) == 2, "x follows the tick");
  expect(byte(encodedBlock, 12) == 3, "y follows x");
  expect(byte(encodedBlock, 16) == 4, "z follows y");
  expect(byte(encodedBlock, 20) == 5, "layer is one byte after z");
  expect(byte(encodedBlock, 21) == 0x0D, "blockHash starts after layer");
  expect(byte(encodedBlock, 25) == 6, "flags is the last byte");

  BlockChangeRecord decodedBlock;
  expect(DecodeBlockChangeRecord(encodedBlock, decodedBlock), "block change decodes");
  expect(decodedBlock.tick == 1 && decodedBlock.x == 2 && decodedBlock.y == 3 && decodedBlock.z == 4 &&
             decodedBlock.layer == 5 && decodedBlock.blockHash == 0x0A0B0C0D && decodedBlock.flags == 6,
         "block change round-trips");
  expect(!DecodeBlockChangeRecord(encodedBlock.substr(0, 25), decodedBlock), "a short block is refused");

  EnvironmentRecord environment;
  environment.tick = 9;
  environment.worldTime = 6000;
  environment.rainLevel = 0.25f;
  environment.rainTarget = 0.5f;
  environment.lightningLevel = 0.75f;
  environment.lightningTarget = 1.0f;
  const std::string encodedEnvironment = EncodeEnvironmentRecord(environment);
  expect(encodedEnvironment.size() == kEnvironmentRecordSize, "environment is 28 bytes");
  expect(byte(encodedEnvironment, 8) == 0x70, "worldTime low byte (6000 = 0x1770)");

  EnvironmentRecord decodedEnvironment;
  expect(DecodeEnvironmentRecord(encodedEnvironment, decodedEnvironment), "environment decodes");
  expect(decodedEnvironment.tick == 9 && decodedEnvironment.worldTime == 6000, "environment ints round-trip");
  expect(std::fabs(decodedEnvironment.rainLevel - 0.25f) < 1e-6f &&
             std::fabs(decodedEnvironment.rainTarget - 0.5f) < 1e-6f &&
             std::fabs(decodedEnvironment.lightningLevel - 0.75f) < 1e-6f &&
             std::fabs(decodedEnvironment.lightningTarget - 1.0f) < 1e-6f,
         "environment floats round-trip");
  expect(!DecodeEnvironmentRecord(encodedEnvironment.substr(0, 27), decodedEnvironment),
         "a short environment is refused");

  std::printf("Crpl2WorldRecordsTest: %d checks passed\n", checks);
  return 0;
}
