#pragma once

/**
 * @file ReplayUiModel.hpp
 * @brief The Replay tab's playback model: load a recording, inspect it, seek and transport.
 *
 * <p>Pure. It owns the decoded playback and a position in ticks; the menu draws it and the device
 * layer dispatches from it. Keeping the transport rules here means seek clamping, the play/pause/
 * finish transitions and the labels are host-tested without ImGui or the game.
 */

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Reader.hpp"

namespace pl::replay {

enum class ReplayUiState { Idle, Playing, Paused, Finished };

struct ReplayUiInfo {
  std::string name;
  bool valid{false};
  std::string error;
  std::uint64_t firstTick{0};
  std::uint64_t lastTick{0};
  std::size_t packets{0};
  std::size_t blockChanges{0};
  std::size_t environments{0};
  /** The container's footer was present, so the file was closed cleanly. */
  bool complete{false};
};

/** Shows a tick in the game. False with @p error when the game refused. */
using PlaybackHook = std::function<bool(std::uint64_t tick, std::string &error)>;

class ReplayUiModel {
 public:
  /** Parses @p bytes and loads it. False leaves the model unloaded with {@link info}'s error set. */
  bool Load(std::string_view name, std::string_view bytes, std::string &error);

  /** Loads an already-parsed container. */
  bool LoadFromResult(std::string_view name, const Crpl2ReadResult &result, std::string &error);

  void Close();

  /** Marks the model unloaded with an error, for a file that could not be read. */
  void SetError(std::string_view name, std::string_view error);

  /** Installs the game-side show; without it, seeking only previews the timeline. */
  void SetPlaybackHook(PlaybackHook hook);
  const std::string &lastError() const { return lastError_; }

  bool loaded() const { return info_.valid; }
  const ReplayUiInfo &info() const { return info_; }
  ReplayUiState state() const { return state_; }
  std::uint64_t position() const { return position_; }
  std::uint64_t durationTicks() const;

  const Crpl2Playback *playback() const;

  /** Clamps to the recording's tick range, pauses, and returns the tick now shown. */
  std::uint64_t Seek(std::uint64_t tick);

  /** Starts (or restarts from the first tick when finished). */
  void Play();
  void Pause();
  /** Returns to the first tick and stops. */
  void Stop();

  /** Advances while playing, stopping at the last tick. Returns the tick now shown. */
  std::uint64_t Advance(std::uint64_t ticks);

  std::string StatusText() const;
  std::string MetadataText() const;

  /** Ticks (20 per second) to {@code m:ss}. */
  static std::string FormatTicks(std::uint64_t ticks);

 private:
  ReplayUiInfo info_;
  std::optional<Crpl2Playback> playback_;
  ReplayUiState state_{ReplayUiState::Idle};
  std::uint64_t position_{0};
  PlaybackHook hook_;
  std::string lastError_;

  void DispatchCurrent();
};

}  // namespace pl::replay
