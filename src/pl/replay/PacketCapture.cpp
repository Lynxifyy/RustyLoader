/**
 * @file PacketCapture.cpp
 * @brief The hook-to-recorder adapter.
 */

#include "pl/replay/PacketCapture.hpp"

#include "pl/replay/ReplayPacketTable.hpp"

namespace pl::replay {

bool PacketCapture::OnPacket(const void *packet) {
  ++stats_.seen;
  if (packet == nullptr) return false;

  const std::uint32_t id = codec_.IdOf(packet);
  const PacketSpec *spec = id == 0 ? nullptr : FindPacket(id);
  if (spec == nullptr) {
    // A packet whose id this build has no row for cannot be rebuilt at playback time, so keeping
    // its bytes would produce a file that fails halfway through. Refuse it and say so.
    ++stats_.unknownId;
    return false;
  }

  std::string payload;
  if (!codec_.Serialize(packet, payload)) {
    ++stats_.unserializable;
    return false;
  }

  std::string error;
  if (tickSource_) {
    // A refused advance leaves the tick alone; with a monotonic source it cannot happen, and a
    // caller that supplies a regressing clock gets the previous tick rather than a corrupt file.
    recorder_.AdvanceTo(tickSource_(), error);
  }
  if (!recorder_.CapturePacket(id, spec->name, payload, error)) {
    return false;
  }
  ++stats_.recorded;
  return true;
}

}  // namespace pl::replay
