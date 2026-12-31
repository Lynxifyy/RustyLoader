#include "pl/replay/PacketSeamDispatcher.hpp"

#include <cstring>
#include <new>
#include <utility>

#include "pl/replay/ReplayPacketTable.hpp"

namespace pl::replay {
namespace {

// `handle(this, NetworkIdentifier const&, Packet&)`; the same shape the capture hook detours.
using HandleFn = void (*)(void *self, const void *networkIdentifier, void *packet);

}  // namespace

PacketSeamDispatcher::PacketSeamDispatcher(PacketSeam seam, PacketCodecOps ops, std::string module,
                                           HandlerProvider provider)
    : seam_(seam), ops_(ops), codec_(ops, module), module_(std::move(module)), provider_(provider) {}

bool PacketSeamDispatcher::Dispatch(const PlaybackPacket &packet, std::string &error) {
  if (!seam_.complete()) {
    error = "the packet seam is not resolved";
    return false;
  }
  if (!codec_.ready()) {
    error = "the packet codec is not ready";
    return false;
  }
  const PacketSpec *spec = FindPacket(packet.id);
  if (spec == nullptr) {
    error = "the replay packet id is not in this build's table";
    return false;
  }
  if (spec->size < sizeof(void *)) {
    error = "the packet table row has an impossible size";
    return false;
  }
  if (ops_.vtableOf == nullptr) {
    error = "no packet vtable lookup";
    return false;
  }
  const std::uintptr_t vtable = ops_.vtableOf(spec->name, module_);
  if (vtable == 0) {
    error = std::string("no vtable for ") + spec->name;
    return false;
  }
  void *self = nullptr;
  const void *networkIdentifier = nullptr;
  if (provider_ == nullptr || !provider_(self, networkIdentifier)) {
    error = "the game's packet handler is not available";
    return false;
  }

  // The handler takes ownership (the capture hook notes it "may consume or release the packet"), so
  // the object is heap-allocated and not freed here. The vtable is written rather than a constructor
  // called, matching how the codec builds its stream objects.
  void *object = ::operator new(spec->size);
  std::memset(object, 0, spec->size);
  *reinterpret_cast<void **>(object) = reinterpret_cast<void *>(vtable);
  if (!codec_.Deserialize(object, packet.body)) {
    ::operator delete(object);
    error = std::string("the body did not deserialize into ") + spec->name;
    return false;
  }
  // A wrong table row or vtable would deserialize into a different class; refuse it before the game
  // handles a packet whose id does not match the recording.
  if (codec_.IdOf(object) != packet.id) {
    ::operator delete(object);
    error = "the rebuilt packet reports a different id";
    return false;
  }
  reinterpret_cast<HandleFn>(seam_.handle)(self, networkIdentifier, object);
  error.clear();
  return true;
}

}  // namespace pl::replay
