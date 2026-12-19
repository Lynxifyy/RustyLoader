#pragma once

/**
 * @file BoneProbe.hpp
 * @brief Finds live skeletal bone objects in this process by their vtable pointer.
 *
 * The cosmetic renderer needs a world transform per bone, and the shipped library offers no virtual
 * accessor to ask for one: `SkeletalHierarchy` and `SkeletalHierarchyBone` have destructor-only
 * vtables, and `PlayerModel` has no RTTI at all (see docs/agents/native-player-bones.md). What the
 * library does give is a *constant*: every live bone object begins with the same vtable pointer, and
 * its name string sits 8 bytes later. So a bone can be located without knowing any object offset —
 * scan the process for that vtable value and read the name that follows.
 *
 * This is the first rung of the offset ladder: it answers "is the hierarchy in this process, and what
 * are its bones called" before any field offset is guessed. The report also carries each element's
 * raw 0x40 bytes, so the remaining fields can be identified from one run rather than one guess at a
 * time.
 *
 * The scan is pure over a byte range, so it is host-unit-testable against a synthetic layout, and the
 * process walker is testable on the host too because Linux and Android share `/proc/self/maps`.
 */

#include <cstddef>
#include <cstdint>

#include "pl/Export.hpp"

namespace pl::cosmetics {

/** @brief How many hits a report can carry. */
inline constexpr std::size_t kMaxBoneHits = 32;
/** @brief Size of one `SkeletalHierarchyBone` element in 1.26.60.28. */
inline constexpr std::size_t kBoneElementSize = 0x40;
/** @brief Offset of the bone's `std::string` name inside the element. */
inline constexpr std::size_t kBoneNameOffset = 0x08;
/** @brief Offset of the element's index/parent int32. */
inline constexpr std::size_t kBoneIndexOffset = 0x3c;
/** @brief How much of a bone name the probe keeps. */
inline constexpr std::size_t kBoneNameCapacity = 24;
/** @brief Offset of the bone vector inside `SkeletalHierarchy`. */
inline constexpr std::size_t kHierarchyBonesOffset = 0x10;
/** @brief Bytes of the element copied into the report for eyeballing the layout. */
inline constexpr std::size_t kBoneDumpWords = kBoneElementSize / 8;

/** @brief What to look for and how hard. */
struct BoneProbeConfig {
  /** @brief Relocated address of the bone element's vtable (module base + RVA). */
  std::uintptr_t boneVtable = 0;
  /** @brief Relocated address of `SkeletalHierarchy`'s vtable, used to confirm element 0. */
  std::uintptr_t hierarchyVtable = 0;
  /** @brief Stop after this many hits (capped at `kMaxBoneHits`). */
  std::size_t maxHits = kMaxBoneHits;
  /** @brief Stop after this many bytes of address space. */
  std::size_t maxBytes = 512u * 1024u * 1024u;
};

/** @brief One located bone object. */
struct BoneHit {
  std::uintptr_t address = 0;
  /** @brief The name read at `kBoneNameOffset`, empty when the element did not validate. */
  char name[kBoneNameCapacity + 1] = {};
  std::uint32_t id = 0;
  std::int32_t index = -1;
  /** @brief True when `address - kHierarchyBonesOffset` holds `hierarchyVtable`, i.e. this is bone 0. */
  bool hierarchyResolved = false;
  /** @brief The raw element, so the remaining fields can be read off one run. */
  std::uint64_t words[kBoneDumpWords] = {};
};

/** @brief The result of a scan. */
struct BoneProbeReport {
  std::size_t regions = 0;
  std::size_t bytesScanned = 0;
  std::size_t hits = 0;
  /** @brief True when the scan stopped at `maxHits` or `maxBytes` with work left. */
  bool truncated = false;
  BoneHit bones[kMaxBoneHits];
};

/**
 * @brief Scan `[begin, begin + size)` for 8-byte-aligned words equal to `config.boneVtable`.
 *
 * `regionVa` is the address the buffer maps to, so hits carry a real address. A hit only counts when
 * the bytes at `kBoneNameOffset` are a short printable string: the vtable constant also occurs in
 * our own data, and the name is what separates a real element from that copy.
 *
 * @return the number of hits added to `report`.
 */
PL_EXPORT std::size_t ScanRegionForBones(const std::uint8_t *begin, std::size_t size,
                                         std::uintptr_t regionVa, const BoneProbeConfig &config,
                                         BoneProbeReport &report);

/**
 * @brief Scan this process's readable, non-executable mappings.
 *
 * Uses `/proc/self/maps` to enumerate and `process_vm_readv` to read, so a region unmapped mid-scan
 * fails the read instead of faulting. Never blocks on a lock and never allocates per hit.
 */
PL_EXPORT void ScanProcessForBones(const BoneProbeConfig &config, BoneProbeReport &report);

/** @brief True when `text` is a non-empty run of printable ASCII of at most `capacity` bytes. */
PL_EXPORT bool LooksLikeBoneName(const char *text, std::size_t capacity);

} // namespace pl::cosmetics
