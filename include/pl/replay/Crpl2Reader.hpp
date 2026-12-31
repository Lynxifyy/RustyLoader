#pragma once

/**
 * @file Crpl2Reader.hpp
 * @brief Reads the {@code .crpl2} container the recorder writes.
 *
 * <p>The reader is deliberately forgiving about a cut-off file and strict about a corrupt one: it
 * keeps every complete segment up to the cut (a crash mid-recording is the format's whole point) but
 * refuses a segment whose CRC fails, so a flipped byte never reaches the game's deserializer. A file
 * with no footer is reported as not complete rather than as an error.
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "pl/replay/Crpl2Archive.hpp"

namespace pl::replay {

struct Crpl2Segment {
  Crpl2SegmentType type{Crpl2SegmentType::Timeline};
  std::string payload;
};

struct Crpl2ReadResult {
  /** True when the footer was present and its count and CRC agreed with the segments. */
  bool complete{false};
  Crpl2Header header;
  std::vector<Crpl2Segment> segments;
  /** True when a segment failed its CRC; segments before it are still valid. */
  bool hasCorrupt{false};
  std::size_t corruptIndex{0};
};

/**
 * Parses a whole container. Returns false (with @p error) only for an unusable header or framing;
 * a truncated or CRC-failed file returns true with the readable prefix and {@code complete=false}.
 */
bool ReadCrpl2(std::string_view bytes, Crpl2ReadResult &out, std::string &error);

/** Reads and parses a file. */
bool ReadCrpl2File(const std::string &path, Crpl2ReadResult &out, std::string &error);

}  // namespace pl::replay
