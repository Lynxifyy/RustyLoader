#pragma once

/**
 * @file Crpl2Playback.hpp
 * @brief Turns a read {@code .crpl2} into the ordered packets a player dispatches to rebuild a world.
 *
 * <p>Recording order is not playback order. The handshake has to go first, a registry is only needed
 * in its latest form, order-sensitive state (crafting data, soft enums) keeps every occurrence, and
 * the timeline events replay up to the tick being viewed. This model sorts a file into those buckets
 * and answers "what do I dispatch to show tick T", so the pacing and the packet construction (which
 * need the game) stay out of the rules that can be tested on the host.
 */

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "pl/replay/Crpl2Reader.hpp"
#include "pl/replay/Crpl2WorldRecords.hpp"

namespace pl::replay {

/** One decoded packet from a segment. */
struct PlaybackPacket {
  std::uint64_t tick{0};
  std::uint32_t id{0};
  std::string name;
  std::string body;
};

/** The world state a player applies at a tick: block deltas in order and the latest environment. */
struct WorldPlan {
  std::vector<BlockChangeRecord> blockChanges;
  bool hasEnvironment{false};
  EnvironmentRecord environment;
};

/** Decodes a packet segment payload ({@code tick|id|name|body}). False on a malformed record. */
bool DecodePacketRecord(std::string_view payload, PlaybackPacket &out);

/** The playback rules over one read container. Pure; no game types. */
class Crpl2Playback {
 public:
  explicit Crpl2Playback(const Crpl2ReadResult &read);

  bool ok() const { return ok_; }
  const std::string &error() const { return error_; }

  /**
   * The packets to dispatch to render @p targetTick, in application order: the handshake, then the
   * latest snapshot of each registry at or before the tick, then the ordered events up to the tick.
   */
  std::vector<PlaybackPacket> Plan(std::uint64_t targetTick) const;

  std::uint64_t firstTick() const { return firstTick_; }
  std::uint64_t lastTick() const { return lastTick_; }
  std::size_t packetCount() const { return packets_; }
  std::size_t blockChangeCount() const { return blockChanges_; }
  std::size_t environmentCount() const { return environments_; }
  std::size_t bookmarkCount() const { return bookmarks_; }

  const std::vector<BlockChangeRecord> &blockChanges() const { return blockChangeRecords_; }
  const std::vector<EnvironmentRecord> &environments() const { return environmentRecords_; }
  const std::vector<BookmarkRecord> &bookmarks() const { return bookmarkRecords_; }

  /** Block deltas up to @p tick, in recorded order. */
  std::vector<BlockChangeRecord> BlockChangesUpTo(std::uint64_t tick) const;

  /** The world state to show at @p tick: block deltas up to it and the latest environment. */
  WorldPlan PlanWorld(std::uint64_t tick) const;

 private:
  bool ok_{false};
  std::string error_;
  bool hasTick_{false};
  std::uint64_t firstTick_{0};
  std::uint64_t lastTick_{0};
  std::size_t packets_{0};
  std::size_t blockChanges_{0};
  std::size_t environments_{0};
  std::size_t bookmarks_{0};
  std::vector<PlaybackPacket> config_;
  std::map<std::string, std::vector<PlaybackPacket>> latestSnapshots_;
  std::vector<PlaybackPacket> ordered_;
  std::vector<BlockChangeRecord> blockChangeRecords_;
  std::vector<EnvironmentRecord> environmentRecords_;
  std::vector<BookmarkRecord> bookmarkRecords_;
};

}  // namespace pl::replay
