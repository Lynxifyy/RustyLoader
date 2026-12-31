#include "pl/replay/SeamWorldSink.hpp"

namespace pl::replay {

SeamWorldSink::SeamWorldSink(WorldSeam seam, const WorldOffsets &offsets, void *level,
                             SetWeatherFn setWeather)
    : seam_(seam),
      signaturesVerified_(offsets.signaturesVerified),
      level_(level),
      setWeather_(setWeather) {}

bool SeamWorldSink::ready() const {
  return seam_.complete() && signaturesVerified_ && level_ != nullptr;
}

bool SeamWorldSink::SetBlock(std::int32_t x, std::int32_t y, std::int32_t z, std::int8_t layer,
                             std::int32_t blockHash, std::int8_t flags) {
  if (!ready()) return false;
  const auto setBlock = reinterpret_cast<SetBlockFn>(seam_.setBlock);
  return setBlock(level_, x, y, z, layer, blockHash, flags);
}

bool SeamWorldSink::SetEnvironment(std::int32_t worldTime, float rainLevel, float rainTarget,
                                   float lightningLevel, float lightningTarget) {
  if (!ready() || setWeather_ == nullptr) return false;
  const auto setTime = reinterpret_cast<SetTimeFn>(seam_.setTime);
  setTime(level_, worldTime);
  setWeather_(level_, rainLevel, rainTarget, lightningLevel, lightningTarget);
  return true;
}

std::unique_ptr<WorldSink> MakeSeamWorldSink(WorldSeam seam, const WorldOffsets &offsets, void *level,
                                             SetWeatherFn setWeather) {
  std::unique_ptr<WorldSink> sink =
      std::make_unique<SeamWorldSink>(seam, offsets, level, setWeather);
  if (!static_cast<SeamWorldSink *>(sink.get())->ready()) return nullptr;
  return sink;
}

}  // namespace pl::replay
