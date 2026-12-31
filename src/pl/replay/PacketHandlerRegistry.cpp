#include "pl/replay/PacketHandlerRegistry.hpp"

#include <atomic>

namespace pl::replay {
namespace {

std::atomic<void *> g_self{nullptr};
std::atomic<const void *> g_networkIdentifier{nullptr};

}  // namespace

void PacketHandlerRegistry::Publish(void *self, const void *networkIdentifier) {
  if (self == nullptr) return;
  // The identifier is written first and the handler last, both release/acquire, so a reader that
  // sees the handler also sees the identifier that came with it.
  g_networkIdentifier.store(networkIdentifier, std::memory_order_relaxed);
  g_self.store(self, std::memory_order_release);
}

void PacketHandlerRegistry::Clear() {
  g_self.store(nullptr, std::memory_order_release);
  g_networkIdentifier.store(nullptr, std::memory_order_relaxed);
}

bool PacketHandlerRegistry::HasHandler() {
  return g_self.load(std::memory_order_acquire) != nullptr;
}

bool PacketHandlerRegistry::Provide(void *&self, const void *&networkIdentifier) {
  void *handler = g_self.load(std::memory_order_acquire);
  if (handler == nullptr) return false;
  self = handler;
  networkIdentifier = g_networkIdentifier.load(std::memory_order_relaxed);
  return true;
}

}  // namespace pl::replay
