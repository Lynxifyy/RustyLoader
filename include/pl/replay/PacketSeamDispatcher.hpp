#pragma once

/**
 * @file PacketSeamDispatcher.hpp
 * @brief The device dispatcher: rebuilds a recorded packet and hands it to the game's handler.
 *
 * <p>Device-only. It needs `libminecraftpe.so`: the packet's class vtable (from the build's packet
 * table), the deserializer, and the live `ClientNetworkHandler` instance plus the connection's
 * `NetworkIdentifier` to call `handle(self, identifier, packet)` on. Without the game it refuses
 * rather than fabricating a handler.
 */

#include <string>
#include <string_view>

#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/PacketDispatcher.hpp"
#include "pl/replay/PacketSeam.hpp"

namespace pl::replay {

/**
 * Supplies the live handler and its connection. The capture hook can publish both; returning false
 * means "not on a server / not captured yet", which refuses dispatch.
 */
using HandlerProvider = bool (*)(void *&self, const void *&networkIdentifier);

class PacketSeamDispatcher final : public PacketDispatcher {
 public:
  PacketSeamDispatcher(PacketSeam seam, PacketCodecOps ops, std::string module,
                       HandlerProvider provider);

  bool Dispatch(const PlaybackPacket &packet, std::string &error) override;

 private:
  PacketSeam seam_;
  PacketCodecOps ops_;
  PacketCodec codec_;
  std::string module_;
  HandlerProvider provider_;
};

}  // namespace pl::replay
