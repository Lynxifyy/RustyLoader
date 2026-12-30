#include "pl/memory/VtableCache.hpp"

#include <string>

#include "pl/memory/SignatureScanCache.hpp"

namespace pl::memory {
namespace {

// The resolver accepts both the mangled `_ZTS...` form and the bare name, so a key is built from
// the bare form: the same type must not produce two cache entries depending on which spelling the
// caller used.
std::string BareTypeInfoName(std::string_view typeInfoName) {
  constexpr std::string_view kPrefix = "_ZTS";
  if (typeInfoName.starts_with(kPrefix)) {
    typeInfoName.remove_prefix(kPrefix.size());
  }
  return std::string(typeInfoName);
}

} // namespace

std::string VtableCacheKey(std::string_view typeInfoName) {
  std::string key("v:");
  key.append(BareTypeInfoName(typeInfoName));
  return key;
}

std::string VtableSlotCacheKey(std::string_view typeInfoName, std::size_t slot) {
  std::string key("s:");
  key.append(BareTypeInfoName(typeInfoName));
  key.push_back(':');
  key.append(std::to_string(slot));
  return key;
}

std::string SerializeVtableCache(
    std::string_view buildId, const std::unordered_map<std::string, std::uintptr_t> &entries) {
  return SerializeOffsetCache(kVtableCacheMagic, buildId, entries);
}

bool ParseVtableCache(std::string_view text, std::string_view expectedBuildId,
                      std::unordered_map<std::string, std::uintptr_t> &out) {
  return ParseOffsetCache(text, kVtableCacheMagic, expectedBuildId, out);
}

} // namespace pl::memory
