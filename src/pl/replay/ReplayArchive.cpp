/**
 * @file ReplayArchive.cpp
 * @brief Writer and reader for the replay container described in ReplayArchive.hpp.
 *
 * Layout, little-endian:
 * @code
 * "CRPL" | version u16 | reserved u16 | startUnixMillis u64
 * recordCount u64 | tickCount u64 | worldNameLen u32 | worldName
 * levelIdLen u32 | levelId
 * { tick u64 | kind u8 | pad u8 x3 | size u32 | payload | crc32 u32 } * recordCount
 * "CRPE" | fileCrc32 u32
 * @endcode
 * The per-record CRC covers the record header and its payload. The file CRC covers every byte
 * before the footer magic, so a truncated or edited file fails before a record is used.
 */

#include "pl/replay/ReplayArchive.hpp"

#include <array>
#include <cstring>
#include <filesystem>

#include "pl/memory/AtomicFileWrite.hpp"

namespace pl::replay {
namespace {

constexpr std::array<char, 4> kMagic{'C', 'R', 'P', 'L'};
constexpr std::array<char, 4> kFooterMagic{'C', 'R', 'P', 'E'};

constexpr std::size_t kFixedHeader = 4 + 2 + 2 + 8 + 8 + 8;
constexpr std::size_t kRecordHeader = 8 + 1 + 3 + 4;
constexpr std::size_t kFooter = 4 + 4;

constexpr std::uint32_t kCrcTableSeed = 0xEDB88320u;

const std::array<std::uint32_t, 256> &CrcTable() {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1u) ? (kCrcTableSeed ^ (c >> 1)) : (c >> 1);
      }
      t[i] = c;
    }
    return t;
  }();
  return table;
}

std::uint32_t Crc32(std::string_view bytes) {
  const auto &table = CrcTable();
  std::uint32_t crc = 0xFFFFFFFFu;
  for (const char ch : bytes) {
    crc = table[(crc ^ static_cast<std::uint8_t>(ch)) & 0xFFu] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

void PutU16(std::string &out, std::uint16_t v) {
  for (int i = 0; i < 2; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}

void PutU32(std::string &out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}

void PutU64(std::string &out, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}

/** A bounds-checked cursor. Every read fails rather than returning a partial value. */
class Cursor {
 public:
  explicit Cursor(std::string_view bytes) : bytes_(bytes) {}

  bool U8(std::uint8_t &v) {
    if (offset_ + 1 > bytes_.size()) return false;
    v = static_cast<std::uint8_t>(bytes_[offset_]);
    ++offset_;
    return true;
  }

  bool U16(std::uint16_t &v) {
    if (offset_ + 2 > bytes_.size()) return false;
    v = 0;
    for (int i = 0; i < 2; ++i) {
      v |= static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes_[offset_ + i])) << (8 * i);
    }
    offset_ += 2;
    return true;
  }

  bool U32(std::uint32_t &v) {
    if (offset_ + 4 > bytes_.size()) return false;
    v = 0;
    for (int i = 0; i < 4; ++i) {
      v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes_[offset_ + i])) << (8 * i);
    }
    offset_ += 4;
    return true;
  }

  bool U64(std::uint64_t &v) {
    if (offset_ + 8 > bytes_.size()) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) {
      v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(bytes_[offset_ + i])) << (8 * i);
    }
    offset_ += 8;
    return true;
  }

  bool Bytes(std::size_t count, std::string_view &v) {
    if (offset_ + count > bytes_.size()) return false;
    v = bytes_.substr(offset_, count);
    offset_ += count;
    return true;
  }

  bool Tag(const std::array<char, 4> &tag) {
    std::string_view v;
    return Bytes(tag.size(), v) && v == std::string_view(tag.data(), tag.size());
  }

  bool Skip(std::size_t count) {
    if (offset_ + count > bytes_.size()) return false;
    offset_ += count;
    return true;
  }

  std::size_t offset() const { return offset_; }

 private:
  std::string_view bytes_;
  std::size_t offset_{0};
};

bool Parse(std::string_view bytes, Summary &summary, std::vector<Record> *records, std::string &error) {
  summary = Summary{};
  if (records != nullptr) records->clear();

  if (bytes.size() < kFixedHeader + kFooter) {
    error = "replay file is shorter than its fixed header";
    return false;
  }

  Cursor cursor(bytes);
  if (!cursor.Tag(kMagic)) {
    error = "not a replay file (bad magic)";
    return false;
  }

  std::uint16_t version = 0;
  std::uint16_t reserved = 0;
  if (!cursor.U16(version) || !cursor.U16(reserved)) {
    error = "replay header is truncated";
    return false;
  }
  if (version != kArchiveVersion) {
    error = "unsupported replay version " + std::to_string(version);
    return false;
  }

  std::uint64_t recordCount = 0;
  std::uint64_t tickCount = 0;
  if (!cursor.U64(summary.startUnixMillis) || !cursor.U64(recordCount) || !cursor.U64(tickCount)) {
    error = "replay header is truncated";
    return false;
  }
  if (recordCount > kMaxRecordCount) {
    error = "replay declares an implausible record count";
    return false;
  }

  for (std::string *field : {&summary.worldName, &summary.levelId}) {
    std::uint32_t length = 0;
    if (!cursor.U32(length)) {
      error = "replay header is truncated";
      return false;
    }
    std::string_view value;
    if (length > bytes.size() || !cursor.Bytes(length, value)) {
      error = "replay header string overruns the file";
      return false;
    }
    field->assign(value);
  }

  summary.recordCount = recordCount;
  summary.tickCount = tickCount;

  const std::size_t footerOffset = bytes.size() - kFooter;
  std::uint64_t previousTick = 0;
  std::uint64_t lastTick = 0;
  bool havePrevious = false;
  if (records != nullptr) records->reserve(static_cast<std::size_t>(recordCount));

  for (std::uint64_t i = 0; i < recordCount; ++i) {
    Record record;
    std::uint8_t kind = 0;
    std::uint32_t size = 0;
    if (!cursor.U64(record.tick) || !cursor.U8(kind) || !cursor.Skip(3) || !cursor.U32(size)) {
      error = "record " + std::to_string(i) + " is truncated";
      return false;
    }
    if (size > kMaxRecordPayload) {
      error = "record " + std::to_string(i) + " declares an implausible payload size";
      return false;
    }
    if (kind > static_cast<std::uint8_t>(RecordKind::Marker)) {
      error = "record " + std::to_string(i) + " has an unknown kind";
      return false;
    }
    if (havePrevious && record.tick < previousTick) {
      error = "record " + std::to_string(i) + " goes back in time";
      return false;
    }

    std::string_view payload;
    std::uint32_t storedCrc = 0;
    if (!cursor.Bytes(size, payload) || !cursor.U32(storedCrc)) {
      error = "record " + std::to_string(i) + " is truncated";
      return false;
    }
    const std::size_t recordStart = cursor.offset() - (kRecordHeader + size + 4);
    const std::uint32_t actualCrc = Crc32(bytes.substr(recordStart, kRecordHeader + size));
    if (actualCrc != storedCrc) {
      error = "record " + std::to_string(i) + " failed its checksum";
      return false;
    }

    previousTick = record.tick;
    lastTick = record.tick;
    havePrevious = true;
    if (records != nullptr) {
      record.kind = static_cast<RecordKind>(kind);
      record.payload.assign(payload);
      records->push_back(std::move(record));
    }
  }

  if (cursor.offset() != footerOffset) {
    error = "replay has trailing bytes before the footer";
    return false;
  }
  if (!cursor.Tag(kFooterMagic)) {
    error = "replay footer is missing";
    return false;
  }
  std::uint32_t storedFileCrc = 0;
  if (!cursor.U32(storedFileCrc)) {
    error = "replay footer is truncated";
    return false;
  }
  if (Crc32(bytes.substr(0, footerOffset)) != storedFileCrc) {
    error = "replay file failed its checksum";
    return false;
  }

  // The header's tick count is what the player seeks with, so it must agree with the stream.
  const std::uint64_t countedTicks = havePrevious ? lastTick + 1 : 0;
  if (tickCount != countedTicks) {
    error = "replay tick count does not match its records";
    return false;
  }

  error.clear();
  return true;
}

}  // namespace

Writer::Writer(Header header) : header_(std::move(header)) {}

bool Writer::append(std::uint64_t tick, RecordKind kind, std::string_view payload, std::string &error) {
  if (finished_) {
    error = "the replay was already finished";
    return false;
  }
  if (payload.size() > kMaxRecordPayload) {
    error = "record payload is too large";
    return false;
  }
  if (!records_.empty() && tick < records_.back().tick) {
    error = "record goes back in time";
    return false;
  }
  if (records_.size() >= kMaxRecordCount) {
    error = "too many records";
    return false;
  }

  records_.push_back(Record{tick, kind, std::string(payload)});
  tickCount_ = tick + 1;
  return true;
}

bool Writer::finish(std::string &out, std::string &error) {
  if (finished_) {
    error = "the replay was already finished";
    return false;
  }

  std::string body;
  body.reserve(64 + records_.size() * 32);
  body.append(kMagic.data(), kMagic.size());
  PutU16(body, kArchiveVersion);
  PutU16(body, 0);
  PutU64(body, header_.startUnixMillis);
  PutU64(body, records_.size());
  PutU64(body, tickCount_);
  for (const std::string *field : {&header_.worldName, &header_.levelId}) {
    if (field->size() > 0xFFFFFFFFull) {
      error = "header string is too long";
      return false;
    }
    PutU32(body, static_cast<std::uint32_t>(field->size()));
    body.append(*field);
  }

  for (const Record &record : records_) {
    const std::size_t start = body.size();
    PutU64(body, record.tick);
    body.push_back(static_cast<char>(record.kind));
    body.append(3, '\0');
    PutU32(body, static_cast<std::uint32_t>(record.payload.size()));
    body.append(record.payload);
    PutU32(body, Crc32(std::string_view(body).substr(start)));
  }

  const std::uint32_t fileCrc = Crc32(body);
  body.append(kFooterMagic.data(), kFooterMagic.size());
  PutU32(body, fileCrc);

  out = std::move(body);
  finished_ = true;
  error.clear();
  return true;
}

bool Read(std::string_view bytes, Summary &summary, std::vector<Record> &records, std::string &error) {
  return Parse(bytes, summary, &records, error);
}

bool ReadSummary(std::string_view bytes, Summary &summary, std::string &error) {
  return Parse(bytes, summary, nullptr, error);
}

bool WriteFile(const std::string &path, std::string_view content, std::string &error) {
  if (pl::memory::WriteFileAtomically(std::filesystem::path(path), content)) {
    error.clear();
    return true;
  }
  error = "could not write " + path;
  return false;
}

}  // namespace pl::replay
