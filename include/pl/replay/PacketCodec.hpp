#pragma once

/**
 * @file PacketCodec.hpp
 * @brief Turns a live game packet into bytes, and bytes back into a packet.
 *
 * <p>Everything a replay does to a packet goes through this: the recorder serializes the packet it
 * intercepted so it can store the bytes, and the player deserializes the stored bytes into a fresh
 * packet of the same id so the game can handle it.
 *
 * <p>The game exposes neither `Packet::write` nor `Packet::read` as a symbol, so both are reached
 * through the packet's own vtable. The slots are fixed by the class's ABI and verified on the
 * 1.26.60.4 build:
 *   * 2 — `getId()`
 *   * 3 — `getName()`
 *   * 8 — `write(BinaryStream&)`
 *   * 10 — `read(ReadOnlyBinaryStream&)`
 *   * 12 — `isValid()`
 *
 * <p>The stream objects are the game's own `BinaryStream` / `ReadOnlyBinaryStream` layouts, built on
 * the stack with their vptr written from the resolved vtable. Their constructors are not called and
 * their symbols are not needed: every member is default-initialisable, and the vtable is the only
 * thing a constructor would have supplied.
 *
 * <p>This mirrors the technique used by RadiantByte/bedrock-replay (MIT), which is the only public
 * evidence that the layout and slots work in practice.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace pl::replay {

/** The game's `ReadOnlyBinaryStream`, member for member. */
struct ReadOnlyBinaryStream {
  void **vtable{nullptr};
  std::string ownedBuffer;
  std::string_view view;
  std::uint64_t readPointer{0};
  bool overflow{false};
  std::array<std::byte, 7> padding{};
};

/** The game's `BinaryStream`: a read stream plus the buffer it writes into. */
struct BinaryStream {
  ReadOnlyBinaryStream base;
  std::string *buffer{nullptr};
};

#if defined(__ANDROID__)
// The game is built with libc++ (24-byte string); a drift here would corrupt memory silently, so the
// target build refuses to compile if these ever stop matching.
static_assert(sizeof(ReadOnlyBinaryStream) == 64, "ReadOnlyBinaryStream must match the game");
static_assert(sizeof(BinaryStream) == 72, "BinaryStream must match the game");
#endif

/** The vtable lookup, injected so the codec's rules can be tested off-device. */
struct PacketCodecOps {
  std::uintptr_t (*vtableOf)(std::string_view typeInfoName, std::string_view moduleName){nullptr};
};

class PacketCodec {
 public:
  PacketCodec(PacketCodecOps ops, std::string_view moduleName);

  /** Both stream vtables resolved: without them nothing can be written or read. */
  bool ready() const { return writeStreamVtable_ != 0 && readStreamVtable_ != 0; }

  /** The packet's id, or 0 when the packet or its vtable is unreadable. */
  std::uint32_t IdOf(const void *packet) const;

  /** Serializes @p packet into @p out. False when the packet is null or the vtable slot is empty. */
  bool Serialize(const void *packet, std::string &out) const;

  /**
   * Deserializes @p bytes into @p packet, which must be an object of the matching class. True only
   * when the stream was fully consumed and never overflowed — a partial read means the bytes and
   * the packet class disagree, which is exactly what a replay must not act on.
   */
  bool Deserialize(void *packet, std::string_view bytes) const;

  bool IsValid(const void *packet) const;

  std::uintptr_t writeStreamVtable() const { return writeStreamVtable_; }
  std::uintptr_t readStreamVtable() const { return readStreamVtable_; }

 private:
  PacketCodecOps ops_;
  std::string module_;
  std::uintptr_t writeStreamVtable_{0};
  std::uintptr_t readStreamVtable_{0};
};

/** Slot indices, exposed so the host test pins them. */
constexpr std::size_t kPacketIdSlot = 2;
constexpr std::size_t kPacketNameSlot = 3;
constexpr std::size_t kPacketWriteSlot = 8;
constexpr std::size_t kPacketReadSlot = 10;
constexpr std::size_t kPacketIsValidSlot = 12;

}  // namespace pl::replay
