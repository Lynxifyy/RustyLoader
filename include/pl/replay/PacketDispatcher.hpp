#pragma once

/**
 * @file PacketDispatcher.hpp
 * @brief The seam a player hands one rebuilt packet to.
 *
 * <p>Kept as an interface so the player's ordering and seek rules can be tested on the host with a
 * fake, while the device implementation (construct the packet, deserialize, call the game's handler)
 * lives in PacketSeamDispatcher and needs the game.
 */

#include <string>

#include "pl/replay/Crpl2Playback.hpp"

namespace pl::replay {

class PacketDispatcher {
 public:
  virtual ~PacketDispatcher() = default;

  /** Injects @p packet. False with @p error when the game refused or could not rebuild it. */
  virtual bool Dispatch(const PlaybackPacket &packet, std::string &error) = 0;
};

}  // namespace pl::replay
