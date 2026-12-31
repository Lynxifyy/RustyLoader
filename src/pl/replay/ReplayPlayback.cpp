#include "pl/replay/ReplayPlayback.hpp"

#include <utility>

#include "pl/memory/Vtable.hpp"
#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/PacketHandlerRegistry.hpp"
#include "pl/replay/PacketSeam.hpp"
#include "pl/replay/PacketSeamDispatcher.hpp"

namespace pl::replay {
namespace {

constexpr std::string_view kModule = "libminecraftpe.so";

}  // namespace

std::unique_ptr<PacketDispatcher> MakeDevicePacketDispatcher() {
  const PacketSeam seam = ResolvePacketSeam(kModule);
  PacketCodecOps ops{&pl::memory::resolveVtable};
  return std::make_unique<PacketSeamDispatcher>(seam, ops, std::string(kModule),
                                                &PacketHandlerRegistry::Provide);
}

bool ReplayPlaybackRuntime::Load(const std::string &path, std::string &error) {
  Crpl2ReadResult read;
  if (!ReadCrpl2File(path, read, error)) return false;
  auto playback = std::make_unique<Crpl2Playback>(read);
  if (!playback->ok()) {
    error = playback->error();
    return false;
  }
  dispatcher_ = MakeDevicePacketDispatcher();
  player_ = std::make_unique<Crpl2Player>(*playback, *dispatcher_);
  playback_ = std::move(playback);
  error.clear();
  return true;
}

bool ReplayPlaybackRuntime::Seek(std::uint64_t tick, std::string &error) {
  if (!player_) {
    error = "no replay loaded";
    return false;
  }
  return player_->Seek(tick, error);
}

bool ReplayPlaybackRuntime::PlayToEnd(std::string &error) {
  if (!player_) {
    error = "no replay loaded";
    return false;
  }
  return player_->PlayToEnd(error);
}

}  // namespace pl::replay
