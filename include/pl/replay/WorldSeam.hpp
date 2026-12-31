#pragma once

/**
 * @file WorldSeam.hpp
 * @brief The block-set / world-time seam, resolved from a {@link WorldOffsets} pack.
 *
 * <p>All three slots are resolved together and the seam reports itself incomplete if any is
 * missing, so a sink never writes through a half-resolved seam. The RTTI name is derived from the
 * pack's class, so a relink moves the address and the slot index still holds.
 */

#include <cstdint>
#include <string_view>

#include "pl/replay/PacketSeam.hpp"
#include "pl/replay/WorldOffsets.hpp"

namespace pl::replay {

struct WorldSeam {
  std::uintptr_t setBlock{0};
  std::uintptr_t setTime{0};
  std::uintptr_t getTime{0};

  bool complete() const { return setBlock != 0 && setTime != 0 && getTime != 0; }
};

/** The same resolution through @p resolver; all-or-nothing. */
WorldSeam ResolveWorldSeamWith(SlotResolver resolver, const WorldOffsets &offsets,
                               std::string_view moduleName);

/** Device resolution through the module's vtable scanner. */
WorldSeam ResolveWorldSeam(const WorldOffsets &offsets,
                           std::string_view moduleName = "libminecraftpe.so");

}  // namespace pl::replay
