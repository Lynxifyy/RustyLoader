#include "pl/replay/WorldOffsets.hpp"

#include <cctype>
#include <utility>

namespace pl::replay {
namespace {

void SkipWhitespace(std::string_view text, std::size_t &p) {
  while (p < text.size() && std::isspace(static_cast<unsigned char>(text[p]))) ++p;
}

bool ReadString(std::string_view text, std::size_t &p, std::string &out) {
  if (p >= text.size() || text[p] != '"') return false;
  ++p;
  out.clear();
  while (p < text.size() && text[p] != '"') {
    out.push_back(text[p++]);
  }
  if (p >= text.size()) return false;
  ++p;
  return true;
}

bool ReadUInt(std::string_view text, std::size_t &p, std::uint32_t &out) {
  if (p >= text.size() || !std::isdigit(static_cast<unsigned char>(text[p]))) return false;
  out = 0;
  while (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p]))) {
    out = out * 10u + static_cast<std::uint32_t>(text[p] - '0');
    ++p;
  }
  return true;
}

bool ReadBool(std::string_view text, std::size_t &p, bool &out) {
  if (text.substr(p, 4) == "true") {
    p += 4;
    out = true;
    return true;
  }
  if (text.substr(p, 5) == "false") {
    p += 5;
    out = false;
    return true;
  }
  return false;
}

}  // namespace

bool WorldOffsets::valid() const {
  return !blockClass.empty() && setBlockSlot != 0 && setTimeSlot != 0 && getTimeSlot != 0;
}

std::string ItaniumTypeName(std::string_view className) {
  return std::to_string(className.size()) + std::string(className);
}

bool ParseWorldOffsetsJson(std::string_view json, WorldOffsets &out, std::string &error) {
  WorldOffsets parsed;
  std::size_t p = 0;
  SkipWhitespace(json, p);
  if (p >= json.size() || json[p] != '{') {
    error = "the offsets pack is not a JSON object";
    return false;
  }
  ++p;
  while (true) {
    SkipWhitespace(json, p);
    if (p < json.size() && json[p] == '}') {
      ++p;
      break;
    }
    std::string key;
    if (!ReadString(json, p, key)) {
      error = "the offsets pack has a bad key";
      return false;
    }
    SkipWhitespace(json, p);
    if (p >= json.size() || json[p] != ':') {
      error = "the offsets pack is missing ':'";
      return false;
    }
    ++p;
    SkipWhitespace(json, p);

    if (p < json.size() && json[p] == '"') {
      std::string value;
      if (!ReadString(json, p, value)) {
        error = "the offsets pack has a bad string";
        return false;
      }
      if (key == "build") parsed.build = value;
      else if (key == "module") parsed.module = value;
      else if (key == "blockClass") parsed.blockClass = value;
    } else if (json.substr(p, 4) == "true" || json.substr(p, 5) == "false") {
      bool value = false;
      if (!ReadBool(json, p, value)) {
        error = "the offsets pack has a bad boolean";
        return false;
      }
      if (key == "signaturesVerified") parsed.signaturesVerified = value;
    } else {
      std::uint32_t value = 0;
      if (!ReadUInt(json, p, value)) {
        error = "the offsets pack has a bad number";
        return false;
      }
      if (key == "setBlockSlot") parsed.setBlockSlot = value;
      else if (key == "setTimeSlot") parsed.setTimeSlot = value;
      else if (key == "getTimeSlot") parsed.getTimeSlot = value;
    }

    SkipWhitespace(json, p);
    if (p < json.size() && json[p] == ',') {
      ++p;
      continue;
    }
    if (p < json.size() && json[p] == '}') {
      ++p;
      break;
    }
    error = "the offsets pack is missing ',' or '}'";
    return false;
  }

  if (!parsed.valid()) {
    error = "the offsets pack is missing a slot or a class";
    return false;
  }
  out = std::move(parsed);
  error.clear();
  return true;
}

}  // namespace pl::replay
