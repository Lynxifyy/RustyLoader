#pragma once

/**
 * @file WorldApplier.hpp
 * @brief Applies a {@code WorldPlan} to a world: block deltas in order, then the environment once.
 *
 * <p>The plan is pure data; the game operations are behind {@link WorldSink}, so the application
 * rules (ordering, skipping a repeated write, counting a failed one) are host-tested with a fake
 * sink. The device sink calls the native block-set and time-set functions; it is the only part that
 * needs the game.
 */

#include <cstddef>
#include <cstdint>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"

namespace pl::replay {

/** The game operations a replay needs. Implemented on device over the native seam. */
class WorldSink {
 public:
  virtual ~WorldSink() = default;

  /** Sets one block. @p layer 0 is the base layer; flags are as recorded. */
  virtual bool SetBlock(std::int32_t x, std::int32_t y, std::int32_t z, std::int8_t layer,
                        std::int32_t blockHash, std::int8_t flags) = 0;

  /** Sets the world time and weather. */
  virtual bool SetEnvironment(std::int32_t worldTime, float rainLevel, float rainTarget,
                              float lightningLevel, float lightningTarget) = 0;
};

struct ApplyStats {
  std::size_t blocksApplied{0};
  /** A write that repeated the last successful one at the same position, so it was not sent. */
  std::size_t blocksSkipped{0};
  bool environmentApplied{false};
};

/**
 * Applies @p plan: every block delta in order, skipping one that repeats the last successful write
 * to the same position, then the environment once. A failed write is not counted as applied and
 * does not become the "last" value, so a later identical delta is still sent.
 */
ApplyStats ApplyWorld(const WorldPlan &plan, WorldSink &sink);

/** Convenience: {@code ApplyWorld(playback.PlanWorld(tick), sink)}. */
ApplyStats ApplyWorldAt(const Crpl2Playback &playback, std::uint64_t tick, WorldSink &sink);

}  // namespace pl::replay
