/**
 * @file ReplaySession.cpp
 * @brief World-join/world-leave transitions.
 */

#include "pl/replay/ReplaySession.hpp"

#include <utility>

namespace pl::replay {

void ReplaySession::Pump(bool inWorld) {
  if (inWorld) {
    if (!autoStart_ || state_ != State::Idle) return;
    std::string error;
    if (hooks_.start && hooks_.start(error)) {
      state_ = State::Recording;
      lastError_.clear();
      ++starts_;
    } else {
      state_ = State::Failed;
      lastError_ = error.empty() ? "the recording did not start" : error;
    }
    return;
  }

  if (state_ == State::Recording) {
    std::string error;
    if (hooks_.stop && hooks_.stop(error)) {
      ++stops_;
      lastError_.clear();
    } else {
      lastError_ = error.empty() ? "the recording did not stop" : error;
    }
    state_ = State::Idle;
    return;
  }

  // A failed start returns to Idle once the player has left, so the next world gets a clean attempt
  // instead of inheriting the previous failure.
  if (state_ == State::Failed) {
    state_ = State::Idle;
  }
}

bool ReplaySession::StartNow(std::string &error) {
  if (state_ == State::Recording) {
    error = "a recording is already running";
    return false;
  }
  if (!hooks_.start || !hooks_.start(error)) {
    if (error.empty()) error = "the recording did not start";
    state_ = State::Failed;
    lastError_ = error;
    return false;
  }
  state_ = State::Recording;
  lastError_.clear();
  ++starts_;
  return true;
}

bool ReplaySession::StopNow(std::string &error) {
  if (state_ != State::Recording) {
    error = "nothing is recording";
    return false;
  }
  if (!hooks_.stop || !hooks_.stop(error)) {
    if (error.empty()) error = "the recording did not stop";
    lastError_ = error;
    state_ = State::Idle;
    return false;
  }
  state_ = State::Idle;
  lastError_.clear();
  ++stops_;
  return true;
}

}  // namespace pl::replay
