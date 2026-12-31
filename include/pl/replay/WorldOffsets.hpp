#pragma once

/**
 * @file WorldOffsets.hpp
 * @brief The block-set / world-time slots a replay needs, as a small pack the extractor can produce.
 *
 * <p>The Bedrock-Offsets extractor names Level's slots positionally and does not define setBlock or
 * setTime, so those indices come from the extractor's table plus a disassembly. This pack is the
 * hand-off: a tiny JSON object with the class and the three slot indices, plus a flag that the call
 * signatures were verified. A pack without the flag is refused, so an unverified signature never
 * gets called.
 *
 * <pre>
 * { "build": "1.26.60.4", "module": "libminecraftpe.so", "blockClass": "Level",
 *   "setBlockSlot": 123, "setTimeSlot": 45, "getTimeSlot": 46, "signaturesVerified": true }
 * </pre>
 */

#include <cstdint>
#include <string>
#include <string_view>

namespace pl::replay {

struct WorldOffsets {
  std::string build;
  std::string module{"libminecraftpe.so"};
  std::string blockClass{"Level"};
  std::uint32_t setBlockSlot{0};
  std::uint32_t setTimeSlot{0};
  std::uint32_t getTimeSlot{0};
  /** True only when the block-set/time signatures were checked against the binary. */
  bool signaturesVerified{false};

  /** All three slots are present and a class is named. */
  bool valid() const;
};

/** Parses the pack. Fails when a slot is missing/zero or the class is empty. */
bool ParseWorldOffsetsJson(std::string_view json, WorldOffsets &out, std::string &error);

/** The Itanium RTTI name for a plain class name, e.g. {@code "Level"} -> {@code "5Level"}. */
std::string ItaniumTypeName(std::string_view className);

}  // namespace pl::replay
