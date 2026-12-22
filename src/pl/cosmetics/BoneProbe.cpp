/**
 * @file BoneProbe.cpp
 * @brief Locates live bone objects by their vtable constant (see BoneProbe.hpp).
 */

#include "pl/cosmetics/BoneProbe.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#if defined(__linux__)
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace pl::cosmetics {
namespace {

/** @brief Read chunks of this size from the address space. */
constexpr std::size_t kChunkBytes = 1u * 1024u * 1024u;
/** @brief How many name bytes are inspected. The SSO buffer is 23 bytes; 16 is plenty for a bone. */
constexpr std::size_t kNameScanBytes = 16;

/**
 * @brief Length of the bone name at @p p, or 0 when the bytes are not a name.
 *
 * A libc++ `std::string` short form keeps its characters inline at the string's own offset and the
 * unused tail zeroed, so a real bone name reads as printable bytes followed by a terminator. A
 * pointer reads as binary after two or three printable bytes (an address such as
 * `0x00007f3a1b2c3d4e` starts with `N=,`), which is why the terminator is required: without it,
 * ordinary data holding the vtable constant would be reported as a bone.
 */
std::size_t BoneNameLength(const std::uint8_t *p) {
  std::size_t n = 0;
  while (n < kNameScanBytes && p[n] >= 0x20 && p[n] <= 0x7e) {
    ++n;
  }
  if (n < 2) {
    return 0;
  }
  if (n < kNameScanBytes && p[n] != 0) {
    return 0;
  }
  return n;
}

} // namespace

bool LooksLikeBoneName(const char *text, std::size_t capacity) {
  if (text == nullptr || capacity < 2) {
    return false;
  }
  std::size_t n = 0;
  while (n < capacity && text[n] != '\0') {
    if (text[n] < 0x20 || text[n] > 0x7e) {
      return false;
    }
    ++n;
  }
  return n >= 2;
}

std::size_t ScanRegionForBones(const std::uint8_t *begin, std::size_t size,
                               std::uintptr_t regionVa, const BoneProbeConfig &config,
                               BoneProbeReport &report) {
  if (begin == nullptr || config.boneVtable == 0 || size < kBoneElementSize) {
    return 0;
  }
  const std::size_t limit = std::min(config.maxHits, kMaxBoneHits);
  std::size_t added = 0;

  for (std::size_t off = 0; off + kBoneElementSize <= size; off += sizeof(std::uintptr_t)) {
    if (report.hits >= limit) {
      report.truncated = true;
      break;
    }
    std::uintptr_t word = 0;
    std::memcpy(&word, begin + off, sizeof(word));
    if (word != config.boneVtable) {
      continue;
    }
    const std::uint8_t *element = begin + off;
    const std::size_t nameLen = BoneNameLength(element + kBoneNameOffset);
    if (nameLen < 2) {
      continue;
    }
    BoneHit &hit = report.bones[report.hits];
    hit = BoneHit{};
    hit.address = regionVa + off;
    std::memcpy(hit.name, element + kBoneNameOffset,
                std::min(nameLen, kBoneNameCapacity));
    std::memcpy(hit.words, element, sizeof(hit.words));
    std::memcpy(&hit.id, element, sizeof(hit.id));
    std::memcpy(&hit.index, element + kBoneIndexOffset, sizeof(hit.index));
    if (config.hierarchyVtable != 0 && off >= kHierarchyBonesOffset) {
      std::uintptr_t parent = 0;
      std::memcpy(&parent, element - kHierarchyBonesOffset, sizeof(parent));
      hit.hierarchyResolved = parent == config.hierarchyVtable;
    }
    ++report.hits;
    ++added;
  }
  return added;
}

void ScanProcessForBones(const BoneProbeConfig &config, BoneProbeReport &report) {
#if defined(__linux__)
  if (config.boneVtable == 0) {
    return;
  }
  std::FILE *maps = std::fopen("/proc/self/maps", "r");
  if (maps == nullptr) {
    return;
  }
  const std::size_t limit = std::min(config.maxHits, kMaxBoneHits);
  std::vector<std::uint8_t> buffer(kChunkBytes);
  char line[512];

  while (std::fgets(line, sizeof line, maps) != nullptr) {
    unsigned long long start = 0;
    unsigned long long end = 0;
    char perms[5] = {};
    char path[256] = {};
    if (std::sscanf(line, "%llx-%llx %4s %*s %*s %*s %255s", &start, &end, perms, path) < 3) {
      continue;
    }
    // Executable mappings hold code, not objects; scanning them only costs time.
    if (perms[0] != 'r' || perms[2] == 'x' || end <= start) {
      continue;
    }
    // A pathname starting with '/' is file-backed (a library or asset), and a bone object is never
    // in one. Skipping those is not an optimisation detail: they are the bulk of the address space,
    // and spending the byte budget on them is how the anonymous heap — where the bones are — went
    // unscanned on a machine with a different mapping layout.
    if (path[0] == '/') {
      continue;
    }
    ++report.regions;
    for (std::uintptr_t pos = start; pos < end;) {
      if (report.hits >= limit || report.bytesScanned >= config.maxBytes) {
        report.truncated = true;
        break;
      }
      const std::size_t want = static_cast<std::size_t>(
          std::min<unsigned long long>(buffer.size(), end - pos));
      struct iovec local {
        buffer.data(), want
      };
      struct iovec remote {
        reinterpret_cast<void *>(pos), want
      };
      const ssize_t got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
      if (got <= 0) {
        // Unmapped or refused between the maps read and now: skip, never fault.
        pos += want;
        continue;
      }
      ScanRegionForBones(buffer.data(), static_cast<std::size_t>(got), pos, config, report);
      report.bytesScanned += static_cast<std::size_t>(got);
      // Overlap by one element so a bone straddling the chunk boundary is still seen.
      const std::size_t step = static_cast<std::size_t>(got) > kBoneElementSize
                                   ? static_cast<std::size_t>(got) - kBoneElementSize
                                   : static_cast<std::size_t>(got);
      pos += step;
    }
    if (report.truncated) {
      break;
    }
  }
  std::fclose(maps);
#else
  (void)config;
  (void)report;
#endif
}

} // namespace pl::cosmetics
