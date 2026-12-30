// Host test for the on-disk vtable cache format.
//
// The cache turns a cold-launch RTTI walk (`.rodata` for the type name, then `.data.rel.ro` for the
// typeinfo and the vtable) into a file read. What makes that safe is the build id: an offset is only
// reusable for the exact binary it was derived from, so a game update must not read the previous
// build's answer. The parser and the key shapes are pure, so both are pinned here.

#include "pl/memory/VtableCache.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

using pl::memory::ParseVtableCache;
using pl::memory::SerializeVtableCache;
using pl::memory::VtableCacheKey;
using pl::memory::VtableSlotCacheKey;

namespace {

int g_failures = 0;

void Check(bool condition, const std::string &what) {
  if (!condition) {
    ++g_failures;
    std::printf("FAIL: %s\n", what.c_str());
  }
}

constexpr const char *kBuildId = "0123456789abcdef0123456789abcdef01234567";

} // namespace

int main() {
  // The two key shapes must never collide: a vtable address point and a slot on the same type are
  // different answers, and the file stores them side by side.
  {
    Check(VtableCacheKey("18LivePlayerRenderer") == "v:18LivePlayerRenderer",
          "a vtable key is namespaced with v:");
    Check(VtableSlotCacheKey("18LivePlayerRenderer", 17) == "s:18LivePlayerRenderer:17",
          "a slot key is namespaced with s: and carries the slot");
    Check(VtableCacheKey("18LivePlayerRenderer") != VtableSlotCacheKey("18LivePlayerRenderer", 0),
          "a vtable key and a slot key never collide");
    Check(VtableSlotCacheKey("18LivePlayerRenderer", 17) !=
              VtableSlotCacheKey("18LivePlayerRenderer", 18),
          "two slots on one type are distinct keys");
    // The mangled form is what RTTI carries; the bare form is what the resolver normalises to. Both
    // spellings must produce one entry, or the cache would miss on every alternate call.
    Check(VtableCacheKey("_ZTS18LivePlayerRenderer") == VtableCacheKey("18LivePlayerRenderer"),
          "the mangled and bare type names share one key");
    Check(VtableSlotCacheKey("_ZTS18LivePlayerRenderer", 3) ==
              VtableSlotCacheKey("18LivePlayerRenderer", 3),
          "the mangled and bare slot keys agree");
  }

  // A written file parses back to the same offsets, and keys survive the round trip unescaped.
  {
    std::unordered_map<std::string, std::uintptr_t> entries;
    entries[VtableCacheKey("18LivePlayerRenderer")] = 0x4a8;
    entries[VtableSlotCacheKey("18LivePlayerRenderer", 17)] = 0x1f0c;
    entries[VtableSlotCacheKey("10ClientInstance", 31)] = 0x88;
    const std::string text = SerializeVtableCache(kBuildId, entries);

    std::unordered_map<std::string, std::uintptr_t> parsed;
    Check(ParseVtableCache(text, kBuildId, parsed), "a file written for this build parses");
    Check(parsed == entries, "the parsed offsets match what was written");
  }

  // A game update relinks the module, so the build id changes and the old file must be refused
  // rather than answered from.
  {
    std::unordered_map<std::string, std::uintptr_t> entries;
    entries[VtableCacheKey("18LivePlayerRenderer")] = 0x4a8;
    const std::string text = SerializeVtableCache(kBuildId, entries);

    std::unordered_map<std::string, std::uintptr_t> parsed;
    Check(!ParseVtableCache(text, "another-build-id", parsed),
          "a file for another build is refused");
    Check(parsed.empty(), "a refused file yields no entries");
  }

  // The signature cache writes the same shape with a different magic, and its files must not be
  // read as vtable entries.
  {
    std::unordered_map<std::string, std::uintptr_t> entries;
    entries[VtableCacheKey("18LivePlayerRenderer")] = 0x4a8;
    const std::string text = SerializeVtableCache(kBuildId, entries);
    std::string foreign = text;
    foreign.replace(0, std::string("chimeravtcache1").size(), "chimerasigcache1");

    std::unordered_map<std::string, std::uintptr_t> parsed;
    Check(!ParseVtableCache(foreign, kBuildId, parsed), "another cache's file is refused");
  }

  // Zero is the resolver's "not found", so a zero offset is never stored or trusted.
  {
    std::unordered_map<std::string, std::uintptr_t> entries;
    entries[VtableCacheKey("18LivePlayerRenderer")] = 0;
    entries[VtableSlotCacheKey("18LivePlayerRenderer", 17)] = 0x40;
    const std::string text = SerializeVtableCache(kBuildId, entries);

    std::unordered_map<std::string, std::uintptr_t> parsed;
    Check(ParseVtableCache(text, kBuildId, parsed), "the file still parses");
    Check(parsed.size() == 1 && parsed.count(VtableCacheKey("18LivePlayerRenderer")) == 0,
          "a zero offset is dropped");
  }

  // A file truncated after the header parses as an empty cache, not as a half-read entry; an empty
  // file is refused outright.
  {
    std::unordered_map<std::string, std::uintptr_t> entries;
    entries[VtableCacheKey("18LivePlayerRenderer")] = 0x4a8;
    const std::string full = SerializeVtableCache(kBuildId, entries);
    const std::string headerOnly = full.substr(0, full.find(kBuildId) + std::string(kBuildId).size() + 1);

    std::unordered_map<std::string, std::uintptr_t> parsed;
    Check(ParseVtableCache(headerOnly, kBuildId, parsed) && parsed.empty(),
          "a header-only file yields no entries");
    Check(!ParseVtableCache("", kBuildId, parsed), "an empty file is refused");
  }

  if (g_failures != 0) {
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("VtableCacheTest: all checks passed\n");
  return 0;
}
