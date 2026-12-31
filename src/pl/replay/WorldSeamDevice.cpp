/**
 * @file WorldSeamDevice.cpp
 * @brief Binds the world seam to the device's vtable resolver.
 *
 * <p>Kept apart from WorldSeam.cpp so the seam's rules (all-or-nothing) are compiled and tested on
 * the host without the RTTI scanner, which is ARM-only.
 */

#include "pl/replay/WorldSeam.hpp"

#include "pl/memory/Vtable.hpp"

namespace pl::replay {

WorldSeam ResolveWorldSeam(const WorldOffsets &offsets, std::string_view moduleName) {
  return ResolveWorldSeamWith(&pl::memory::resolveVtableFunction, offsets, moduleName);
}

}  // namespace pl::replay
