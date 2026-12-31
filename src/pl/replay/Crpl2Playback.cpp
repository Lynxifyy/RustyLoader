#include "pl/replay/Crpl2Playback.hpp"

#include "pl/replay/Crpl2Archive.hpp"

namespace pl::replay {
namespace {

bool ReadU16(std::string_view b, std::size_t &p, std::uint16_t &v) {
  if (b.size() - p < 2) return false;
  v = static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p]) |
                                 (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p + 1])) << 8));
  p += 2;
  return true;
}

bool ReadU32(std::string_view b, std::size_t &p, std::uint32_t &v) {
  if (b.size() - p < 4) return false;
  v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 4;
  return true;
}

bool ReadU64(std::string_view b, std::size_t &p, std::uint64_t &v) {
  if (b.size() - p < 8) return false;
  v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 8;
  return true;
}

}  // namespace

bool DecodePacketRecord(std::string_view payload, PlaybackPacket &out) {
  std::size_t p = 0;
  if (!ReadU64(payload, p, out.tick)) return false;
  if (!ReadU32(payload, p, out.id)) return false;
  std::uint16_t nameLength = 0;
  if (!ReadU16(payload, p, nameLength)) return false;
  if (nameLength > payload.size() - p) return false;
  out.name.assign(payload.substr(p, nameLength));
  p += nameLength;
  std::uint32_t bodyLength = 0;
  if (!ReadU32(payload, p, bodyLength)) return false;
  if (bodyLength > payload.size() - p) return false;
  out.body.assign(payload.substr(p, bodyLength));
  return true;
}

Crpl2Playback::Crpl2Playback(const Crpl2ReadResult &read) {
  auto noteTick = [this](std::uint64_t tick) {
    if (!hasTick_) {
      hasTick_ = true;
      firstTick_ = tick;
      lastTick_ = tick;
    } else {
      if (tick < firstTick_) firstTick_ = tick;
      if (tick > lastTick_) lastTick_ = tick;
    }
  };

  for (const auto &segment : read.segments) {
    switch (segment.type) {
      case Crpl2SegmentType::BlockChange: {
        BlockChangeRecord record;
        if (!DecodeBlockChangeRecord(segment.payload, record)) {
          ok_ = false;
          error_ = "a block-change segment is malformed";
          return;
        }
        noteTick(record.tick);
        blockChangeRecords_.push_back(record);
        ++blockChanges_;
        break;
      }
      case Crpl2SegmentType::Environment: {
        EnvironmentRecord record;
        if (!DecodeEnvironmentRecord(segment.payload, record)) {
          ok_ = false;
          error_ = "an environment segment is malformed";
          return;
        }
        noteTick(record.tick);
        environmentRecords_.push_back(record);
        ++environments_;
        break;
      }
      case Crpl2SegmentType::Meta:
      case Crpl2SegmentType::CameraTrack:
        break;
      case Crpl2SegmentType::Bookmark: {
        BookmarkRecord record;
        if (!DecodeBookmarkRecord(segment.payload, record)) {
          ok_ = false;
          error_ = "a bookmark segment is malformed";
          return;
        }
        noteTick(record.tick);
        bookmarkRecords_.push_back(record);
        ++bookmarks_;
        break;
      }
      default: {
        PlaybackPacket packet;
        if (!DecodePacketRecord(segment.payload, packet)) {
          ok_ = false;
          error_ = "a packet segment is malformed";
          return;
        }
        noteTick(packet.tick);
        ++packets_;
        if (segment.type == Crpl2SegmentType::ConfigEpoch) {
          config_.push_back(packet);
        } else if (segment.type == Crpl2SegmentType::Snapshot && !IsSequenceSnapshot(packet.name)) {
          latestSnapshots_[packet.name].push_back(packet);
        } else {
          ordered_.push_back(packet);
        }
        break;
      }
    }
  }
  ok_ = true;
}

std::vector<BlockChangeRecord> Crpl2Playback::BlockChangesUpTo(std::uint64_t tick) const {
  std::vector<BlockChangeRecord> changes;
  changes.reserve(blockChangeRecords_.size());
  for (const auto &record : blockChangeRecords_) {
    if (record.tick <= tick) changes.push_back(record);
  }
  return changes;
}

WorldPlan Crpl2Playback::PlanWorld(std::uint64_t tick) const {
  WorldPlan plan;
  plan.blockChanges = BlockChangesUpTo(tick);
  for (const auto &record : environmentRecords_) {
    if (record.tick <= tick && (!plan.hasEnvironment || record.tick >= plan.environment.tick)) {
      plan.environment = record;
      plan.hasEnvironment = true;
    }
  }
  return plan;
}

std::vector<PlaybackPacket> Crpl2Playback::Plan(std::uint64_t targetTick) const {
  std::vector<PlaybackPacket> plan;
  plan.reserve(config_.size() + latestSnapshots_.size() + ordered_.size());
  for (const auto &packet : config_) plan.push_back(packet);
  for (const auto &entry : latestSnapshots_) {
    const PlaybackPacket *chosen = nullptr;
    for (const auto &packet : entry.second) {
      if (packet.tick <= targetTick) {
        chosen = &packet;
      } else {
        break;
      }
    }
    if (chosen != nullptr) plan.push_back(*chosen);
  }
  for (const auto &packet : ordered_) {
    if (packet.tick <= targetTick) {
      plan.push_back(packet);
    } else {
      break;
    }
  }
  return plan;
}

}  // namespace pl::replay
