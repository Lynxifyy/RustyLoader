/**
 * @file PacketCodec.cpp
 * @brief Packet <-> bytes through the packet's own vtable.
 */

#include "pl/replay/PacketCodec.hpp"

#include <utility>

namespace pl::replay {
namespace {

// `Packet::read` returns a result object by value through the hidden sret pointer (x8). The size is
// not published, so the buffer is generous: the game writes a status and an error string, never a
// whole packet.
struct ReadResult {
  std::array<std::byte, 256> bytes{};
};

void **VtableOf(const void *object) {
  return object != nullptr ? *static_cast<void ***>(const_cast<void *>(object)) : nullptr;
}

std::uintptr_t Slot(const void *object, std::size_t slot) {
  void **table = VtableOf(object);
  return table != nullptr ? reinterpret_cast<std::uintptr_t>(table[slot]) : 0;
}

}  // namespace

PacketCodec::PacketCodec(PacketCodecOps ops, std::string_view moduleName)
    : ops_(ops), module_(moduleName) {
  if (ops_.vtableOf == nullptr) return;
  writeStreamVtable_ = ops_.vtableOf("12BinaryStream", module_);
  readStreamVtable_ = ops_.vtableOf("20ReadOnlyBinaryStream", module_);
}

std::uint32_t PacketCodec::IdOf(const void *packet) const {
  const std::uintptr_t id = Slot(packet, kPacketIdSlot);
  if (id == 0) return 0;
  using Fn = std::int32_t (*)(const void *);
  return static_cast<std::uint32_t>(reinterpret_cast<Fn>(id)(packet));
}

bool PacketCodec::Serialize(const void *packet, std::string &out) const {
  out.clear();
  if (packet == nullptr || writeStreamVtable_ == 0) return false;
  const std::uintptr_t write = Slot(packet, kPacketWriteSlot);
  if (write == 0) return false;

  BinaryStream stream;
  stream.base.vtable = reinterpret_cast<void **>(writeStreamVtable_);
  stream.base.ownedBuffer.clear();
  stream.base.view = stream.base.ownedBuffer;
  stream.base.readPointer = 0;
  stream.base.overflow = false;
  stream.buffer = &stream.base.ownedBuffer;

  using Fn = void (*)(const void *, void *);
  reinterpret_cast<Fn>(write)(packet, &stream);
  out = stream.base.ownedBuffer;
  return !out.empty();
}

bool PacketCodec::Deserialize(void *packet, std::string_view bytes) const {
  if (packet == nullptr || readStreamVtable_ == 0) return false;
  const std::uintptr_t read = Slot(packet, kPacketReadSlot);
  if (read == 0) return false;

  ReadOnlyBinaryStream stream;
  stream.vtable = reinterpret_cast<void **>(readStreamVtable_);
  stream.ownedBuffer.clear();
  stream.view = bytes;
  stream.readPointer = 0;
  stream.overflow = false;

  using Fn = ReadResult (*)(void *, void *);
  const ReadResult result = reinterpret_cast<Fn>(read)(packet, &stream);
  (void)result;
  return !stream.overflow && stream.readPointer == stream.view.size();
}

bool PacketCodec::IsValid(const void *packet) const {
  const std::uintptr_t valid = Slot(packet, kPacketIsValidSlot);
  if (valid == 0) return false;
  using Fn = bool (*)(const void *);
  return reinterpret_cast<Fn>(valid)(packet);
}

}  // namespace pl::replay
