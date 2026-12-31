#pragma once

/**
 * @file Crpl2Player.hpp
 * @brief Drives a {@link Crpl2Playback} into a {@link PacketDispatcher}.
 *
 * <p>Seek-to-tick is the whole API: a player shows tick T by dispatching the handshake, the latest
 * registry at or before T, then the ordered events up to T, in that order. It is deterministic and
 * does not sleep; the device layer paces it with the tick clock. Keeping the pacing out means the
 * ordering is testable on the host.
 */

#include <cstdint>
#include <string>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/PacketDispatcher.hpp"

namespace pl::replay {

class Crpl2Player {
 public:
  Crpl2Player(const Crpl2Playback &playback, PacketDispatcher &dispatcher);

  bool ok() const { return playback_.ok(); }
  const std::string &error() const { return playback_.error(); }

  /** Dispatches what it takes to show @p tick, in order. Stops at the first refused packet. */
  bool Seek(std::uint64_t tick, std::string &error);

  /** Dispatches everything up to the last tick. */
  bool PlayToEnd(std::string &error);

  /** The tick the last successful Seek or PlayToEnd targeted. */
  std::uint64_t position() const { return position_; }

 private:
  const Crpl2Playback &playback_;
  PacketDispatcher &dispatcher_;
  std::uint64_t position_{0};
};

}  // namespace pl::replay
