#pragma once

/**
 * @file Crpl2Archive.hpp
 * @brief The {@code .crpl2} container: a versioned, per-segment-checksummed replay stream.
 *
 * <p>This is the recorder-side writer for the format the launcher defines in
 * {@code org.chimeramc.client.core.replay.format}. It is written alongside the existing {@code .crpl}
 * container, not instead of it, so a build that cannot read {@code .crpl2} still has a usable file.
 *
 * <p>The point of the format over {@code .crpl} is recoverability: every segment carries its own
 * length and CRC and is written as it arrives, so a recording cut off by a crash keeps every segment
 * up to the cut instead of losing the whole file at Stop. The footer is the only part written at the
 * end, and its absence is how a reader knows the file was not closed cleanly.
 *
 * <p>Little-endian, matching the launcher's reader byte for byte:
 * header {@code "CRP2" | u16 format | u16 codec | u64 start | u16 buildIdLen | buildId | u32 flags},
 * then per segment {@code 0xA5 | u8 type | u32 len | u32 crc | payload}, then the footer
 * {@code 0x5A 'I' 'D' 'X' | u32 count | u32 crc}.
 */

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace pl::replay {

inline constexpr std::uint16_t kCrpl2FormatVersion = 2;
inline constexpr std::uint16_t kCrpl2CodecVersion = 1;
inline constexpr std::uint8_t kCrpl2SegmentTag = 0xA5;
inline constexpr std::uint8_t kCrpl2FooterTag = 0x5A;
inline constexpr std::uint32_t kCrpl2MaxSegment = 256u * 1024u * 1024u;

/** Segment kinds. The numbers match the launcher's {@code Crpl2Format}. */
enum class Crpl2SegmentType : std::uint8_t {
  Timeline = 1,
  Snapshot = 2,
  ConfigEpoch = 3,
  Environment = 4,
  CameraTrack = 5,
  Bookmark = 6,
  Meta = 7,
  BlockChange = 8,
};

struct Crpl2Header {
  std::uint64_t startUnixMillis{0};
  std::string buildId;
  std::uint32_t flags{0};
};

/** CRC-32 (IEEE), the container's checksum; exposed so the reader shares one implementation. */
std::uint32_t Crpl2Crc32(std::string_view bytes);

/**
 * Classifies a packet by its stable name. {@code nullopt} means "do not record" (movement noise and
 * container UI); the rest map to the segment the recorder should write. Mirrors the launcher's
 * {@code PacketLifecycle} table.
 */
std::optional<Crpl2SegmentType> ClassifyPacketForReplay(std::string_view name);

/**
 * True for snapshots that are order-sensitive (crafting data, soft enums): a player keeps every
 * occurrence in order rather than only the latest. Everything else recorded as a snapshot is
 * latest-wins.
 */
bool IsSequenceSnapshot(std::string_view name);

/**
 * Encodes one packet as a segment payload: {@code tick u64 | id u32 | nameLen u16 | name |
 * payloadLen u32 | payload}. This is what a reader decodes to rebuild the packet.
 */
std::string EncodePacketRecord(std::uint64_t tick, std::uint32_t id, std::string_view name,
                               std::string_view payload);

/** Streaming writer for the {@code .crpl2} container. */
class Crpl2Writer {
 public:
  Crpl2Writer(const std::string &path, const Crpl2Header &header);
  ~Crpl2Writer();

  Crpl2Writer(const Crpl2Writer &) = delete;
  Crpl2Writer &operator=(const Crpl2Writer &) = delete;

  /** True when the file opened and its header was written. */
  bool ok() const { return ok_; }
  bool finished() const { return finished_; }

  bool Append(Crpl2SegmentType type, std::string_view payload, std::string &error);

  /** Writes the footer and closes. Idempotent; a second call is a no-op. */
  bool Finish(std::string &error);

 private:
  std::FILE *file_{nullptr};
  bool ok_{false};
  bool finished_{false};
  std::uint32_t segmentCount_{0};
};

}  // namespace pl::replay
