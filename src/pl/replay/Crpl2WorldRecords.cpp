#include "pl/replay/Crpl2WorldRecords.hpp"

#include <cstring>

namespace pl::replay {
namespace {

void PutU64(std::string &out, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> (8 * i))));
  }
}

void PutU32(std::string &out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> (8 * i))));
  }
}

void PutU16(std::string &out, std::uint16_t value) {
  for (int i = 0; i < 2; ++i) {
    out.push_back(static_cast<char>(static_cast<std::uint8_t>(value >> (8 * i))));
  }
}

void PutI32(std::string &out, std::int32_t value) { PutU32(out, static_cast<std::uint32_t>(value)); }

void PutI8(std::string &out, std::int8_t value) {
  out.push_back(static_cast<char>(static_cast<std::uint8_t>(value)));
}

void PutF32(std::string &out, float value) {
  std::uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  PutU32(out, bits);
}

bool ReadU64(std::string_view bytes, std::size_t &p, std::uint64_t &value) {
  if (bytes.size() - p < 8) return false;
  value = 0;
  for (int i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(bytes[p + i])) << (8 * i);
  }
  p += 8;
  return true;
}

bool ReadU32(std::string_view bytes, std::size_t &p, std::uint32_t &value) {
  if (bytes.size() - p < 4) return false;
  value = 0;
  for (int i = 0; i < 4; ++i) {
    value |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[p + i])) << (8 * i);
  }
  p += 4;
  return true;
}

bool ReadU16(std::string_view bytes, std::size_t &p, std::uint16_t &value) {
  if (bytes.size() - p < 2) return false;
  value = static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[p])) |
          static_cast<std::uint16_t>(static_cast<std::uint8_t>(bytes[p + 1])) << 8;
  p += 2;
  return true;
}

bool ReadI8(std::string_view bytes, std::size_t &p, std::int8_t &value) {
  if (bytes.size() - p < 1) return false;
  value = static_cast<std::int8_t>(static_cast<std::uint8_t>(bytes[p]));
  p += 1;
  return true;
}

bool ReadF32(std::string_view bytes, std::size_t &p, float &value) {
  std::uint32_t bits = 0;
  if (!ReadU32(bytes, p, bits)) return false;
  std::memcpy(&value, &bits, sizeof(value));
  return true;
}

}  // namespace

std::string EncodeBlockChangeRecord(const BlockChangeRecord &record) {
  std::string out;
  out.reserve(kBlockChangeRecordSize);
  PutU64(out, record.tick);
  PutI32(out, record.x);
  PutI32(out, record.y);
  PutI32(out, record.z);
  PutI8(out, record.layer);
  PutI32(out, record.blockHash);
  PutI8(out, record.flags);
  return out;
}

std::string EncodeEnvironmentRecord(const EnvironmentRecord &record) {
  std::string out;
  out.reserve(kEnvironmentRecordSize);
  PutU64(out, record.tick);
  PutI32(out, record.worldTime);
  PutF32(out, record.rainLevel);
  PutF32(out, record.rainTarget);
  PutF32(out, record.lightningLevel);
  PutF32(out, record.lightningTarget);
  return out;
}

bool DecodeBlockChangeRecord(std::string_view payload, BlockChangeRecord &out) {
  if (payload.size() < kBlockChangeRecordSize) return false;
  std::size_t p = 0;
  std::uint32_t x = 0, y = 0, z = 0, blockHash = 0;
  std::int8_t layer = 0, flags = 0;
  if (!ReadU64(payload, p, out.tick)) return false;
  if (!ReadU32(payload, p, x)) return false;
  if (!ReadU32(payload, p, y)) return false;
  if (!ReadU32(payload, p, z)) return false;
  if (!ReadI8(payload, p, layer)) return false;
  if (!ReadU32(payload, p, blockHash)) return false;
  if (!ReadI8(payload, p, flags)) return false;
  out.x = static_cast<std::int32_t>(x);
  out.y = static_cast<std::int32_t>(y);
  out.z = static_cast<std::int32_t>(z);
  out.layer = layer;
  out.blockHash = static_cast<std::int32_t>(blockHash);
  out.flags = flags;
  return true;
}

bool DecodeEnvironmentRecord(std::string_view payload, EnvironmentRecord &out) {
  if (payload.size() < kEnvironmentRecordSize) return false;
  std::size_t p = 0;
  std::uint32_t worldTime = 0;
  if (!ReadU64(payload, p, out.tick)) return false;
  if (!ReadU32(payload, p, worldTime)) return false;
  out.worldTime = static_cast<std::int32_t>(worldTime);
  if (!ReadF32(payload, p, out.rainLevel)) return false;
  if (!ReadF32(payload, p, out.rainTarget)) return false;
  if (!ReadF32(payload, p, out.lightningLevel)) return false;
  if (!ReadF32(payload, p, out.lightningTarget)) return false;
  return true;
}

std::string EncodeBookmarkRecord(const BookmarkRecord &record) {
  std::string out;
  PutU64(out, record.tick);
  const std::size_t length = record.name.size() > 255 ? 255 : record.name.size();
  PutU16(out, static_cast<std::uint16_t>(length));
  out.append(record.name.data(), length);
  return out;
}

bool DecodeBookmarkRecord(std::string_view payload, BookmarkRecord &out) {
  std::size_t p = 0;
  if (!ReadU64(payload, p, out.tick)) return false;
  std::uint16_t length = 0;
  if (!ReadU16(payload, p, length)) return false;
  if (length > payload.size() - p) return false;
  out.name.assign(payload.data() + p, length);
  return true;
}

}  // namespace pl::replay
