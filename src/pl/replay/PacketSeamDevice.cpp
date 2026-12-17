/**
 * @file PacketSeamDevice.cpp
 * @brief Binds the packet seam to the device's vtable resolver.
 *
 * Kept apart from PacketSeam.cpp so the seam's rules (which slots, both-or-neither) are compiled and
 * tested on the host without the RTTI scanner, which is ARM-only.
 */

#include "pl/replay/PacketSeam.hpp"

#include "pl/memory/Vtable.hpp"

namespace pl::replay {

PacketSeam ResolvePacketSeam(std::string_view moduleName) {
  return ResolvePacketSeamWith(&pl::memory::resolveVtableFunction, moduleName);
}

}  // namespace pl::replay
