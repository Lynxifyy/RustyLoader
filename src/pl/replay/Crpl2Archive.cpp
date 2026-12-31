#include "pl/replay/Crpl2Archive.hpp"

#include <array>
#include <cstdio>
#include <initializer_list>

namespace pl::replay {
namespace {

/** CRC-32 (IEEE 802.3), the same polynomial and bit order as java.util.zip.CRC32. */
std::uint32_t Crc32(std::string_view bytes) {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      t[i] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xFFFFFFFFu;
  for (unsigned char b : bytes) c = table[(c ^ b) & 0xFFu] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

bool IsOneOf(std::string_view value, std::initializer_list<std::string_view> options) {
  for (std::string_view option : options) {
    if (option == value) return true;
  }
  return false;
}

void AppendU16(std::string &out, std::uint16_t value) {
  out.push_back(static_cast<char>(value & 0xFF));
  out.push_back(static_cast<char>((value >> 8) & 0xFF));
}

void AppendU32(std::string &out, std::uint32_t value) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}

void AppendU64(std::string &out, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xFF));
}

bool WriteAll(std::FILE *file, std::string_view bytes) {
  return bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
}

}  // namespace

std::uint32_t Crpl2Crc32(std::string_view bytes) { return Crc32(bytes); }

std::optional<Crpl2SegmentType> ClassifyPacketForReplay(std::string_view name) {
  if (IsOneOf(name, {"MoveAbsoluteActor", "MovePlayer", "NetworkChunkPublisherUpdate",
                     "ChunkRadiusUpdated", "ContainerOpen", "ContainerClose", "InventoryContent",
                     "InventorySlot", "ContainerSetData", "GuiDataPickItem", "UpdateTrade",
                     "UpdateEquip", "ItemStackResponse"})) {
    return std::nullopt;
  }
  if (IsOneOf(name, {"ResourcePacksInfo", "ResourcePackStack", "StartGame"})) {
    return Crpl2SegmentType::ConfigEpoch;
  }
  if (IsOneOf(name, {"AvailableActorIDList", "BiomeDefinitionList", "CreativeContent",
                     "AvailableCommands", "ItemRegistryPacket", "SyncActorProperty",
                     "DimensionDataPacket", "FeatureRegistryPacket", "CameraPresets",
                     "CompressedBiomeDefinitionListDeprecated", "TrimData", "VoxelShapesPacket",
                     "CameraSpline", "CameraAimAssistActorPriority", "CraftingData",
                     "UpdateSoftEnum", "CameraAimAssistPresets"})) {
    return Crpl2SegmentType::Snapshot;
  }
  return Crpl2SegmentType::Timeline;
}

bool IsSequenceSnapshot(std::string_view name) {
  return IsOneOf(name, {"CraftingData", "UpdateSoftEnum", "CameraAimAssistPresets"});
}

std::string EncodePacketRecord(std::uint64_t tick, std::uint32_t id, std::string_view name,
                               std::string_view payload) {
  std::string out;
  out.reserve(8 + 4 + 2 + name.size() + 4 + payload.size());
  AppendU64(out, tick);
  AppendU32(out, id);
  AppendU16(out, static_cast<std::uint16_t>(name.size()));
  out.append(name);
  AppendU32(out, static_cast<std::uint32_t>(payload.size()));
  out.append(payload);
  return out;
}

Crpl2Writer::Crpl2Writer(const std::string &path, const Crpl2Header &header) {
  file_ = std::fopen(path.c_str(), "wb");
  if (file_ == nullptr) return;
  std::string head;
  head.reserve(4 + 2 + 2 + 8 + 2 + header.buildId.size() + 4);
  head.append("CRP2");
  AppendU16(head, kCrpl2FormatVersion);
  AppendU16(head, kCrpl2CodecVersion);
  AppendU64(head, header.startUnixMillis);
  AppendU16(head, static_cast<std::uint16_t>(header.buildId.size()));
  head.append(header.buildId);
  AppendU32(head, header.flags);
  if (!WriteAll(file_, head)) {
    std::fclose(file_);
    file_ = nullptr;
    return;
  }
  ok_ = true;
}

Crpl2Writer::~Crpl2Writer() {
  if (file_ != nullptr) {
    std::string ignored;
    Finish(ignored);
  }
}

bool Crpl2Writer::Append(Crpl2SegmentType type, std::string_view payload, std::string &error) {
  if (file_ == nullptr || !ok_) {
    error = "the replay file is not open";
    return false;
  }
  if (finished_) {
    error = "the replay file is already finished";
    return false;
  }
  if (payload.size() > kCrpl2MaxSegment) {
    error = "segment payload is too large";
    return false;
  }
  std::string head;
  head.reserve(10);
  head.push_back(static_cast<char>(kCrpl2SegmentTag));
  head.push_back(static_cast<char>(static_cast<std::uint8_t>(type)));
  AppendU32(head, static_cast<std::uint32_t>(payload.size()));
  AppendU32(head, Crc32(payload));
  if (!WriteAll(file_, head) || !WriteAll(file_, payload)) {
    error = "could not write a replay segment";
    return false;
  }
  ++segmentCount_;
  error.clear();
  return true;
}

bool Crpl2Writer::Finish(std::string &error) {
  if (finished_) return true;
  if (file_ == nullptr || !ok_) {
    error = "the replay file is not open";
    return false;
  }
  std::string body;
  body.reserve(7);
  body.append("IDX");
  AppendU32(body, segmentCount_);
  std::string footer;
  footer.reserve(11);
  footer.push_back(static_cast<char>(kCrpl2FooterTag));
  footer.append(body);
  AppendU32(footer, Crc32(body));
  const bool wrote = WriteAll(file_, footer);
  std::fflush(file_);
  std::fclose(file_);
  file_ = nullptr;
  finished_ = true;
  if (!wrote) {
    error = "could not write the replay footer";
    return false;
  }
  error.clear();
  return true;
}

}  // namespace pl::replay
