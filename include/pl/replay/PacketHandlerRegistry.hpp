#pragma once

/**
 * @file PacketHandlerRegistry.hpp
 * @brief The last live (ClientNetworkHandler, NetworkIdentifier) the capture detour saw.
 *
 * <p>A player dispatches through the game's own handler, so it needs the handler instance and the
 * connection the client is on. The capture detour already receives both on every inbound packet;
 * it publishes them here, and PacketSeamDispatcher's HandlerProvider reads them. Pure atomics, so
 * the "not seen yet means refuse" rule is host-tested without the game.
 */

namespace pl::replay {

class PacketHandlerRegistry {
 public:
  /** Called from the capture detour. A null @p self is ignored (nothing to dispatch through). */
  static void Publish(void *self, const void *networkIdentifier);

  /** Forget the handler (hook removed, session ended). */
  static void Clear();

  /** True once a handler has been published and not cleared. */
  static bool HasHandler();

  /** HandlerProvider shape: fills both and returns false until a handler was seen. */
  static bool Provide(void *&self, const void *&networkIdentifier);
};

}  // namespace pl::replay
