/**
 * @file ReplayController.cpp
 * @brief The start/stop ordering for one recording.
 */

#include "pl/replay/ReplayController.hpp"

#include <utility>

namespace pl::replay {

ReplayController::ReplayController(Recorder::Config config, Recorder::Validator validator,
                                   const PacketCodec &codec, Hooks hooks)
    : recorder_(std::move(config), std::move(validator)), codec_(codec), hooks_(std::move(hooks)) {}

bool ReplayController::Start(std::uint64_t startUnixMillis, std::string &error) {
  if (recording_) {
    error = "a recording is already running";
    return false;
  }
  if (!codec_.ready()) {
    error = "the packet codec has no stream vtables on this build";
    return false;
  }
  if (!hooks_.install) {
    error = "no hook installer was supplied";
    return false;
  }

  capture_ = std::make_unique<PacketCapture>(recorder_, codec_);
  if (!hooks_.install(capture_.get(), error)) {
    capture_.reset();
    return false;
  }

  if (!recorder_.Start(startUnixMillis, error)) {
    // The recorder refused after the hook was live: take the hook back out rather than capturing
    // into a recorder that never began.
    if (hooks_.remove) hooks_.remove();
    capture_.reset();
    return false;
  }

  recording_ = true;
  return true;
}

bool ReplayController::Stop(std::string &outPath, std::string &error) {
  if (!recording_) {
    error = "no recording is running";
    return false;
  }
  if (hooks_.remove) hooks_.remove();
  // The capture is kept: its counters describe the recording that was just written, and a caller
  // reporting "recorded 412 of 415" after Stop needs them.
  const bool stopped = recorder_.Stop(outPath, error);
  recording_ = false;
  return stopped;
}

bool ReplayController::CaptureBookmark(std::string_view name, std::string &error) {
  if (!recording_) {
    error = "no recording is running";
    return false;
  }
  return recorder_.CaptureBookmark(name, error);
}

bool ReplayController::Pause() { return recording_ && recorder_.Pause(); }

bool ReplayController::Resume() { return recording_ && recorder_.Resume(); }

void ReplayController::SetTickSource(PacketCapture::TickSource source) {
  if (capture_ != nullptr) capture_->SetTickSource(std::move(source));
}

}  // namespace pl::replay
