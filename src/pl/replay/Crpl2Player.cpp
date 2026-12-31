#include "pl/replay/Crpl2Player.hpp"

namespace pl::replay {

Crpl2Player::Crpl2Player(const Crpl2Playback &playback, PacketDispatcher &dispatcher)
    : playback_(playback), dispatcher_(dispatcher) {}

bool Crpl2Player::Seek(std::uint64_t tick, std::string &error) {
  if (!playback_.ok()) {
    error = playback_.error();
    return false;
  }
  const std::vector<PlaybackPacket> plan = playback_.Plan(tick);
  for (const auto &packet : plan) {
    if (!dispatcher_.Dispatch(packet, error)) return false;
  }
  position_ = tick;
  error.clear();
  return true;
}

bool Crpl2Player::PlayToEnd(std::string &error) {
  return Seek(playback_.lastTick(), error);
}

}  // namespace pl::replay
