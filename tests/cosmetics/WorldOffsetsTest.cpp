/**
 * @file WorldOffsetsTest.cpp
 * @brief Host test for the world-offsets pack parser.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "pl/replay/WorldOffsets.hpp"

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

  const char *good =
      R"({"build":"1.26.60.4","module":"libminecraftpe.so","blockClass":"Level",)"
      R"("setBlockSlot":123,"setTimeSlot":45,"getTimeSlot":46,"signaturesVerified":true})";
  WorldOffsets offsets;
  std::string error;
  expect(ParseWorldOffsetsJson(good, offsets, error), "a complete pack parses");
  expect(offsets.build == "1.26.60.4" && offsets.module == "libminecraftpe.so" &&
             offsets.blockClass == "Level",
         "the strings round-trip");
  expect(offsets.setBlockSlot == 123 && offsets.setTimeSlot == 45 && offsets.getTimeSlot == 46,
         "the slots round-trip");
  expect(offsets.signaturesVerified, "the signature flag round-trips");
  expect(offsets.valid(), "the pack is valid");

  WorldOffsets bad;
  expect(!ParseWorldOffsetsJson(
             R"({"blockClass":"Level","setBlockSlot":1,"setTimeSlot":2})", bad, error),
         "a missing slot is refused");
  expect(!ParseWorldOffsetsJson(
             R"({"blockClass":"Level","setBlockSlot":0,"setTimeSlot":2,"getTimeSlot":3})", bad,
             error),
         "a zero slot is refused");
  expect(!ParseWorldOffsetsJson("not json", bad, error), "a non-object is refused");
  expect(!ParseWorldOffsetsJson(R"({"blockClass":"","setBlockSlot":1,"setTimeSlot":2,"getTimeSlot":3})",
                                bad, error),
         "an empty class is refused");

  expect(ItaniumTypeName("Level") == "5Level", "the RTTI name is length-prefixed");

  std::printf("WorldOffsetsTest: %d checks passed\n", checks);
  return 0;
}
