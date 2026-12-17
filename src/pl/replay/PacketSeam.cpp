/**
 * @file PacketSeam.cpp
 * @brief Resolves the inbound packet seam described in PacketSeam.hpp.
 */

#include "pl/replay/PacketSeam.hpp"

namespace pl::replay {
namespace {

// Verified against the 1.26.60.4 offsets archive: ClientNetworkHandler has 265 vtable slots, and the
// extractor names slot 30 `handle` and slot 92 `deserialize`. A build that renumbers them must ship
// its own rules; the seam then fails closed instead of detouring a slot that happens to be a
// different function.
constexpr std::size_t kHandleSlot = 30;
constexpr std::size_t kDeserializeSlot = 92;

// Itanium RTTI name of ClientNetworkHandler: the 19 is the length prefix the ABI stores.
constexpr std::string_view kClientNetworkHandlerType = "19ClientNetworkHandler";

}  // namespace

PacketSeam ResolvePacketSeamWith(SlotResolver resolver, std::string_view moduleName) {
  PacketSeam seam;
  if (resolver == nullptr) return seam;
  seam.handle = resolver(kClientNetworkHandlerType, kHandleSlot, moduleName);
  seam.deserialize = resolver(kClientNetworkHandlerType, kDeserializeSlot, moduleName);
  // Both or neither: a hook without a round trip would record packets nobody verified.
  if (seam.handle == 0 || seam.deserialize == 0) return PacketSeam{};
  return seam;
}

std::string_view ClientNetworkHandlerTypeName() { return kClientNetworkHandlerType; }
std::size_t HandleSlot() { return kHandleSlot; }
std::size_t DeserializeSlot() { return kDeserializeSlot; }

}  // namespace pl::replay
