#pragma once

/**
 * @file TickClock.hpp
 * @brief Turns elapsed milliseconds into the recording's tick timeline.
 *
 * <p>The archive is tick-indexed, so every record needs a tick even when the game's own tick is not
 * yet hooked. This clock derives one from a monotonic millisecond count at the game's 20 ticks per
 * second, which gives a monotonic, pause-free timeline. It is a fallback, not the truth: a game that
 * stalls for two seconds keeps ticking here while it does not tick there. When the game's tick seam
 * lands, it replaces this as the tick source and the difference disappears.
 *
 * <p>Kept pure so the arithmetic is tested on the host rather than trusted on a phone.
 */

#include <cstdint>

namespace pl::replay {

class TickClock {
 public:
  static constexpr std::uint64_t kMillisPerTick = 50;

  explicit TickClock(std::uint64_t startMillis, std::uint64_t millisPerTick = kMillisPerTick)
      : startMillis_(startMillis), millisPerTick_(millisPerTick == 0 ? kMillisPerTick : millisPerTick) {}

  /** The tick at @p nowMillis. Time before the start counts as tick 0 rather than going backwards. */
  std::uint64_t TickAt(std::uint64_t nowMillis) const {
    if (nowMillis <= startMillis_) return 0;
    return (nowMillis - startMillis_) / millisPerTick_;
  }

 private:
  std::uint64_t startMillis_;
  std::uint64_t millisPerTick_;
};

}  // namespace pl::replay
