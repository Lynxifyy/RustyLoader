#pragma once

/**
 * @file ReplayPlaybackController.hpp
 * @brief Drives a recording into the game: packets through a dispatcher, the world through a sink.
 *
 * <p>This is the piece the Replay tab's Play and Seek call. It owns the dispatcher and the sink, so
 * the caller only keeps a {@link ReplayPlaybackController} alive. Showing a tick dispatches the
 * packets that rebuild it and then applies the world deltas; a refused packet stops the show and
 * reports the error.
 */

#include <cstdint>
#include <memory>
#include <string>

#include "pl/replay/Crpl2Playback.hpp"
#include "pl/replay/Crpl2Player.hpp"
#include "pl/replay/PacketDispatcher.hpp"
#include "pl/replay/WorldApplier.hpp"

namespace pl::replay {

/** A sink that refuses every write: used when only packets are available (no world offsets). */
class RefusingWorldSink final : public WorldSink {
 public:
  bool SetBlock(std::int32_t, std::int32_t, std::int32_t, std::int8_t, std::int32_t,
                std::int8_t) override {
    return false;
  }
  bool SetEnvironment(std::int32_t, float, float, float, float) override { return false; }
};

class ReplayPlaybackController {
 public:
  ReplayPlaybackController(const Crpl2Playback &playback,
                           std::unique_ptr<PacketDispatcher> dispatcher,
                           std::unique_ptr<WorldSink> sink);

  /** Shows @p tick: dispatches its packets, then applies the world. False on a refused packet. */
  bool Show(std::uint64_t tick, std::string &error);

  std::uint64_t position() const { return player_.position(); }
  const ApplyStats &lastWorld() const { return lastWorld_; }

 private:
  const Crpl2Playback &playback_;
  std::unique_ptr<PacketDispatcher> dispatcher_;
  std::unique_ptr<WorldSink> sink_;
  Crpl2Player player_;
  ApplyStats lastWorld_{};
};

/** Builds a controller, or returns nullptr with @p reason when a piece is missing. */
std::shared_ptr<ReplayPlaybackController> MakeReplayPlaybackController(
    const Crpl2Playback &playback, std::unique_ptr<PacketDispatcher> dispatcher,
    std::unique_ptr<WorldSink> sink, std::string &reason);

}  // namespace pl::replay
