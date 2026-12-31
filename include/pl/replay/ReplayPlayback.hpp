#pragma once

/**
 * @file ReplayPlayback.hpp
 * @brief Loads a .crpl2 and plays it into the game. Device-only.
 *
 * <p>Wires the pieces together: the reader, the tick model, the player, and the device dispatcher
 * (real seam, real vtable lookup, and the handler the capture hook published). The pacing clock is
 * left to the caller; Seek/PlayToEnd are deterministic.
 */

#include <cstdint>
#include <memory>
#include <string>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Player.hpp"
#include "pl/replay/PacketDispatcher.hpp"

namespace pl::replay {

/** The device dispatcher: ResolvePacketSeam + resolveVtable + PacketHandlerRegistry::Provide. */
std::unique_ptr<PacketDispatcher> MakeDevicePacketDispatcher();

class ReplayPlaybackRuntime {
 public:
  bool Load(const std::string &path, std::string &error);
  bool Seek(std::uint64_t tick, std::string &error);
  bool PlayToEnd(std::string &error);

  const Crpl2Playback *playback() const { return playback_.get(); }

 private:
  std::unique_ptr<PacketDispatcher> dispatcher_;
  std::unique_ptr<Crpl2Playback> playback_;
  std::unique_ptr<Crpl2Player> player_;
};

}  // namespace pl::replay
