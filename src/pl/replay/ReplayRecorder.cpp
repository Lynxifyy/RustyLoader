/**
 * @file ReplayRecorder.cpp
 * @brief The recording state machine described in ReplayRecorder.hpp.
 */

#include "pl/replay/ReplayRecorder.hpp"

#include <cctype>

namespace pl::replay {
namespace {

/** Keeps a world name usable as a file name without dropping it entirely. */
std::string Sanitize(std::string_view name) {
  std::string out;
  out.reserve(name.size());
  for (const char ch : name) {
    const auto c = static_cast<unsigned char>(ch);
    out.push_back(std::isalnum(c) || ch == '-' || ch == '_' ? ch : '-');
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? std::string("world") : out;
}

}  // namespace

Recorder::Recorder(Config config, Validator validator)
    : config_(std::move(config)), validator_(std::move(validator)) {}

bool Recorder::Start(std::uint64_t startUnixMillis, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Recording || state_ == State::Paused) {
    error = "a recording is already running";
    return false;
  }
  if (config_.directory.empty()) {
    error = "no directory to record into";
    return false;
  }

  Header header;
  header.worldName = config_.worldName;
  header.levelId = config_.levelId;
  header.startUnixMillis = startUnixMillis;
  writer_ = std::make_unique<Writer>(std::move(header));

  tick_ = 0;
  stats_ = Stats{};
  pendingPath_ = config_.directory + "/" + Sanitize(config_.worldName) + "-" +
                 std::to_string(startUnixMillis) + ".crpl";
  state_ = State::Recording;
  error.clear();
  return true;
}

bool Recorder::AdvanceTo(std::uint64_t tick, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Recording && state_ != State::Paused) {
    error = "no recording is running";
    return false;
  }
  if (tick < tick_) {
    error = "the tick went backwards";
    return false;
  }
  tick_ = tick;
  stats_.ticks = tick + 1;
  error.clear();
  return true;
}

bool Recorder::Capture(RecordKind kind, std::string_view payload, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == State::Paused) {
    // A pause is deliberate, so its packets are ignored rather than counted as failures.
    error.clear();
    return true;
  }
  if (state_ != State::Recording || writer_ == nullptr) {
    error = "no recording is running";
    return false;
  }
  if (stats_.accepted + stats_.dropped >= config_.maxRecords) {
    stats_.truncated = true;
    error = "the record limit was reached; the recording is truncated";
    return false;
  }
  if (validator_ && !validator_(payload)) {
    ++stats_.dropped;
    error = "the packet did not survive its round trip and was not written";
    return false;
  }
  if (!writer_->append(tick_, kind, payload, error)) return false;

  ++stats_.accepted;
  stats_.bytes += payload.size();
  error.clear();
  return true;
}

bool Recorder::Pause() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Recording) return false;
  state_ = State::Paused;
  return true;
}

bool Recorder::Resume() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ != State::Paused) return false;
  state_ = State::Recording;
  return true;
}

bool Recorder::Stop(std::string &outPath, std::string &error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if ((state_ != State::Recording && state_ != State::Paused) || writer_ == nullptr) {
    error = "no recording is running";
    return false;
  }

  // The container's tick count is the last record's tick, so a session that ended without a packet
  // would claim a shorter timeline than it had. A closing boundary at the current tick states the
  // real end, and it is harmless for a player (a boundary carries no payload).
  if (!writer_->append(tick_, RecordKind::TickBoundary, {}, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }

  std::string bytes;
  if (!writer_->finish(bytes, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }
  if (!WriteFile(pendingPath_, bytes, error)) {
    state_ = State::Idle;
    writer_.reset();
    return false;
  }

  outPath = pendingPath_;
  state_ = State::Finished;
  writer_.reset();
  error.clear();
  return true;
}

Recorder::Stats Recorder::stats() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

std::string Recorder::pendingPath() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return pendingPath_;
}

}  // namespace pl::replay
