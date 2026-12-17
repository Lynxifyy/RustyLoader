#pragma once

/**
 * @file PacketCaptureHook.hpp
 * @brief Installs the detour that feeds PacketCapture from the game's inbound packet handler.
 *
 * <p>The target is `ClientNetworkHandler::handle` (vtable slot 30), resolved through RTTI. The
 * detour runs the capture first and the game's handler second: the handler may consume or release
 * the packet, and a replay must copy it while it is still valid.
 *
 * <p>Installation refuses when the seam does not resolve. Hooking a slot that turned out to be a
 * different function would detour unrelated engine code on the network thread.
 */

#include <string>

#include "pl/replay/PacketCapture.hpp"

namespace pl::replay {

/** Installs the detour for @p capture. Returns false with @p error when it refuses. */
bool InstallPacketCaptureHook(PacketCapture *capture, std::string &error);

/** Removes the detour. Safe to call when nothing is installed. */
void RemovePacketCaptureHook();

}  // namespace pl::replay
