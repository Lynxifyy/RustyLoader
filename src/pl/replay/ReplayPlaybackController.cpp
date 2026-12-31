#include "pl/replay/ReplayPlaybackController.hpp"

#include <utility>

namespace pl::replay {

ReplayPlaybackController::ReplayPlaybackController(const Crpl2Playback &playback,
                                                   std::unique_ptr<PacketDispatcher> dispatcher,
                                                   std::unique_ptr<WorldSink> sink)
    : playback_(playback),
      dispatcher_(std::move(dispatcher)),
      sink_(std::move(sink)),
      player_(playback, *dispatcher_) {}

bool ReplayPlaybackController::Show(std::uint64_t tick, std::string &error) {
  if (!player_.Seek(tick, error)) return false;
  lastWorld_ = ApplyWorldAt(playback_, tick, *sink_);
  return true;
}

std::shared_ptr<ReplayPlaybackController> MakeReplayPlaybackController(
    const Crpl2Playback &playback, std::unique_ptr<PacketDispatcher> dispatcher,
    std::unique_ptr<WorldSink> sink, std::string &reason) {
  if (!playback.ok()) {
    reason = playback.error();
    return nullptr;
  }
  if (!dispatcher) {
    reason = "No packet dispatcher is available";
    return nullptr;
  }
  if (!sink) {
    reason = "No world sink is available";
    return nullptr;
  }
  return std::make_shared<ReplayPlaybackController>(playback, std::move(dispatcher),
                                                    std::move(sink));
}

}  // namespace pl::replay
