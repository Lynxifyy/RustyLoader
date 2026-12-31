#include "pl/replay/Crpl2Reader.hpp"

#include <fstream>
#include <iterator>
#include <utility>

namespace pl::replay {
namespace {

bool Take(std::string_view bytes, std::size_t &p, std::size_t n, std::string_view &out) {
  if (n > bytes.size() - p) return false;
  out = bytes.substr(p, n);
  p += n;
  return true;
}

bool U16(std::string_view b, std::size_t &p, std::uint16_t &v) {
  if (b.size() - p < 2) return false;
  v = static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p]) |
                                 (static_cast<std::uint16_t>(static_cast<std::uint8_t>(b[p + 1])) << 8));
  p += 2;
  return true;
}

bool U32(std::string_view b, std::size_t &p, std::uint32_t &v) {
  if (b.size() - p < 4) return false;
  v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 4;
  return true;
}

bool U64(std::string_view b, std::size_t &p, std::uint64_t &v) {
  if (b.size() - p < 8) return false;
  v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(b[p + i])) << (8 * i);
  p += 8;
  return true;
}

}  // namespace

bool ReadCrpl2(std::string_view bytes, Crpl2ReadResult &out, std::string &error) {
  out = Crpl2ReadResult{};
  error.clear();

  std::size_t p = 0;
  std::string_view magic;
  if (!Take(bytes, p, 4, magic) || magic != "CRP2") {
    error = "not a .crpl2 file";
    return false;
  }
  std::uint16_t format = 0;
  std::uint16_t codec = 0;
  if (!U16(bytes, p, format) || !U16(bytes, p, codec)) {
    error = "the .crpl2 header is truncated";
    return false;
  }
  if (format != kCrpl2FormatVersion) {
    error = "unsupported .crpl2 format " + std::to_string(format);
    return false;
  }
  if (codec != kCrpl2CodecVersion) {
    error = "unsupported .crpl2 codec " + std::to_string(codec);
    return false;
  }
  std::uint64_t start = 0;
  std::uint16_t buildLen = 0;
  std::string_view build;
  std::uint32_t flags = 0;
  if (!U64(bytes, p, start) || !U16(bytes, p, buildLen) || !Take(bytes, p, buildLen, build) ||
      !U32(bytes, p, flags)) {
    error = "the .crpl2 header is truncated";
    return false;
  }
  out.header.startUnixMillis = start;
  out.header.buildId.assign(build);
  out.header.flags = flags;

  while (true) {
    if (p >= bytes.size()) {
      // Cut before the footer: keep what we have, report not complete.
      return true;
    }
    const auto tag = static_cast<std::uint8_t>(bytes[p]);
    if (tag == kCrpl2SegmentTag) {
      ++p;
      if (p >= bytes.size()) return true;
      const auto type = static_cast<std::uint8_t>(bytes[p]);
      ++p;
      std::uint32_t length = 0;
      std::uint32_t storedCrc = 0;
      if (!U32(bytes, p, length) || !U32(bytes, p, storedCrc)) return true;
      std::string_view payload;
      if (!Take(bytes, p, length, payload)) return true;
      if (Crpl2Crc32(payload) != storedCrc) {
        out.hasCorrupt = true;
        out.corruptIndex = out.segments.size();
        return true;
      }
      Crpl2Segment segment;
      segment.type = static_cast<Crpl2SegmentType>(type);
      segment.payload.assign(payload);
      out.segments.push_back(std::move(segment));
      continue;
    }
    if (tag == kCrpl2FooterTag) {
      ++p;
      std::string_view marker;
      if (!Take(bytes, p, 3, marker) || marker != "IDX") {
        error = "the .crpl2 footer is malformed";
        return false;
      }
      std::uint32_t count = 0;
      std::uint32_t storedCrc = 0;
      if (!U32(bytes, p, count) || !U32(bytes, p, storedCrc)) return true;
      const std::size_t bodyStart = p - 11;  // "IDX" + count, the 7 bytes the footer CRC covers
      if (Crpl2Crc32(bytes.substr(bodyStart, 7)) != storedCrc) {
        error = "the .crpl2 footer checksum failed";
        return false;
      }
      if (count != out.segments.size()) {
        error = "the .crpl2 footer count does not match its segments";
        return false;
      }
      out.complete = true;
      return true;
    }
    error = "unknown tag in the .crpl2 stream";
    return false;
  }
}

bool ReadCrpl2File(const std::string &path, Crpl2ReadResult &out, std::string &error) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "could not open " + path;
    return false;
  }
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return ReadCrpl2(bytes, out, error);
}

}  // namespace pl::replay
