#include "pl/replay/ReplayPlaybackDevice.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "pl/memory/Vtable.hpp"
#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/PacketHandlerRegistry.hpp"
#include "pl/replay/PacketSeam.hpp"
#include "pl/replay/PacketSeamDispatcher.hpp"
#include "pl/replay/WorldSeam.hpp"

namespace pl::replay {
namespace {

constexpr std::string_view kModuleName = "libminecraftpe.so";

}  // namespace

std::shared_ptr<ReplayPlaybackController> MakeDeviceReplayPlayback(
    const Crpl2Playback &playback, const WorldOffsets &offsets, void *level, SetWeatherFn setWeather,
    std::string &reason) {
  const PacketSeam seam = ResolvePacketSeam(kModuleName);
  if (!seam.complete()) {
    reason = "The packet seam did not resolve on this build";
    return nullptr;
  }

  PacketCodecOps ops{&pl::memory::resolveVtable};
  auto dispatcher = std::make_unique<PacketSeamDispatcher>(
      seam, ops, std::string(kModuleName), &PacketHandlerRegistry::Provide);

  std::unique_ptr<WorldSink> sink;
  if (offsets.valid() && level != nullptr) {
    const WorldSeam worldSeam = ResolveWorldSeam(offsets, kModuleName);
    auto candidate = std::make_unique<SeamWorldSink>(worldSeam, offsets, level, setWeather);
    if (candidate->ready()) sink = std::move(candidate);
  }
  if (!sink) sink = std::make_unique<RefusingWorldSink>();

  return MakeReplayPlaybackController(playback, std::move(dispatcher), std::move(sink), reason);
}

}  // namespace pl::replay
