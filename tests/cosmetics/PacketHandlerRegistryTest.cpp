/**
 * @file PacketHandlerRegistryTest.cpp
 * @brief Host test for the handler registry the capture hook publishes into.
 *
 * <p>A player must refuse to dispatch until the detour has seen a handler, ignore a null handler,
 * and forget it when the hook is removed.
 */

#include <cstdio>
#include <cstdlib>

#include "pl/replay/PacketHandlerRegistry.hpp"

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

}  // namespace

int main() {
  using pl::replay::PacketHandlerRegistry;

  PacketHandlerRegistry::Clear();
  expect(!PacketHandlerRegistry::HasHandler(), "cleared has no handler");

  void *self = nullptr;
  const void *networkIdentifier = nullptr;
  expect(!PacketHandlerRegistry::Provide(self, networkIdentifier), "provide refuses before a handler");

  int handler = 0;
  int connection = 0;
  PacketHandlerRegistry::Publish(nullptr, &connection);
  expect(!PacketHandlerRegistry::HasHandler(), "a null handler is ignored");

  PacketHandlerRegistry::Publish(&handler, &connection);
  expect(PacketHandlerRegistry::HasHandler(), "publish sets the handler");
  expect(PacketHandlerRegistry::Provide(self, networkIdentifier), "provide succeeds after publish");
  expect(self == &handler, "provide returns the handler");
  expect(networkIdentifier == &connection, "provide returns the connection");

  PacketHandlerRegistry::Clear();
  expect(!PacketHandlerRegistry::HasHandler(), "clear forgets the handler");
  expect(!PacketHandlerRegistry::Provide(self, networkIdentifier), "provide refuses after clear");

  std::printf("PacketHandlerRegistryTest: %d checks passed\n", checks);
  return 0;
}
