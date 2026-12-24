/**
 * @file BoneProbeTest.cpp
 * @brief Host unit tests for the vtable-anchored bone locator.
 *
 * The scan is the first rung of the offset ladder: before any field is guessed it must answer "are
 * there live bone objects in this process, and what are they called". A false positive here would
 * send every later offset down the wrong object, so the negative cases (misaligned word, binary
 * name, exhausted hit budget) are pinned as tightly as the positive one.
 *
 * The process walker is exercised too: `/proc/self/maps` and `process_vm_readv` behave the same on
 * the build host as on Android, so the whole path is covered without a device.
 */

#include "pl/cosmetics/BoneProbe.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

using namespace pl::cosmetics;

namespace {

constexpr std::uint64_t kFakeBoneVtable = 0x51f3a7c9d2e4b608ULL;
constexpr std::uint64_t kFakeHierarchyVtable = 0x0badc0de12345678ULL;

int gChecks = 0;

void check(bool condition, const char *message) {
  ++gChecks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    assert(condition);
  }
}

/** @brief Plant a bone element at @p element: vtable, name, index. */
void PlantBone(std::uint8_t *element, const char *name, std::int32_t index) {
  std::memcpy(element, &kFakeBoneVtable, sizeof(kFakeBoneVtable));
  std::memcpy(element + kBoneNameOffset, name, std::strlen(name) + 1);
  std::memcpy(element + kBoneIndexOffset, &index, sizeof(index));
}

BoneProbeConfig Config() {
  BoneProbeConfig config;
  config.boneVtable = kFakeBoneVtable;
  config.hierarchyVtable = kFakeHierarchyVtable;
  return config;
}

void testFindsOneBone() {
  std::uint8_t region[0x200] = {};
  std::memcpy(region + 0x30, &kFakeHierarchyVtable, sizeof(kFakeHierarchyVtable));
  PlantBone(region + 0x40, "head", 3);

  BoneProbeReport report;
  const std::size_t found = ScanRegionForBones(region, sizeof(region),
                                               reinterpret_cast<std::uintptr_t>(region), Config(),
                                               report);
  check(found == 1, "one planted bone is found");
  check(report.hits == 1, "the report counts it");
  check(std::strcmp(report.bones[0].name, "head") == 0, "the name is read from +0x08");
  check(report.bones[0].index == 3, "the index is read from +0x3c");
  check(report.bones[0].hierarchyResolved, "element 0 resolves the hierarchy 0x10 earlier");
  check(report.bones[0].address == reinterpret_cast<std::uintptr_t>(region) + 0x40,
        "the hit carries the real address");
}

void testIgnoresMisalignedWord() {
  std::uint8_t region[0x200] = {};
  // Same content, but the vtable word starts at 0x44: a real element is 8-byte aligned, and reading
  // a misaligned word would mean the pointer is not a vtable at all.
  PlantBone(region + 0x44, "head", 0);
  BoneProbeReport report;
  check(ScanRegionForBones(region, sizeof(region), reinterpret_cast<std::uintptr_t>(region),
                           Config(), report) == 0,
        "a misaligned vtable word is not a bone");
}

void testRejectsBinaryName() {
  std::uint8_t region[0x200] = {};
  PlantBone(region + 0x40, "head", 0);
  // The long-string form stores a pointer where the short form stores characters; a vtable constant
  // that appears in ordinary data looks like this, and must not be reported as a bone.
  const std::uint64_t pointerLooking = 0x00007f3a1b2c3d4eULL;
  std::memcpy(region + 0x40 + kBoneNameOffset, &pointerLooking, sizeof(pointerLooking));
  BoneProbeReport report;
  check(ScanRegionForBones(region, sizeof(region), reinterpret_cast<std::uintptr_t>(region),
                           Config(), report) == 0,
        "a non-printable name is not a bone");
}

void testHitBudget() {
  std::uint8_t region[0x200] = {};
  PlantBone(region + 0x40, "head", 0);
  PlantBone(region + 0x80, "torso", 1);
  BoneProbeConfig config = Config();
  config.maxHits = 1;
  BoneProbeReport report;
  check(ScanRegionForBones(region, sizeof(region), reinterpret_cast<std::uintptr_t>(region),
                           config, report) == 1,
        "the hit budget is honoured");
  check(report.truncated, "stopping early is reported, not hidden");
}

void testNameValidation() {
  check(LooksLikeBoneName("head", 4), "a bone name is printable");
  check(LooksLikeBoneName("leftArm", 7), "a longer bone name is printable");
  check(!LooksLikeBoneName("", 0), "an empty name is refused");
  check(!LooksLikeBoneName("a", 1), "a one-character name is refused");
  check(!LooksLikeBoneName("\x01\x02", 2), "binary is refused");
  check(LooksLikeBoneName("he\0ad", 5), "the terminator ends the name");
}

void testProcessScan() {
  auto block = std::make_unique<std::uint8_t[]>(0x400);
  std::memcpy(block.get() + 0x10, &kFakeHierarchyVtable, sizeof(kFakeHierarchyVtable));
  PlantBone(block.get() + 0x20, "leftArm", 7);

  BoneProbeConfig config = Config();
  // The default budget is a runtime guard, not a test parameter: on a host whose address space is
  // laid out differently it can expire before the heap is reached, which is exactly the failure this
  // test reported on CI. Give it room and assert it finished instead of leaving it implicit.
  config.maxBytes = 4ull * 1024ull * 1024ull * 1024ull;
  BoneProbeReport report;
  ScanProcessForBones(config, report);
  check(report.regions > 0, "the walker sees readable mappings");
  check(report.bytesScanned > 0, "the walker reads them");
  check(!report.truncated, "the walk covers the anonymous mappings without hitting a budget");

  // The planted bytes also appear on the stack: the compiler materialises the literal and the
  // constants there, so the report can carry a copy. That is the case the hierarchy check exists
  // for — only the real element has the hierarchy vtable 0x10 bytes before it.
  bool found = false;
  bool confirmed = false;
  for (std::size_t i = 0; i < report.hits; ++i) {
    if (std::strcmp(report.bones[i].name, "leftArm") != 0) {
      continue;
    }
    found = true;
    if (report.bones[i].hierarchyResolved) {
      confirmed = true;
      check(report.bones[i].index == 7, "the process hit carries the index");
      check(report.bones[i].address == reinterpret_cast<std::uintptr_t>(block.get()) + 0x20,
            "the confirmed hit is the planted element, not a stack copy");
    }
  }
  if (!confirmed) {
    // When this fails it is the only way to tell "the heap was never read" from "the heap was read
    // and the parent word was not there", so the report is printed instead of guessed about.
    std::fprintf(stderr, "diag: regions=%zu bytes=%zu hits=%zu block=%p end=%p\n",
                 report.regions, report.bytesScanned, report.hits,
                 static_cast<void *>(block.get()),
                 static_cast<void *>(block.get() + 0x400));
    for (std::size_t i = 0; i < report.hits; ++i) {
      std::fprintf(stderr, "diag: hit %zu addr=%p name='%s' hier=%d\n", i,
                   reinterpret_cast<void *>(report.bones[i].address), report.bones[i].name,
                   report.bones[i].hierarchyResolved ? 1 : 0);
    }
  }
  check(found, "a bone planted on the heap is found through /proc/self/maps");
  check(confirmed, "the planted element is confirmed by the hierarchy vtable");
}

} // namespace

int main() {
  testFindsOneBone();
  testIgnoresMisalignedWord();
  testRejectsBinaryName();
  testHitBudget();
  testNameValidation();
  testProcessScan();
  std::printf("BoneProbeTest: %d checks passed\n", gChecks);
  return 0;
}
