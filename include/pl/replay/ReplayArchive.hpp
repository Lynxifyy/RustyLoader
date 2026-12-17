#pragma once

/**
 * @file ReplayArchive.hpp
 * @brief The on-disk container for a recorded game session: a tick-indexed packet stream.
 *
 * <p>A game replay is the packet stream the client received, replayed into a synthetic world so the
 * game rebuilds the world itself. This header is only the container: it stores, in tick order, the
 * serialized packets (and the markers the recorder adds), with a checksum per record and one over
 * the file. The recorder writes it; the player reads it and re-dispatches the packets.
 *
 * <p>Design rules that matter:
 *   * **Tick order is enforced, not repaired.** A record whose tick is below the previous record's
 *     is rejected at write time. A player that silently re-sorted would hide a recorder bug behind
 *     a replay that plays slightly wrong, which is the hardest kind of defect to see.
 *   * **Every record is checksummed.** A single flipped byte in a packet payload makes the game
 *     deserialize nonsense; the reader refuses the file instead of feeding it to the client.
 *   * **The payload is opaque here.** Packet layout is the recorder's business; this container only
 *     carries bytes, so a game update changes the recorder, not the format.
 *
 * <p>The format is little-endian and versioned. A reader refuses a version it does not know rather
 * than guessing, and the footer carries the file checksum so a truncated file is caught before any
 * record is used.
 */

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace pl::replay {

/** What a record carries. The kind is stored, so a reader never has to infer it from the payload. */
enum class RecordKind : std::uint8_t {
  Packet = 0,
  TickBoundary = 1,
  Marker = 2,
};

/** The part of a recording that is known before the first packet. */
struct Header {
  std::string worldName;
  std::string levelId;
  std::uint64_t startUnixMillis{0};
};

struct Record {
  std::uint64_t tick{0};
  RecordKind kind{RecordKind::Packet};
  std::string payload;
};

/** What the launcher's library needs to list a recording without reading its packets. */
struct Summary {
  std::uint64_t tickCount{0};
  std::uint64_t recordCount{0};
  std::uint64_t startUnixMillis{0};
  std::string worldName;
  std::string levelId;
};

/** The current container version. A reader accepts this and nothing else. */
inline constexpr std::uint16_t kArchiveVersion = 1;

/** The largest payload a single record may carry; a packet larger than this is a recorder bug. */
inline constexpr std::uint32_t kMaxRecordPayload = 8u * 1024u * 1024u;

/** A sane ceiling on record count, so a corrupt header cannot ask for an unbounded allocation. */
inline constexpr std::uint64_t kMaxRecordCount = 64ull * 1024ull * 1024ull;

class Writer {
 public:
  explicit Writer(Header header);

  /**
   * Appends a record. Fails (and writes nothing) when the tick goes backwards, the payload is over
   * the ceiling, or the writer was already finished.
   */
  bool append(std::uint64_t tick, RecordKind kind, std::string_view payload, std::string &error);

  /** Serializes the whole recording. The writer may not append afterwards. */
  bool finish(std::string &out, std::string &error);

  std::uint64_t recordCount() const { return records_.size(); }
  std::uint64_t tickCount() const { return tickCount_; }

 private:
  Header header_;
  std::vector<Record> records_;
  std::uint64_t tickCount_{0};
  bool finished_{false};
};

/**
 * Parses a recording. On failure @p error says what was wrong and the outputs are left empty.
 * The whole file is verified before any record is returned, so a caller can trust every payload.
 */
bool Read(std::string_view bytes, Summary &summary, std::vector<Record> &records, std::string &error);

/** Reads only the header and the summary; the packet records are not materialised. */
bool ReadSummary(std::string_view bytes, Summary &summary, std::string &error);

/** Writes @p content to @p path atomically (temporary sibling, then rename). */
bool WriteFile(const std::string &path, std::string_view content, std::string &error);

}  // namespace pl::replay
