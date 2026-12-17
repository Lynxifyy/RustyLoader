#pragma once

/**
 * @file ReplayPacketTable.hpp
 * @brief The game build's packet ids, class names and object sizes, as generated data.
 *
 * <p>Replaying a recorded packet means constructing an object of the packet's own class and letting
 * the game deserialize into it, so the player needs three facts per id: the class name (to find the
 * constructor), the object size (to allocate it), and the id itself (to reject a payload whose id
 * this build does not know). Those are facts about a specific `libminecraftpe.so`, so the table is
 * generated per build by `tools/gen_replay_packet_table.py` and never hand-edited.
 *
 * <p>An id that is not in the table is a refusal, not a fallback: constructing a base `Packet` for
 * an unknown id would dispatch a packet the game cannot read.
 */

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace pl::replay {

struct PacketSpec {
  std::uint32_t id;
  std::uint16_t size;
  const char *name;
};

/** The game build the table was generated from, e.g. "1.26.60.4". */
std::string_view PacketTableVersion();

/** Number of packet ids in the table. */
std::size_t PacketSpecCount();

/** The row for @p id, or nullptr when this build has no such packet. */
const PacketSpec *FindPacket(std::uint32_t id);

/** Row @p index in id order, or nullptr when out of range. */
const PacketSpec *PacketSpecAt(std::size_t index);

}  // namespace pl::replay
