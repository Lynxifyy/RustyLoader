#pragma once

/**
 * @file PacketCapture.hpp
 * @brief The adapter between the game's packet hook and the recorder.
 *
 * <p>The hook sees a `Packet&`. This turns it into a record: ask the packet for its id, refuse an id
 * this build has no row for, serialize the bytes, and hand them to the recorder, which applies the
 * round-trip check and the tick timeline. Every refusal is counted separately so a session can say
 * why it recorded less than it saw rather than just recording less.
 */

#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>

#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/ReplayRecorder.hpp"

namespace pl::replay {

class PacketCapture {
 public:
  struct Stats {
    std::uint64_t seen{0};
    std::uint64_t recorded{0};
    std::uint64_t unknownId{0};
    std::uint64_t unserializable{0};
  };

  /**
   * The tick the next record lands on. Called once per packet before it is written; without one the
   * recorder stays on tick 0 and the file has no timeline.
   */
  using TickSource = std::function<std::uint64_t()>;

  PacketCapture(Recorder &recorder, const PacketCodec &codec)
      : recorder_(recorder), codec_(codec) {}

  void SetTickSource(TickSource source) { tickSource_ = std::move(source); }

  /**
   * Offers one intercepted packet. True when its bytes were written to the recording.
   *
   * Safe to call with a null packet and while the recorder is idle or paused: both are counted as
   * seen and nothing is written.
   */
  bool OnPacket(const void *packet);

  const Stats &stats() const { return stats_; }

 private:
  Recorder &recorder_;
  const PacketCodec &codec_;
  TickSource tickSource_;
  Stats stats_{};
};

}  // namespace pl::replay
