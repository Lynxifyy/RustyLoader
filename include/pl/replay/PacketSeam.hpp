#pragma once

/**
 * @file PacketSeam.hpp
 * @brief The inbound packet seam: where a replay records from and where a player dispatches into.
 *
 * <p>`ClientNetworkHandler` is the object that receives every packet the client is sent, and its
 * vtable names the two functions a replay needs:
 *   * slot 30, `handle` — called for each inbound packet. The recorder detours it to copy the packet.
 *   * slot 92, `deserialize` — turns bytes into a packet. The recorder uses it to prove a captured
 *     packet survives a round trip, and the player uses it to rebuild a recorded packet.
 *
 * <p>The slots come from the offsets archive for the build (1.26.60.4: 265 slots, these two named),
 * and are resolved through the RTTI name rather than a hardcoded address, so a relink moves the
 * address and the slot index still holds. Both are resolved together and the seam reports itself
 * incomplete if either is missing: a recorder that hooked `handle` but could not verify a round trip
 * would write packets nobody has checked, which is worse than not recording.
 */

#include <cstdint>
#include <string_view>

namespace pl::replay {

struct PacketSeam {
  std::uintptr_t handle{0};
  std::uintptr_t deserialize{0};

  bool complete() const { return handle != 0 && deserialize != 0; }
};

/** The vtable lookup the seam uses; injected so the contract can be tested off-device. */
using SlotResolver = std::uintptr_t (*)(std::string_view typeInfoName, std::size_t slot,
                                        std::string_view moduleName);

/**
 * Resolves the seam in @p moduleName. Returns a seam with zero addresses when the module is not
 * loaded or the RTTI name does not resolve, which callers must treat as "do not record".
 */
PacketSeam ResolvePacketSeam(std::string_view moduleName = "libminecraftpe.so");

/** The same resolution through @p resolver. The seam is complete only when both slots resolve. */
PacketSeam ResolvePacketSeamWith(SlotResolver resolver, std::string_view moduleName);

/** The RTTI name and slot indices the seam asks for; exposed so a test pins them. */
std::string_view ClientNetworkHandlerTypeName();
std::size_t HandleSlot();
std::size_t DeserializeSlot();

}  // namespace pl::replay
