/**
 * @file WorldSeamTest.cpp
 * @brief Host test for the world seam: all-or-nothing resolution through a fake resolver.
 */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "pl/replay/WorldOffsets.hpp"
#include "pl/replay/WorldSeam.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

std::string gType;
std::string gModule;

std::uintptr_t FakeResolver(std::string_view type, std::size_t slot, std::string_view module) {
  gType.assign(type);
  gModule.assign(module);
  if (slot == 999) return 0;
  return 0x1000u + slot;
}

}  // namespace

int main() {
  using namespace pl::replay;

  WorldOffsets offsets;
  offsets.blockClass = "Level";
  offsets.setBlockSlot = 10;
  offsets.setTimeSlot = 20;
  offsets.getTimeSlot = 30;

  const WorldSeam seam = ResolveWorldSeamWith(&FakeResolver, offsets, "libminecraftpe.so");
  expect(seam.complete(), "a complete pack resolves");
  expect(seam.setBlock == 0x1000u + 10 && seam.setTime == 0x1000u + 20 &&
             seam.getTime == 0x1000u + 30,
         "each slot is resolved");
  expect(gType == "5Level", "the RTTI name is length-prefixed");
  expect(gModule == "libminecraftpe.so", "the module is passed through");

  WorldOffsets half;
  half.blockClass = "Level";
  half.setBlockSlot = 10;
  half.setTimeSlot = 0;
  half.getTimeSlot = 30;
  expect(!ResolveWorldSeamWith(&FakeResolver, half, "m").complete(),
         "an incomplete pack is refused");

  WorldOffsets unresolved;
  unresolved.blockClass = "Level";
  unresolved.setBlockSlot = 999;
  unresolved.setTimeSlot = 20;
  unresolved.getTimeSlot = 30;
  expect(!ResolveWorldSeamWith(&FakeResolver, unresolved, "m").complete(),
         "one unresolved slot zeroes the seam");

  expect(!ResolveWorldSeamWith(nullptr, offsets, "m").complete(), "a null resolver is refused");

  std::printf("WorldSeamTest: %d checks passed\n", checks);
  return 0;
}
