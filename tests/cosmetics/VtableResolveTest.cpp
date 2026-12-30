// Host test for resolveVtableSlotReferencingString, the "which vtable slot references this string"
// resolver the player-render seam uses to locate its target without a byte signature.
//
// It is the only place the resolver is exercised off-device. The bug it pins: the resolver found the
// typeinfo (`_ZTI`) with findTypeInfo, then walked it as if it were the vtable (`_ZTV`). In the
// Itanium layout those are separate objects, so the walk started at the typeinfo's own fields and
// never reached a virtual slot. The fixture builds the exact object graph the real library has -- a
// typeinfo whose name field points at `18LivePlayerRenderer`, a vtable whose typeinfo-pointer slot
// points back at the typeinfo, and a render function at slot 17 that loads the needle's address -- so
// a walk from the wrong base reads the typeinfo's fields as slots and resolves the wrong index.
//
// The library is stubbed through GlossGetLibSection: a single page holding `.text`, `.rodata` and
// `.data.rel.ro` at fixed offsets, which is what lets the function's `adrp #0` reach the needle.
#include "pl/memory/Signature.hpp"
#include "pl/memory/Vtable.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

extern "C" uintptr_t GlossGetLibSection(const char *lib, const char *sec, size_t *size);
extern "C" void GlossInit(bool init_linker);

namespace {

constexpr size_t kPage = 0x1000;
constexpr uintptr_t kTextOffset = 0x000;
constexpr uintptr_t kNameOffset = 0x200;
constexpr uintptr_t kNeedleOffset = 0x280;
constexpr uintptr_t kTypeInfoOffset = 0x400;
constexpr uintptr_t kVtableOffset = 0x440;
constexpr size_t kExpectedSlot = 17;

const char *kTypeName = "18LivePlayerRenderer";
const char *kNeedle = "variable.player_x_rotation";

alignas(kPage) uint8_t gBlob[kPage];

uintptr_t blobBase() { return reinterpret_cast<uintptr_t>(gBlob); }

void write32(uint8_t *at, uint32_t value) { std::memcpy(at, &value, sizeof(value)); }
void write64(uint8_t *at, uint64_t value) { std::memcpy(at, &value, sizeof(value)); }

} // namespace

extern "C" uintptr_t GlossGetLibSection(const char *lib, const char *sec, size_t *size) {
  if (std::strcmp(lib, "libminecraftpe.so") != 0 || size == nullptr) {
    return 0;
  }
  if (std::strcmp(sec, ".text") == 0) {
    *size = 0x100;
    return blobBase() + kTextOffset;
  }
  if (std::strcmp(sec, ".rodata") == 0) {
    *size = 0x200;
    return blobBase() + kNameOffset;
  }
  if (std::strcmp(sec, ".data.rel.ro") == 0) {
    *size = 0x200;
    return blobBase() + kTypeInfoOffset;
  }
  return 0;
}

extern "C" void GlossInit(bool /*init_linker*/) {}

extern "C" int __android_log_print(int, const char *, const char *, ...) { return 0; }

// The on-disk cache needs a module identity, which this test cannot read from /proc, so the stubs
// describe the fixture: the blob is the module, at its own address, with a fixed build id. An empty
// directory means "caching off", which is the default and the path the checks above exercise.
namespace pl::memory {

std::string gTestCacheDirectory;

std::string ResolutionCacheDirectory() { return gTestCacheDirectory; }

bool ReadModuleIdentity(std::string_view /*moduleName*/, ModuleIdentity &out) {
  if (gTestCacheDirectory.empty()) return false;
  out.base = blobBase();
  out.buildId = "testbuild";
  return true;
}

} // namespace pl::memory

// Builds the object graph and returns the render function address the resolver must find.
static uintptr_t buildFixture() {
  std::memset(gBlob, 0, sizeof(gBlob));
  const uintptr_t base = blobBase();

  std::memcpy(gBlob + kNameOffset, kTypeName, std::strlen(kTypeName) + 1);
  std::memcpy(gBlob + kNeedleOffset, kNeedle, std::strlen(kNeedle) + 1);
  const uintptr_t nameVa = base + kNameOffset;
  const uintptr_t needleVa = base + kNeedleOffset;

  // The render function: a prologue, then `adrp x0, #0; add x0, x0, #low` -- the arm64 pair that
  // materialises the needle's address. Every object is in one page, so `adrp #0` reaches it.
  const uintptr_t renderFn = base + kTextOffset;
  write32(gBlob + kTextOffset + 0x0, 0xA9BF7BFDu); // stp x29, x30, [sp, #-0x10]!
  write32(gBlob + kTextOffset + 0x4, 0x90000000u); // adrp x0, #0
  const uint32_t low = static_cast<uint32_t>(needleVa & 0xFFF);
  write32(gBlob + kTextOffset + 0x8, 0x91000000u | (low << 10)); // add x0, x0, #low
  write32(gBlob + kTextOffset + 0xC, 0xD65F03C0u);               // ret

  // The typeinfo: word 1 is the name pointer, which is what findTypeInfo keys on.
  const uintptr_t typeInfo = base + kTypeInfoOffset;
  write64(gBlob + kTypeInfoOffset + 0x0, 0);
  write64(gBlob + kTypeInfoOffset + 0x8, nameVa);

  // The vtable: offset-to-top 0, the typeinfo back-pointer, then slot 17 -> render function.
  write64(gBlob + kVtableOffset + 0x0, 0);
  write64(gBlob + kVtableOffset + 0x8, typeInfo);
  write64(gBlob + kVtableOffset + (2 + kExpectedSlot) * 8, renderFn);

  return renderFn;
}

int main() {
  const uintptr_t expected = buildFixture();
  size_t slot = 0;
  const uintptr_t resolved = pl::memory::resolveVtableSlotReferencingString(
      kTypeName, kNeedle, "libminecraftpe.so", 200, &slot);
  if (resolved != expected || slot != kExpectedSlot) {
    std::printf("FAIL: resolved %#lx at slot %zu, expected %#lx at slot %zu\n",
                static_cast<unsigned long>(resolved), slot,
                static_cast<unsigned long>(expected), kExpectedSlot);
    return 1;
  }
  // A module name handed in as a substring view has no trailing NUL. The resolver must copy it
  // before calling the backend's C API (`GlossGetLibSection(const char *, ...)`), or the strcmp
  // inside the backend reads past the view and the lookup silently fails.
  const std::string padded = "libminecraftpe.soEXTRA";
  const std::string_view unterminated(padded.data(), std::strlen("libminecraftpe.so"));
  if (pl::memory::resolveVtable(kTypeName, unterminated) == 0) {
    std::printf("FAIL: resolveVtable rejected an unterminated module-name view\n");
    return 1;
  }
  if (pl::memory::resolveVtableFunction(kTypeName, kExpectedSlot, unterminated) != expected) {
    std::printf("FAIL: resolveVtableFunction rejected an unterminated module-name view\n");
    return 1;
  }

  // The on-disk cache: the first resolve writes the answer, and a second one must come from the file
  // rather than from a scan. The type name is erased from `.rodata` between the two calls, so a scan
  // would fail -- an answer therefore proves the cached offset was used.
  {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "rustyloader-vtable-cache-test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    pl::memory::gTestCacheDirectory = directory.string();

    buildFixture();
    const uintptr_t first = pl::memory::resolveVtable(kTypeName, "libminecraftpe.so");
    if (first == 0) {
      std::printf("FAIL: resolveVtable found nothing with caching enabled\n");
      return 1;
    }

    bool wroteFile = false;
    for (const auto &entry : std::filesystem::directory_iterator(directory, ec)) {
      wroteFile = wroteFile || entry.path().extension() == ".vtcache";
    }
    if (!wroteFile) {
      std::printf("FAIL: the first resolve wrote no cache file\n");
      return 1;
    }

    std::memset(gBlob + kNameOffset, 0, std::strlen(kTypeName));
    const uintptr_t second = pl::memory::resolveVtable(kTypeName, "libminecraftpe.so");
    if (second != first) {
      std::printf("FAIL: second resolve returned %#lx, expected the cached %#lx\n",
                  static_cast<unsigned long>(second), static_cast<unsigned long>(first));
      return 1;
    }
    std::printf("PASS: a second resolve is answered from the on-disk cache\n");

    std::filesystem::remove_all(directory, ec);
    pl::memory::gTestCacheDirectory.clear();
  }

  std::printf("PASS: resolved the render function at slot %zu\n", slot);
  std::printf("PASS: accepted an unterminated module-name view\n");
  return 0;
}
