#pragma once

/**
 * @file VtableCache.hpp
 * @brief Pure serialisation for the on-disk RTTI vtable cache.
 *
 * Resolving a vtable by RTTI name walks `.rodata` for the type name and then `.data.rel.ro` for the
 * typeinfo and the vtable, which is real work on every cold launch and repeats for every type. The
 * answer is an offset from the module's load base, and both the base and the build id are stable for
 * one install, so the result is worth keeping across launches — exactly like a signature scan
 * result, and keyed the same way: by the module's ELF build id, so a game update re-scans instead of
 * answering from the previous build's offsets.
 *
 * Keys are namespaced (`v:` for a vtable address point, `s:` for one slot) so the two shapes can
 * never collide in one file. The parse and the format are pure functions over a string, so they are
 * host-testable without the filesystem or a live process; the caller does the file IO.
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

namespace pl::memory {

/** The header line of a vtable cache file, so a foreign or truncated file is rejected. */
inline constexpr std::string_view kVtableCacheMagic = "chimeravtcache1";

/** @brief The cache key for a resolved vtable address point (`resolveVtable`). */
std::string VtableCacheKey(std::string_view typeInfoName);

/** @brief The cache key for one primary-vtable slot (`resolveVtableFunction`). */
std::string VtableSlotCacheKey(std::string_view typeInfoName, std::size_t slot);

/** @brief Serialises resolved offsets from the module's load base. */
std::string SerializeVtableCache(
    std::string_view buildId, const std::unordered_map<std::string, std::uintptr_t> &entries);

/**
 * @brief Parses a vtable cache file.
 *
 * @param text            the file contents.
 * @param expectedBuildId the module's current build id; a file for another build is refused.
 * @param out             receives the key-to-offset map on success. Zero offsets are dropped: zero
 *                        is the resolver's "not found", and re-scanning is cheaper than trusting a
 *                        cached miss.
 * @return true when the file is well-formed and matches the build id.
 */
bool ParseVtableCache(std::string_view text, std::string_view expectedBuildId,
                      std::unordered_map<std::string, std::uintptr_t> &out);

} // namespace pl::memory
