#pragma once

/**
 * @file Crpl2WorldRecords.hpp
 * @brief Block-change and environment records, the two {@code .crpl2} segments that are not packets.
 *
 * <p>The world time/weather and block deltas are not carried by packets, so the native capture reads
 * them from game state and the recorder writes them as their own segments. The byte layout is the
 * launcher's {@code Crpl2PacketRecorder.onBlockChange/onEnvironment}, matched exactly:
 *
 * <pre>
 * BlockChange (26 bytes): tick u64 | x i32 | y i32 | z i32 | layer i8 | blockHash i32 | flags i8
 * Environment (28 bytes): tick u64 | worldTime i32 | rainLevel f32 | rainTarget f32 |
 *                          lightningLevel f32 | lightningTarget f32
 * </pre>
 *
 * <p>Little-endian, like the rest of the container.
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace pl::replay {

struct BlockChangeRecord {
  std::uint64_t tick{0};
  std::int32_t x{0};
  std::int32_t y{0};
  std::int32_t z{0};
  std::int8_t layer{0};
  std::int32_t blockHash{0};
  std::int8_t flags{0};
};

/** A named point on the timeline, written by `/replay bookmark <name>`. */
struct BookmarkRecord {
  std::uint64_t tick{0};
  std::string name;
};

struct EnvironmentRecord {
  std::uint64_t tick{0};
  std::int32_t worldTime{0};
  float rainLevel{0.0f};
  float rainTarget{0.0f};
  float lightningLevel{0.0f};
  float lightningTarget{0.0f};
};

inline constexpr std::size_t kBlockChangeRecordSize = 26;
inline constexpr std::size_t kEnvironmentRecordSize = 28;

std::string EncodeBlockChangeRecord(const BlockChangeRecord &record);
std::string EncodeBookmarkRecord(const BookmarkRecord &record);
std::string EncodeEnvironmentRecord(const EnvironmentRecord &record);
bool DecodeBlockChangeRecord(std::string_view payload, BlockChangeRecord &out);
bool DecodeBookmarkRecord(std::string_view payload, BookmarkRecord &out);
bool DecodeEnvironmentRecord(std::string_view payload, EnvironmentRecord &out);

}  // namespace pl::replay
