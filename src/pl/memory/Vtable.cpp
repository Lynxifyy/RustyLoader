#include "pl/memory/Vtable.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <string>
#include <system_error>
#include <unordered_map>

#include "pl/Gloss.h"
#include "pl/Logger.hpp"
#include "pl/memory/AtomicFileWrite.hpp"
#include "pl/memory/Signature.hpp"
#include "pl/memory/VtableCache.hpp"

namespace pl::memory {
namespace {

std::once_flag glossInitOnce;

// A memo for resolved slots, keyed by module + type + slot. The scan walks `.rodata`
// and `.data.rel.ro`, which is real work, and the same (type, slot) pair is resolved from more
// than one call site (the render feed and the cosmetics hook both ask for the LivePlayerRenderer
// slot). The key carries the module name, not an address, because addresses move with ASLR on every
// launch; this memo is per-process. The cross-launch answer lives in the on-disk cache below.
std::unordered_map<std::string, uintptr_t> gVtableSlotMemo;
std::mutex gVtableSlotMemoMutex;

std::string makeVtableSlotKey(std::string_view typeInfoName, size_t slot,
                              std::string_view moduleName) {
  std::string key;
  key.reserve(typeInfoName.size() + moduleName.size() + 24);
  key.append(moduleName).append("::").append(typeInfoName).append("::");
  key.append(std::to_string(slot));
  return key;
}

void ensureGlossInitialized() {
  // GlossInit(false) is the trampoline/bookkeeping init and is all the RTTI scan and the
  // inline hook need. GlossInit(true) additionally runs LinkerInit(), which re-hooks the
  // Android linker's own do_dlopen/do_dlsym via an inline hook; on this build that faults
  // (the "Start hook linker..." -> SIGSEGV sequence) and it is not needed here.
  std::call_once(glossInitOnce, [] { GlossInit(false); });
}

// The on-disk vtable cache. A resolved vtable address point or slot is an offset from the module's
// load base, and the base and the build id are stable for one install, so the next launch can skip
// the `.rodata`/`.data.rel.ro` walk. The file is keyed by the ELF build id, so a game update
// re-scans instead of answering from the previous build's offsets.
struct VtableDiskCache {
  std::string moduleName;
  std::string buildId;
  std::uintptr_t base = 0;
  bool loaded = false;
  std::unordered_map<std::string, std::uintptr_t> entries;
};

std::mutex gVtableDiskCacheMutex;
VtableDiskCache gVtableDiskCache;

std::filesystem::path VtableCacheFilePath(const std::string &directory,
                                          std::string_view moduleName,
                                          std::string_view buildId) {
  std::string fileName;
  fileName.reserve(moduleName.size() + buildId.size() + 16);
  fileName.append(moduleName).append(".").append(buildId).append(".vtcache");
  return std::filesystem::path(directory) / fileName;
}

// Loads the cache file once per module build. False means "no cache for this module": the launcher
// has not set a directory, the module cannot be identified, or the file is absent or for another
// build. The caller then scans, which is always correct, only slower.
bool EnsureVtableDiskCache(std::string_view moduleName) {
  std::lock_guard lock(gVtableDiskCacheMutex);
  if (gVtableDiskCache.loaded && gVtableDiskCache.moduleName == moduleName) {
    return !gVtableDiskCache.buildId.empty();
  }

  gVtableDiskCache = VtableDiskCache{};
  gVtableDiskCache.moduleName = std::string(moduleName);

  const std::string directory = ResolutionCacheDirectory();
  if (directory.empty()) return false;

  ModuleIdentity identity;
  if (!ReadModuleIdentity(moduleName, identity) || identity.base == 0 ||
      identity.buildId.empty()) {
    return false;
  }
  gVtableDiskCache.base = identity.base;
  gVtableDiskCache.buildId = identity.buildId;

  std::ifstream file(VtableCacheFilePath(directory, moduleName, identity.buildId),
                     std::ios::binary);
  if (file) {
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    ParseVtableCache(text, identity.buildId, gVtableDiskCache.entries);
  }
  gVtableDiskCache.loaded = true;
  return true;
}

// Returns the cached absolute address for `key`, or 0. The result must land inside the section the
// scan would have searched, so a stale offset from a reloaded mapping is dropped, not returned.
uintptr_t LookupVtableDiskCache(std::string_view moduleName, std::string_view key,
                                uintptr_t sectionBase, size_t sectionSize) {
  if (sectionBase == 0 || sectionSize < sizeof(uintptr_t)) return 0;
  if (!EnsureVtableDiskCache(moduleName)) return 0;

  std::lock_guard lock(gVtableDiskCacheMutex);
  const auto it = gVtableDiskCache.entries.find(std::string(key));
  if (it == gVtableDiskCache.entries.end() || it->second == 0) return 0;
  const uintptr_t address = gVtableDiskCache.base + it->second;
  if (address < sectionBase || address - sectionBase > sectionSize - sizeof(uintptr_t)) {
    return 0;
  }
  return address;
}

void StoreVtableDiskCache(std::string_view moduleName, std::string_view key,
                          uintptr_t address) {
  const std::string directory = ResolutionCacheDirectory();
  if (directory.empty() || address == 0) return;
  if (!EnsureVtableDiskCache(moduleName)) return;

  std::string buildId;
  std::unordered_map<std::string, std::uintptr_t> snapshot;
  {
    std::lock_guard lock(gVtableDiskCacheMutex);
    if (gVtableDiskCache.base == 0 || address < gVtableDiskCache.base) return;
    const std::uintptr_t offset = address - gVtableDiskCache.base;
    const auto [it, inserted] = gVtableDiskCache.entries.emplace(std::string(key), offset);
    if (!inserted && it->second == offset) return;
    it->second = offset;
    buildId = gVtableDiskCache.buildId;
    snapshot = gVtableDiskCache.entries;
  }

  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  // Atomic: a kill mid-write must not truncate the file the previous launch wrote, or the next
  // launch pays the full scan.
  WriteFileAtomically(VtableCacheFilePath(directory, moduleName, buildId),
                      SerializeVtableCache(buildId, snapshot));
}

std::string_view normalizeTypeInfoName(std::string_view typeInfoName) {
  constexpr std::string_view kTypeInfoNamePrefix = "_ZTS";
  if (typeInfoName.starts_with(kTypeInfoNamePrefix)) {
    return typeInfoName.substr(kTypeInfoNamePrefix.size());
  }
  return typeInfoName;
}

uintptr_t findBytes(uintptr_t base, size_t size, const void *pattern,
                    size_t patternSize) {
  if (!base || !pattern || patternSize == 0 || size < patternSize) {
    return 0;
  }

  const auto *patternBytes = static_cast<const uint8_t *>(pattern);
  const uint8_t first = patternBytes[0];
  const size_t lastStart = size - patternSize;
  size_t offset = 0;

  while (offset <= lastStart) {
    const size_t remainingStarts = lastStart - offset + 1;
    const void *match = std::memchr(
        reinterpret_cast<const void *>(base + offset), first, remainingStarts);
    if (!match) {
      return 0;
    }

    const auto candidate = reinterpret_cast<uintptr_t>(match);
    const size_t candidateOffset = candidate - base;
    if (std::memcmp(match, pattern, patternSize) == 0) {
      return candidate;
    }
    offset = candidateOffset + 1;
  }

  return 0;
}

bool canReadPointer(size_t sectionSize, size_t offset) {
  return offset <= sectionSize && sectionSize - offset >= sizeof(uintptr_t);
}

uintptr_t readPointer(uintptr_t base, size_t offset) {
  uintptr_t value = 0;
  std::memcpy(&value, reinterpret_cast<const void *>(base + offset),
              sizeof(value));
  return value;
}

uintptr_t findTypeInfo(uintptr_t dataRelRo, size_t dataRelRoSize,
                       uintptr_t typeName) {
  if (dataRelRoSize < sizeof(uintptr_t) * 2) {
    return 0;
  }

  for (size_t offset = sizeof(uintptr_t); canReadPointer(dataRelRoSize, offset);
       offset += sizeof(uintptr_t)) {
    if (readPointer(dataRelRo, offset) == typeName) {
      return dataRelRo + offset - sizeof(uintptr_t);
    }
  }
  return 0;
}

// The vtable (`_ZTV`) is a separate object from the typeinfo (`_ZTI`). `findTypeInfo` returns the
// typeinfo, whose first word is a back-pointer to the vtable's typeinfo-pointer slot; walking from
// the typeinfo therefore lands in the typeinfo's own fields (slot 0 reads the `.rodata` name VA) and
// never reaches a virtual slot. This returns the offset of that typeinfo-pointer slot -- the vtable
// address point minus 8 -- which is what the slot walk must start from. Identification is the
// Itanium shape: a word equal to the typeinfo, preceded by offset-to-top == 0.
size_t findPrimaryVtableOffset(uintptr_t dataRelRo, size_t dataRelRoSize,
                               uintptr_t typeInfo) {
  for (size_t offset = sizeof(uintptr_t); canReadPointer(dataRelRoSize, offset);
       offset += sizeof(uintptr_t)) {
    if (readPointer(dataRelRo, offset) != typeInfo) continue;
    if (readPointer(dataRelRo, offset - sizeof(uintptr_t)) != 0) continue;
    return offset;
  }
  return 0;
}

bool checkedSlotOffset(size_t addressPointOffset, size_t slot,
                       size_t sectionSize, size_t &slotOffset) {
  if (slot > std::numeric_limits<size_t>::max() / sizeof(uintptr_t)) {
    return false;
  }

  const size_t slotBytes = slot * sizeof(uintptr_t);
  if (addressPointOffset > std::numeric_limits<size_t>::max() - slotBytes) {
    return false;
  }

  slotOffset = addressPointOffset + slotBytes;
  return canReadPointer(sectionSize, slotOffset);
}

uintptr_t readVtableSlot(uintptr_t dataRelRo, size_t dataRelRoSize,
                         size_t typeInfoPointerOffset, size_t slot) {
  const size_t addressPointOffset = typeInfoPointerOffset + sizeof(uintptr_t);
  size_t slotOffset = 0;
  if (!checkedSlotOffset(addressPointOffset, slot, dataRelRoSize, slotOffset)) {
    return 0;
  }
  return readPointer(dataRelRo, slotOffset);
}

uintptr_t findPrimaryVtableSlot(uintptr_t dataRelRo, size_t dataRelRoSize,
                                uintptr_t typeInfo, size_t slot) {
  if (dataRelRoSize < sizeof(uintptr_t) * 3) {
    return 0;
  }

  for (size_t offset = sizeof(uintptr_t); canReadPointer(dataRelRoSize, offset);
       offset += sizeof(uintptr_t)) {
    if (readPointer(dataRelRo, offset) != typeInfo) {
      continue;
    }

    const uintptr_t offsetToTop =
        readPointer(dataRelRo, offset - sizeof(uintptr_t));
    if (offsetToTop != 0) {
      continue;
    }

    if (const uintptr_t slotValue =
            readVtableSlot(dataRelRo, dataRelRoSize, offset, slot)) {
      return slotValue;
    }
  }

  return 0;
}

} // namespace

uintptr_t resolveVtableFunction(std::string_view typeInfoName, size_t slot,
                                std::string_view moduleName) {
  if (typeInfoName.empty() || moduleName.empty()) {
    return 0;
  }

  const std::string_view normalizedName = normalizeTypeInfoName(typeInfoName);
  if (normalizedName.empty()) {
    return 0;
  }

  const std::string name(normalizedName);
  const std::string module(moduleName);

  const std::string memoKey = makeVtableSlotKey(normalizedName, slot, moduleName);
  {
    std::lock_guard<std::mutex> lock(gVtableSlotMemoMutex);
    auto it = gVtableSlotMemo.find(memoKey);
    if (it != gVtableSlotMemo.end()) {
      return it->second;
    }
  }

  ensureGlossInitialized();

  size_t dataRelRoSize = 0;
  const uintptr_t dataRelRo =
      GlossGetLibSection(module.c_str(), ".data.rel.ro", &dataRelRoSize);
  if (!dataRelRo || dataRelRoSize == 0) {
    return 0;
  }

  // A cached answer is checked against `.data.rel.ro` before it is trusted, so a stale offset is
  // dropped instead of returning an address in an unrelated mapping.
  const std::string cacheKey = VtableSlotCacheKey(normalizedName, slot);
  if (const uintptr_t cached =
          LookupVtableDiskCache(moduleName, cacheKey, dataRelRo, dataRelRoSize)) {
    std::lock_guard<std::mutex> lock(gVtableSlotMemoMutex);
    gVtableSlotMemo[memoKey] = cached;
    return cached;
  }

  size_t rodataSize = 0;
  const uintptr_t rodata =
      GlossGetLibSection(module.c_str(), ".rodata", &rodataSize);
  if (!rodata || rodataSize == 0) {
    return 0;
  }

  const uintptr_t typeName =
      findBytes(rodata, rodataSize, name.c_str(), name.size() + 1);
  if (!typeName) {
    return 0;
  }

  const uintptr_t typeInfo = findTypeInfo(dataRelRo, dataRelRoSize, typeName);
  if (!typeInfo) {
    rustyLoaderLogger.debug("resolveVtableFunction({}, slot {}): typeinfo not found in {}",
                          normalizedName, slot, module);
    return 0;
  }

  const uintptr_t resolved =
      findPrimaryVtableSlot(dataRelRo, dataRelRoSize, typeInfo, slot);
  // Only a successful resolution is memoised: a 0 could be a module that is not fully mapped yet,
  // and a later call must be allowed to retry rather than read a stale failure for the session.
  if (resolved != 0) {
    {
      std::lock_guard<std::mutex> lock(gVtableSlotMemoMutex);
      gVtableSlotMemo[memoKey] = resolved;
    }
    StoreVtableDiskCache(moduleName, cacheKey, resolved);
  }
  rustyLoaderLogger.debug("resolveVtableFunction({}, slot {}) -> {:#x} in {}",
                        normalizedName, slot, resolved, module);
  return resolved;
}

uintptr_t resolveVtable(std::string_view typeInfoName, std::string_view moduleName) {
  if (typeInfoName.empty() || moduleName.empty()) {
    return 0;
  }
  const std::string_view normalizedName = normalizeTypeInfoName(typeInfoName);
  if (normalizedName.empty()) {
    return 0;
  }

  ensureGlossInitialized();

  const std::string module(moduleName);
  size_t dataRelRoSize = 0;
  const uintptr_t dataRelRo =
      GlossGetLibSection(module.c_str(), ".data.rel.ro", &dataRelRoSize);
  if (!dataRelRo || dataRelRoSize == 0) {
    return 0;
  }

  const std::string cacheKey = VtableCacheKey(normalizedName);
  if (const uintptr_t cached =
          LookupVtableDiskCache(moduleName, cacheKey, dataRelRo, dataRelRoSize)) {
    return cached;
  }

  size_t rodataSize = 0;
  const uintptr_t rodata = GlossGetLibSection(module.c_str(), ".rodata", &rodataSize);
  if (!rodata || rodataSize == 0) {
    return 0;
  }
  const std::string name(normalizedName);
  const uintptr_t typeName = findBytes(rodata, rodataSize, name.c_str(), name.size() + 1);
  if (!typeName) {
    return 0;
  }

  const uintptr_t typeInfo = findTypeInfo(dataRelRo, dataRelRoSize, typeName);
  if (!typeInfo) {
    return 0;
  }

  const size_t offset = findPrimaryVtableOffset(dataRelRo, dataRelRoSize, typeInfo);
  if (offset == 0) {
    return 0;
  }
  const uintptr_t resolved = dataRelRo + offset + sizeof(uintptr_t);
  StoreVtableDiskCache(moduleName, cacheKey, resolved);
  return resolved;
}

namespace {

// A function's prologue: `stp x29, x30, [sp, #-imm]!` (SM32 / pre-index writeback). The low 16
// bits are the register pair (x29,x30 = 0x7BFD) and the top byte is the opcode 0xA9 for a 64-bit
// pre-index store pair.
bool IsFunctionPrologue(uint32_t word) {
  return (word & 0x0000FFFFu) == 0x7BFDu && (word & 0xFF000000u) == 0xA9000000u;
}

// Scans a function body for an ADRP+ADD pair that forms `target`, stopping at the next function
// prologue so the scan never reads into a neighbouring slot's body (which is where false positives
// come from). arm64 materialises a symbol address as `adrp xN, page` then `add xN, xN, #off`; the
// pair is the load of the string's address needed to pass it to a diagnostic call.
bool FunctionReferencesAddress(uintptr_t funcStart, uintptr_t funcEnd, uintptr_t target) {
  if (funcStart == 0 || funcEnd <= funcStart || target == 0) return false;
  const uintptr_t page = target & ~static_cast<uintptr_t>(0xFFF);
  const uint32_t low = static_cast<uint32_t>(target & 0xFFF);
  const auto *code = reinterpret_cast<const uint32_t *>(funcStart);
  const std::size_t count = (funcEnd - funcStart) / sizeof(uint32_t);
  for (std::size_t i = 0; i + 1 < count; ++i) {
    const uint32_t w = code[i];
    // A new function begins at a prologue (past the first word, which is this one's own).
    if (i > 4 && IsFunctionPrologue(w)) return false;
    if ((w & 0x9F000000u) != 0x90000000u) continue;  // ADRP
    const uint32_t rd = w & 0x1Fu;
    const uint32_t immlo = (w >> 29) & 0x3u;
    const uint32_t immhi = (w >> 5) & 0x7FFFFu;
    int64_t imm = static_cast<int64_t>((immhi << 2) | immlo);
    if (imm & (1 << 20)) imm -= (1 << 21);
    const uintptr_t pc = funcStart + i * sizeof(uint32_t);
    if ((pc & ~static_cast<uintptr_t>(0xFFF)) + (imm << 12) != page) continue;
    // The next few instructions should contain `add rd, rd, #low`.
    for (std::size_t j = i + 1; j < i + 7 && j < count; ++j) {
      const uint32_t w2 = code[j];
      if ((w2 & 0xFFC00000u) != 0x91000000u) continue;  // ADD (immediate), 64-bit
      const uint32_t rn = (w2 >> 5) & 0x1Fu;
      const uint32_t rd2 = w2 & 0x1Fu;
      const uint32_t imm12 = (w2 >> 10) & 0xFFFu;
      if (rn == rd && rd2 == rd && imm12 == low) return true;
    }
  }
  return false;
}

// The next function/vtable slot's address, used to bound a scan of one slot's body.
uintptr_t NextSlotAddress(uintptr_t dataRelRo, size_t size, uintptr_t typeInfoPointerOffset,
                          size_t startSlot, size_t maxSlots, uintptr_t fallbackEnd) {
  for (size_t s = startSlot + 1; s <= maxSlots; ++s) {
    const size_t offset = typeInfoPointerOffset + sizeof(uintptr_t) + s * sizeof(uintptr_t);
    if (!canReadPointer(size, offset)) break;
    const uintptr_t value = readPointer(dataRelRo, offset);
    if (value != 0) return value;
  }
  return fallbackEnd;
}

} // namespace

uintptr_t resolveVtableSlotReferencingString(std::string_view typeInfoName,
                                             std::string_view needle,
                                             std::string_view moduleName,
                                             std::size_t maxSlots, std::size_t *outSlot) {
  if (typeInfoName.empty() || needle.empty() || moduleName.empty()) return 0;
  const std::string_view normalizedName = normalizeTypeInfoName(typeInfoName);
  if (normalizedName.empty()) return 0;
  const std::string name(normalizedName);
  const std::string module(moduleName);

  ensureGlossInitialized();

  size_t rodataSize = 0;
  const uintptr_t rodata = GlossGetLibSection(module.c_str(), ".rodata", &rodataSize);
  if (!rodata || rodataSize == 0) return 0;

  const uintptr_t typeName = findBytes(rodata, rodataSize, name.c_str(), name.size() + 1);
  if (!typeName) return 0;

  size_t dataRelRoSize = 0;
  const uintptr_t dataRelRo = GlossGetLibSection(module.c_str(), ".data.rel.ro", &dataRelRoSize);
  if (!dataRelRo || dataRelRoSize == 0) return 0;

  const uintptr_t typeInfo = findTypeInfo(dataRelRo, dataRelRoSize, typeName);
  if (!typeInfo) return 0;

  // Copy `needle` so we pass a guaranteed NUL-terminated buffer to findBytes.
  const std::string needleStr(needle);
  const uintptr_t needleAddr =
      findBytes(rodata, rodataSize, needleStr.c_str(), needleStr.size() + 1);
  if (!needleAddr) {
    rustyLoaderLogger.debug("resolveVtableSlotReferencingString: needle '{}' not in .rodata",
                          needleStr);
    return 0;
  }

  size_t textSize = 0;
  const uintptr_t text = GlossGetLibSection(module.c_str(), ".text", &textSize);
  const uintptr_t textEnd = text ? text + textSize : 0;

  // Walk the primary vtable. `findTypeInfo` returns the typeinfo, not the vtable, so the walk must
  // start from the vtable's typeinfo-pointer slot (found by shape) with slot 0 the entry after it.
  // The scan window is generous; the real bound is the next function prologue
  // (`FunctionReferencesAddress` stops there), so a large window cannot read into a neighbouring
  // slot's body.
  constexpr uintptr_t kScanWindow = 0x4000;
  const size_t typeInfoPointerOffset =
      findPrimaryVtableOffset(dataRelRo, dataRelRoSize, typeInfo);
  if (typeInfoPointerOffset == 0) {
    rustyLoaderLogger.debug("resolveVtableSlotReferencingString: no vtable for {}", name);
    return 0;
  }
  for (size_t slot = 0; slot <= maxSlots; ++slot) {
    const size_t offset =
        typeInfoPointerOffset + sizeof(uintptr_t) + slot * sizeof(uintptr_t);
    if (!canReadPointer(dataRelRoSize, offset)) break;
    const uintptr_t fn = readPointer(dataRelRo, offset);
    if (fn == 0 || (text && (fn < text || fn >= textEnd))) continue;
    const uintptr_t next = NextSlotAddress(dataRelRo, dataRelRoSize, typeInfoPointerOffset,
                                           slot, maxSlots, textEnd);
    uintptr_t funcEnd = fn + kScanWindow;
    if (next > fn && next < funcEnd) funcEnd = next;
    if (textEnd && funcEnd > textEnd) funcEnd = textEnd;
    if (FunctionReferencesAddress(fn, funcEnd, needleAddr)) {
      if (outSlot) *outSlot = slot;
      rustyLoaderLogger.info("Resolved {} slot {} by string '{}'", name, slot,
                           std::string(needle));
      return fn;
    }
  }
  rustyLoaderLogger.debug("resolveVtableSlotReferencingString: no slot of {} references '{}'", name,
                        std::string(needle));
  return 0;
}

} // namespace pl::memory
