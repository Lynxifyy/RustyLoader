/**
 * @file PacketCaptureHook.cpp
 * @brief The device detour on ClientNetworkHandler::handle.
 */

#include "pl/replay/PacketCaptureHook.hpp"

#include "pl/memory/Hook.hpp"
#include "pl/replay/PacketHandlerRegistry.hpp"
#include "pl/replay/PacketSeam.hpp"

namespace pl::replay {
namespace {

// `handle(this, NetworkIdentifier const&, Packet&)`: verified on 1.26.60.4 (slot 30 keeps x0 as
// this and moves x2 into x0 for the call), and the same shape the reference implementation hooks.
using HandleFn = void (*)(void *self, const void *networkIdentifier, void *packet);

PacketCapture *g_capture = nullptr;
HandleFn g_originalHandle = nullptr;

void HandleDetour(void *self, const void *networkIdentifier, void *packet) {
  // Publish the handler and its connection for a player to dispatch through.
  PacketHandlerRegistry::Publish(self, networkIdentifier);
  if (g_capture != nullptr) {
    g_capture->OnPacket(packet);
  }
  if (g_originalHandle != nullptr) {
    g_originalHandle(self, networkIdentifier, packet);
  }
}

}  // namespace

bool InstallPacketCaptureHook(PacketCapture *capture, std::string &error) {
  if (capture == nullptr) {
    error = "no capture to feed";
    return false;
  }
  if (g_originalHandle != nullptr) {
    error = "the packet hook is already installed";
    return false;
  }

  const PacketSeam seam = ResolvePacketSeam("libminecraftpe.so");
  if (!seam.complete()) {
    error = "the packet seam did not resolve (ClientNetworkHandler slots 30/92)";
    return false;
  }

  void *original = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(seam.handle),
                       reinterpret_cast<void *>(&HandleDetour), &original,
                       pl::memory::HookPriority::Normal, "ReplayPacketHandle") != 0 ||
      original == nullptr) {
    error = "the detour was refused";
    return false;
  }

  g_capture = capture;
  g_originalHandle = reinterpret_cast<HandleFn>(original);
  return true;
}

void RemovePacketCaptureHook() {
  g_capture = nullptr;
  PacketHandlerRegistry::Clear();
  if (g_originalHandle == nullptr) return;
  const PacketSeam seam = ResolvePacketSeam("libminecraftpe.so");
  if (seam.handle != 0) {
    pl::memory::unhook(reinterpret_cast<void *>(seam.handle),
                       reinterpret_cast<void *>(&HandleDetour));
  }
  g_originalHandle = nullptr;
}

}  // namespace pl::replay
