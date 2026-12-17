/**
 * @file ReplayCommandHook.cpp
 * @brief The `sendToServer` detour that answers `/replay` and drops the packet.
 */

#include "pl/replay/ReplayCommandHook.hpp"

#include <string_view>

#include "pl/Logger.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/memory/Signature.hpp"
#include "pl/memory/Vtable.hpp"
#include "pl/replay/PacketCodec.hpp"
#include "pl/replay/ReplayCommand.hpp"
#include "pl/replay/ReplayRuntime.hpp"
#include "pl/runtime/GameHookRules.h"

namespace pl::replay {
namespace {

constexpr const char *kModuleName = "libminecraftpe.so";
/** `MinecraftPacketIds::CommandRequest`, from the generated table for this build. */
constexpr std::uint32_t kCommandRequestId = 77;

using SendToServerFn = void (*)(void *sender, void *packet);

PacketCodec g_codec({&pl::memory::resolveVtable}, kModuleName);
SendToServerFn g_original = nullptr;
bool g_installed = false;

/**
 * Reads the leading length-prefixed string of a serialized `CommandRequestPacket`.
 *
 * <p>The packet's own `write` puts the command string first, so the wire bytes are read rather than
 * a member offset: a layout change moves the member and leaves the wire format alone, and this way
 * the hook needs no offsets table for the packet body.
 */
bool ReadLeadingString(std::string_view bytes, std::string_view &out) {
  std::size_t offset = 0;
  std::uint32_t length = 0;
  int shift = 0;
  while (offset < bytes.size() && shift < 35) {
    const auto byte = static_cast<std::uint8_t>(bytes[offset++]);
    length |= static_cast<std::uint32_t>(byte & 0x7f) << shift;
    if ((byte & 0x80) == 0) break;
    shift += 7;
  }
  if (offset + length > bytes.size()) return false;
  out = bytes.substr(offset, length);
  return true;
}

void Detour(void *sender, void *packet) {
  if (packet != nullptr && g_codec.ready() && g_codec.IdOf(packet) == kCommandRequestId) {
    std::string bytes;
    std::string_view text;
    if (g_codec.Serialize(packet, bytes) && ReadLeadingString(bytes, text) &&
        IsReplayCommand(text)) {
      const std::string reply = RunReplayCommand(text);
      if (!reply.empty()) {
        // The answer also lands in the runtime status, which the Replay tab reads: chat output
        // needs a locally constructed TextPacket, which this build does not have yet.
        rustyLoaderLogger.info("Replay: {}", reply);
      }
      return;  // Swallowed: the server must never see a command it does not know.
    }
  }
  if (g_original != nullptr) g_original(sender, packet);
}

}  // namespace

bool InstallReplayCommandHook(std::string &error) {
  if (g_installed) return true;

  const auto signatures = pl::runtime::LoadConfiguredGameHookSignatures();
  if (!signatures.has_value() || signatures->sendToServerSig.empty()) {
    error = "the build's signature rules have no sendToServer pattern";
    return false;
  }
  const std::uintptr_t target =
      pl::memory::resolveSignature(signatures->sendToServerSig, kModuleName);
  if (target == 0) {
    error = "the sendToServer signature did not match this build";
    return false;
  }
  if (!pl::memory::isExecutableAddress(target, kModuleName)) {
    error = "the sendToServer signature resolved outside executable code";
    return false;
  }
  if (!g_codec.ready()) {
    error = "the packet stream vtables did not resolve";
    return false;
  }

  void *original = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(target), reinterpret_cast<void *>(&Detour),
                       &original, pl::memory::HookPriority::Normal, "ReplaySendToServer") != 0 ||
      original == nullptr) {
    error = "the sendToServer detour was refused";
    return false;
  }

  g_original = reinterpret_cast<SendToServerFn>(original);
  g_installed = true;
  rustyLoaderLogger.info("Replay: /replay is live (sendToServer at {:#x})", target);
  return true;
}

void RemoveReplayCommandHook() {
  if (!g_installed) return;
  const auto signatures = pl::runtime::LoadConfiguredGameHookSignatures();
  if (signatures.has_value() && !signatures->sendToServerSig.empty()) {
    const std::uintptr_t target =
        pl::memory::resolveSignature(signatures->sendToServerSig, kModuleName);
    if (target != 0) {
      pl::memory::unhook(reinterpret_cast<void *>(target), reinterpret_cast<void *>(&Detour));
    }
  }
  g_original = nullptr;
  g_installed = false;
}

bool IsReplayCommandHookInstalled() { return g_installed; }

}  // namespace pl::replay
