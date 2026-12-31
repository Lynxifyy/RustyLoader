#include "pl/replay/ReplayUiModel.hpp"

#include <algorithm>
#include <utility>

namespace pl::replay {

bool ReplayUiModel::LoadFromResult(std::string_view name, const Crpl2ReadResult &result,
                                   std::string &error) {
  Crpl2Playback playback(result);
  if (!playback.ok()) {
    info_ = ReplayUiInfo{};
    info_.name = std::string(name);
    info_.error = playback.error();
    playback_.reset();
    state_ = ReplayUiState::Idle;
    position_ = 0;
    error = playback.error();
    return false;
  }
  info_.name = std::string(name);
  info_.valid = true;
  info_.error.clear();
  info_.firstTick = playback.firstTick();
  info_.lastTick = playback.lastTick();
  info_.packets = playback.packetCount();
  info_.blockChanges = playback.blockChangeCount();
  info_.environments = playback.environmentCount();
  info_.complete = result.complete;
  playback_.emplace(std::move(playback));
  state_ = ReplayUiState::Idle;
  position_ = info_.firstTick;
  lastError_.clear();
  error.clear();
  return true;
}

bool ReplayUiModel::Load(std::string_view name, std::string_view bytes, std::string &error) {
  Crpl2ReadResult result;
  std::string parseError;
  if (!ReadCrpl2(bytes, result, parseError)) {
    info_ = ReplayUiInfo{};
    info_.name = std::string(name);
    info_.error = parseError;
    playback_.reset();
    state_ = ReplayUiState::Idle;
    position_ = 0;
    error = parseError;
    return false;
  }
  return LoadFromResult(name, result, error);
}

void ReplayUiModel::SetPlaybackHook(PlaybackHook hook) { hook_ = std::move(hook); }

void ReplayUiModel::DispatchCurrent() {
  if (!hook_ || !loaded()) return;
  std::string error;
  if (hook_(position_, error)) {
    lastError_.clear();
    return;
  }
  lastError_ = error.empty() ? "The game refused the replay" : error;
  if (state_ == ReplayUiState::Playing) state_ = ReplayUiState::Paused;
}

void ReplayUiModel::SetError(std::string_view name, std::string_view error) {
  info_ = ReplayUiInfo{};
  info_.name = std::string(name);
  info_.error = std::string(error);
  playback_.reset();
  state_ = ReplayUiState::Idle;
  position_ = 0;
}

void ReplayUiModel::Close() {
  info_ = ReplayUiInfo{};
  playback_.reset();
  state_ = ReplayUiState::Idle;
  position_ = 0;
  lastError_.clear();
}

std::uint64_t ReplayUiModel::durationTicks() const {
  if (!loaded() || info_.lastTick < info_.firstTick) return 0;
  return info_.lastTick - info_.firstTick;
}

const Crpl2Playback *ReplayUiModel::playback() const { return playback_ ? &*playback_ : nullptr; }

std::uint64_t ReplayUiModel::Seek(std::uint64_t tick) {
  if (!loaded()) return 0;
  position_ = std::clamp(tick, info_.firstTick, info_.lastTick);
  if (state_ == ReplayUiState::Playing || state_ == ReplayUiState::Finished) {
    state_ = ReplayUiState::Paused;
  }
  DispatchCurrent();
  return position_;
}

void ReplayUiModel::Play() {
  if (!loaded()) return;
  if (state_ == ReplayUiState::Finished) position_ = info_.firstTick;
  state_ = ReplayUiState::Playing;
  DispatchCurrent();
}

void ReplayUiModel::Pause() {
  if (state_ == ReplayUiState::Playing) state_ = ReplayUiState::Paused;
}

void ReplayUiModel::Stop() {
  if (!loaded()) return;
  state_ = ReplayUiState::Idle;
  position_ = info_.firstTick;
  lastError_.clear();
}

std::uint64_t ReplayUiModel::Advance(std::uint64_t ticks) {
  if (!loaded() || state_ != ReplayUiState::Playing) return position_;
  const std::uint64_t before = position_;
  position_ = std::min(position_ + ticks, info_.lastTick);
  if (position_ >= info_.lastTick) state_ = ReplayUiState::Finished;
  if (position_ != before) DispatchCurrent();
  return position_;
}

std::string ReplayUiModel::FormatTicks(std::uint64_t ticks) {
  const std::uint64_t totalSeconds = ticks / 20;
  const std::uint64_t minutes = totalSeconds / 60;
  const std::uint64_t seconds = totalSeconds % 60;
  std::string out = std::to_string(minutes) + ":";
  if (seconds < 10) out += "0";
  out += std::to_string(seconds);
  return out;
}

std::string ReplayUiModel::StatusText() const {
  if (!loaded()) return info_.error.empty() ? "No recording loaded" : info_.error;
  const char *state = "Idle";
  switch (state_) {
    case ReplayUiState::Idle: state = "Idle"; break;
    case ReplayUiState::Playing: state = "Playing"; break;
    case ReplayUiState::Paused: state = "Paused"; break;
    case ReplayUiState::Finished: state = "Finished"; break;
  }
  const std::uint64_t elapsed =
      position_ >= info_.firstTick ? position_ - info_.firstTick : 0;
  std::string out =
      std::string(state) + "  " + FormatTicks(elapsed) + " / " + FormatTicks(durationTicks());
  if (!lastError_.empty()) out += "  -  " + lastError_;
  return out;
}

std::string ReplayUiModel::MetadataText() const {
  if (!loaded()) return info_.error;
  std::string out = std::to_string(info_.packets) + " packets, " +
                    std::to_string(info_.blockChanges) + " block changes, " +
                    std::to_string(info_.environments) + " environment samples";
  out += "  ·  ticks " + std::to_string(info_.firstTick) + "-" + std::to_string(info_.lastTick);
  if (!info_.complete) out += "  ·  not closed cleanly";
  return out;
}

}  // namespace pl::replay
