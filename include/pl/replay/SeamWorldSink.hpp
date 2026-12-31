#pragma once

/**
 * @file SeamWorldSink.hpp
 * @brief A {@link WorldSink} that calls the game through a resolved {@link WorldSeam}.
 *
 * <p>It is the device side of the world applier. Every call is gated: the seam must be complete, the
 * offsets pack must assert the signatures were verified, and a level pointer must be supplied.
 * Otherwise the sink refuses, so an unverified signature is never called. The weather setter is
 * separate from the seam because it lives on a different object and is not always recoverable.
 */

#include <cstdint>
#include <memory>

#include "pl/replay/WorldApplier.hpp"
#include "pl/replay/WorldOffsets.hpp"
#include "pl/replay/WorldSeam.hpp"

namespace pl::replay {

/** Candidate signatures, verified against the binary before {@code signaturesVerified} is set. */
using SetBlockFn = bool (*)(void *level, std::int32_t x, std::int32_t y, std::int32_t z,
                            std::int8_t layer, std::int32_t blockHash, std::int8_t flags);
using SetTimeFn = void (*)(void *level, std::int32_t worldTime);
using SetWeatherFn = void (*)(void *level, float rainLevel, float rainTarget, float lightningLevel,
                              float lightningTarget);

class SeamWorldSink final : public WorldSink {
 public:
  SeamWorldSink(WorldSeam seam, const WorldOffsets &offsets, void *level, SetWeatherFn setWeather);

  /** The seam is complete, the signatures are verified, and a level is present. */
  bool ready() const;

  bool SetBlock(std::int32_t x, std::int32_t y, std::int32_t z, std::int8_t layer,
                std::int32_t blockHash, std::int8_t flags) override;

  /** Applies the time and the weather together; refused when no weather setter is supplied. */
  bool SetEnvironment(std::int32_t worldTime, float rainLevel, float rainTarget,
                      float lightningLevel, float lightningTarget) override;

 private:
  WorldSeam seam_;
  bool signaturesVerified_;
  void *level_;
  SetWeatherFn setWeather_;
};

/** Returns nullptr when the sink is not ready, so a caller cannot hold a refusing sink. */
std::unique_ptr<WorldSink> MakeSeamWorldSink(WorldSeam seam, const WorldOffsets &offsets, void *level,
                                             SetWeatherFn setWeather);

}  // namespace pl::replay
