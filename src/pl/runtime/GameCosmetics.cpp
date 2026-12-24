#include "pl/runtime/GameCosmetics.h"

#include <atomic>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "pl/cosmetics/SkinSeamObservation.hpp"
#include "pl/Logger.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/memory/Signature.hpp"
#include "pl/memory/Vtable.hpp"
#include "pl/runtime/GameHookRules.h"
#include "pl/runtime/GamePlayerRender.h"
#include "pl/runtime/RegisterAwareHook.h"
#include "pl/runtime/mce_image_hook.hpp"
#include "pl/runtime/PublishedBlob.hpp"

// std::atomic<std::shared_ptr<T>> is not implemented in the NDK's libc++, so the pre-C++20
// atomic_load/atomic_store free functions are the only way to publish a shared pointer here; their
// deprecation is suppressed rather than left to warn on every build.
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

namespace pl::runtime {
namespace {

constexpr const char *kGameModule = "libminecraftpe.so";

// 'CHF1' little-endian, matching pl::cosmetics::CosmeticFrame.MAGIC on the Java side.
constexpr std::uint32_t kCosmeticFrameMagic = 0x43484631;

// The Skin cape entry and the texture binder are reached by RTTI name, exactly like the
// local-player feed's ClientInstance slot. The default slots are the ones the feed was designed
// around; a build that reorders them reports "unresolved" and stays on the resource-pack path.
// Overridable from the per-version signature rules, which is what makes this runtime-detected
// rather than an allowlist.
// Slots verified against the shipped 1.26.60.28 arm64-v8a binary:
//   LivePlayerRenderer vtable address point 0x15144a78, slot 17 -> 0xaeaefb4 (the render entry;
//   the same slot the player-render feed already uses), and
//   ClientNetworkHandler vtable address point 0x1520ef98, slot 40 -> 0xb80f518 (the
//   AddPlayerPacket handler, whose body references the "AddPlayerPacket: NaN position" diagnostic).
//
// A Skin object is not polymorphic (no RTTI name exists for it), so there is no reachable
// "Skin::getCapeImage" vtable; the renderer that holds the skin is the honest seam for the 2D
// cape, which is why the skin/cape slot is the renderer's render entry. The SerializedSkinRef
// cape accessors (getCapeImageData / getCapeImageDataCereal) exist but are plain methods on a
// non-virtual type, so they cannot be reached by slot.
constexpr std::size_t kDefaultSkinCapeSlot = 17;
constexpr std::size_t kDefaultPacketReadSlot = 40;
// No texture-binder slot is verified for this build, so the texture seam stays fail-closed (0):
// it is installed only when a per-version rule supplies a confirmed index.
constexpr std::size_t kDefaultTextureBindSlot = 0;

// Real RTTI type names, present as standalone typeinfo-name strings in the binary.
constexpr const char *kSkinTypeName = "18LivePlayerRenderer";
constexpr const char *kPacketHandlerTypeName = "20ClientNetworkHandler";
// The texture-atlas type (a real typeinfo-name string in this binary). Named for the
// rule-driven path only; with no verified slot the hook is not installed.
constexpr const char *kTextureTypeName = "12TextureAtlas";

std::atomic_bool g_skinHookInstalled{false};
std::atomic_bool g_textureHookInstalled{false};
std::atomic_bool g_packetHookInstalled{false};

// The registry. Guarded by one mutex: writes come from the launcher thread (JNI), reads from the
// game thread, and both are coarse (a set on cosmetic change, a lookup on a hook that may not be
// live) so a mutex costs nothing next to the network and GPU work around it.
std::mutex g_mutex;
std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> g_capePixels;
std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> g_texturePixels;
std::unordered_map<std::uint64_t, CosmeticImage> g_capeMeta;
std::unordered_map<std::uint64_t, CosmeticImage> g_textureMeta;
// The geometry blob and its FNV hash, published as one immutable snapshot behind an atomic store so
// the render thread reads it without the registry mutex and without a data race.
struct GeometrySnapshot {
  std::vector<std::uint8_t> bytes;
  std::uint64_t hash = 0;
};
std::shared_ptr<const GeometrySnapshot> g_geometry;

// Bumped on every registry mutation so the render path can skip a copy when nothing changed.
std::atomic<std::uint32_t> g_registryVersion{1};

void BumpRegistryVersion() {
  g_registryVersion.fetch_add(1, std::memory_order_release);
}

// The per-frame transform buffer (CosmeticFrame wire layout). An immutable buffer is published
// behind an atomic store, so the render thread takes one atomic load and holds a stable view for the
// whole frame: it never touches the writer's mutex and never races a `swap`. The previous shape
// swapped the buffer in place under the mutex while the render thread read it lock-free, a data race
// that on ARM64 can observe a torn vector and abort.
pl::runtime::PublishedBlob g_frame;
std::atomic<std::uint64_t> g_framePublishedVersion{0};

long long MonotonicMs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

void StoreImage(std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> &pixels,
                std::unordered_map<std::uint64_t, CosmeticImage> &meta,
                std::uint64_t key, const std::uint8_t *rgba,
                std::uint32_t width, std::uint32_t height) {
  if (key == 0) return;
  if (rgba == nullptr || width == 0 || height == 0) {
    pixels.erase(key);
    meta.erase(key);
    return;
  }
  std::size_t bytes = static_cast<std::size_t>(width) * height * 4U;
  std::vector<std::uint8_t> copy(rgba, rgba + bytes);
  auto inserted = pixels.emplace(key, std::move(copy));
  if (!inserted.second) inserted.first->second = std::move(copy);
  CosmeticImage image;
  image.key = key;
  image.rgba = inserted.first->second.data();
  image.width = width;
  image.height = height;
  meta[key] = image;
}

const CosmeticImage *Find(const std::unordered_map<std::uint64_t, CosmeticImage> &meta,
                          std::uint64_t key) {
  auto it = meta.find(key);
  return it == meta.end() ? nullptr : &it->second;
}

// --- Hook detours ---------------------------------------------------------------------------
//
// Pure passthroughs. The real signatures of the skin/cape accessor, the texture binder and the
// player-join packet handler are not recoverable (the game strips its symbols), so the detours
// forward every argument register untouched and dereference nothing, which is what keeps an
// unknown ABI safe. They only record that the hook fired.
//
// Unlike a C++ detour that *calls* the original through a function pointer, these detours are
// register-preserving assembly veneers (RegisterAwareHook.cpp): they save every volatile register
// (the x0..x7 argument set, the x8 indirect-result register, LR, and the q0..q7 FP argument/return
// set), bump the call counter, restore every volatile register, and then *branch* to the original
// trampoline. Branching means the original returns straight to the detour's caller, so whatever
// the game function returns — an x0 pointer, an x8 sret, a q0 double — reaches the caller exactly
// as if the hook were not installed. The old void-passthroughs dropped the return register; that
// worked on arm64 only by accident for x0 and was outright wrong for an x8 indirect result.

using GenericFn = void (*)(void *, void *, void *, void *, void *, void *, void *, void *);

// The per-seam states and veneer entry points (C linkage, defined in RegisterAwareHook.cpp).
GenericFn g_origSkinCape = nullptr;
GenericFn g_origTextureBind = nullptr;
GenericFn g_origPacketRead = nullptr;

// Installs one passthrough hook at a resolved vtable slot. Returns true on success.
bool InstallSlotHook(const char *typeName, std::size_t slot,
                     pl::runtime::PassthroughContext *context, GenericFn detour,
                     GenericFn *original, std::atomic_bool &flag, const char *label) {
  if (flag.exchange(true, std::memory_order_relaxed)) return true;
  if (slot == 0) {
    rustyLoaderLogger.warn(
        "Cosmetics {}: no verified vtable slot for this build; staying on the resource-pack path",
        label);
    return false;
  }
  const std::uintptr_t target =
      pl::memory::resolveVtableFunction(typeName, slot, kGameModule);
  if (!target) {
    rustyLoaderLogger.warn(
        "Cosmetics {}: {} slot {} unresolved; staying on the resource-pack path",
        label, typeName, slot);
    return false;
  }
  // The RTTI name resolves on every build, but a slot index can move between builds and land on a
  // data pointer; detouring that faults. Refuse anything that is not executable code.
  if (!pl::memory::isExecutableAddress(target, kGameModule)) {
    rustyLoaderLogger.warn(
        "Cosmetics {}: {} slot {} is not executable code; skipping the hook",
        label, typeName, slot);
    return false;
  }
  if (pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(target),
                       reinterpret_cast<pl::memory::FuncPtr>(detour),
                       reinterpret_cast<pl::memory::FuncPtr *>(original),
                       pl::memory::HookPriority::Normal, label) != 0) {
    rustyLoaderLogger.warn("Cosmetics {}: hook install failed", label);
    return false;
  }
  // The veneer reads the original trampoline from its own context; publish it with a release store
  // so the render thread (which reads it with an acquire load) sees a complete pointer. A call that
  // races the install reads the previous value and the veneer's null guard returns instead of
  // branching to 0.
  if (context != nullptr) {
    __atomic_store_n(&context->original, reinterpret_cast<void (*)(void)>(*original),
                     __ATOMIC_RELEASE);
  }
  rustyLoaderLogger.info("Cosmetics {}: hooked {} slot {}", label, typeName, slot);
  return true;
}

std::size_t SkinCapeSlotFromRules() {
  return ReadConfiguredOptifineSlot("skinCapeVtableIndex");
}

std::size_t TextureBindSlotFromRules() {
  return ReadConfiguredOptifineSlot("textureBindVtableIndex");
}

std::size_t PacketReadSlotFromRules() {
  return ReadConfiguredOptifineSlot("packetReadVtableIndex");
}

// The engine image loader, resolved once from its byte signature. The class exports no symbol, so a
// pattern match is the only handle; a build whose pattern is absent leaves this 0 and the
// cosmetics path stays on the resource pack.
std::atomic<std::uintptr_t> g_imageLoader{0};
std::atomic_bool g_imageLoaderResolved{false};
std::mutex g_imageLoaderMutex;

std::uintptr_t ResolveImageLoader() {
  if (g_imageLoaderResolved.load(std::memory_order_acquire)) {
    return g_imageLoader.load(std::memory_order_relaxed);
  }
  // The signature is only usable once the launcher has delivered the rules. Returning without
  // latching lets the next call try again; latching here used to make an early first call (before
  // delivery) pin the loader at 0 for the whole session.
  if (!GameHookRulesConfigured()) return 0;
  std::lock_guard<std::mutex> lock(g_imageLoaderMutex);
  if (g_imageLoaderResolved.load(std::memory_order_relaxed)) {
    return g_imageLoader.load(std::memory_order_relaxed);
  }
  auto signatures = LoadConfiguredGameHookSignatures();
  if (!signatures || signatures->imageLoaderSig.empty()) return 0;
  std::vector<std::string> patterns{signatures->imageLoaderSig};
  auto results = pl::memory::resolveSignatures(patterns, kGameModule);
  auto it = results.find(signatures->imageLoaderSig);
  std::uintptr_t address = it == results.end() ? 0 : it->second;
  g_imageLoader.store(address, std::memory_order_relaxed);
  g_imageLoaderResolved.store(true, std::memory_order_release);
  if (address) {
    rustyLoaderLogger.info("Cosmetics image loader: mce::ImageUtils::loadImageFromMemory resolved");
  } else {
    rustyLoaderLogger.warn(
        "Cosmetics image loader: signature did not match; the pack path stays in use");
  }
  return address;
}

} // namespace

void SetCapeOverride(std::uint64_t playerKey, const std::uint8_t *rgba,
                     std::uint32_t width, std::uint32_t height) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    StoreImage(g_capePixels, g_capeMeta, playerKey, rgba, width, height);
  }
  BumpRegistryVersion();
}

void ClearCapeOverrides() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_capePixels.clear();
    g_capeMeta.clear();
  }
  BumpRegistryVersion();
}

const CosmeticImage *FindCapeOverride(std::uint64_t playerKey) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return Find(g_capeMeta, playerKey);
}

std::size_t CapeOverrideCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_capeMeta.size();
}

std::uint32_t OverrideRegistryVersion() {
  return g_registryVersion.load(std::memory_order_acquire);
}

bool CopyCapeOverride(std::uint64_t key, std::vector<std::uint8_t> &out,
                      std::uint32_t &width, std::uint32_t &height) {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_capePixels.find(key);
  if (it == g_capePixels.end()) return false;
  auto meta = g_capeMeta.find(key);
  out = it->second;
  width = meta == g_capeMeta.end() ? 0 : meta->second.width;
  height = meta == g_capeMeta.end() ? 0 : meta->second.height;
  return !out.empty();
}

bool CopyTextureOverride(std::uint64_t key, std::vector<std::uint8_t> &out,
                         std::uint32_t &width, std::uint32_t &height) {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_texturePixels.find(key);
  if (it == g_texturePixels.end()) return false;
  auto meta = g_textureMeta.find(key);
  out = it->second;
  width = meta == g_textureMeta.end() ? 0 : meta->second.width;
  height = meta == g_textureMeta.end() ? 0 : meta->second.height;
  return !out.empty();
}

// The local player's per-piece atlases: the render path reads these by role (cape/hat/pet) so each
// piece gets its own texture, instead of all three sharing the first cape override.
std::vector<std::uint8_t> g_pieceAtlas[3];
std::uint32_t g_pieceAtlasW[3] = {0, 0, 0};
std::uint32_t g_pieceAtlasH[3] = {0, 0, 0};

int PieceIndex(CosmeticPiece piece) {
  return static_cast<int>(piece);
}

void SetPieceAtlas(CosmeticPiece piece, const std::uint8_t *rgba, std::uint32_t width,
                   std::uint32_t height) {
  const int index = PieceIndex(piece);
  if (index < 0 || index > 2) return;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (rgba == nullptr || width == 0 || height == 0) {
      g_pieceAtlas[index].clear();
      g_pieceAtlasW[index] = 0;
      g_pieceAtlasH[index] = 0;
    } else {
      const std::size_t bytes = static_cast<std::size_t>(width) * height * 4U;
      g_pieceAtlas[index].assign(rgba, rgba + bytes);
      g_pieceAtlasW[index] = width;
      g_pieceAtlasH[index] = height;
    }
  }
  BumpRegistryVersion();
}

bool CopyPieceAtlas(CosmeticPiece piece, std::vector<std::uint8_t> &out, std::uint32_t &width,
                    std::uint32_t &height) {
  const int index = PieceIndex(piece);
  if (index < 0 || index > 2) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pieceAtlas[index].empty()) return false;
  out = g_pieceAtlas[index];
  width = g_pieceAtlasW[index];
  height = g_pieceAtlasH[index];
  return true;
}

int PieceAtlasMask() {
  std::lock_guard<std::mutex> lock(g_mutex);
  int mask = 0;
  for (int i = 0; i < 3; ++i) {
    if (!g_pieceAtlas[i].empty()) mask |= (1 << i);
  }
  return mask;
}

void SetTextureOverride(std::uint64_t textureId, const std::uint8_t *rgba,
                        std::uint32_t width, std::uint32_t height) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    StoreImage(g_texturePixels, g_textureMeta, textureId, rgba, width, height);
  }
  BumpRegistryVersion();
}

void ClearTextureOverrides() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_texturePixels.clear();
    g_textureMeta.clear();
  }
  BumpRegistryVersion();
}

void RemoveCapeOverride(std::uint64_t playerKey) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_capePixels.erase(playerKey);
    g_capeMeta.erase(playerKey);
  }
  BumpRegistryVersion();
}

void RemoveTextureOverride(std::uint64_t textureId) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_texturePixels.erase(textureId);
    g_textureMeta.erase(textureId);
  }
  BumpRegistryVersion();
}

const CosmeticImage *FindTextureOverride(std::uint64_t textureId) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return Find(g_textureMeta, textureId);
}

std::size_t TextureOverrideCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_textureMeta.size();
}

void SetRenderGeometry(const std::uint8_t *data, std::size_t size) {
  // Build the new snapshot and its hash off the lock, then publish it with one atomic store, so the
  // render thread reads geometry without the registry mutex and without a data race.
  auto snapshot = std::make_shared<GeometrySnapshot>();
  if (data != nullptr && size != 0) {
    snapshot->bytes.assign(data, data + size);
  }
  // FNV-1a, so a frame can cheaply tell the geometry changed without copying or comparing it.
  std::uint64_t hash = 1469598103934665603ULL;
  for (std::uint8_t byte : snapshot->bytes) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  snapshot->hash = hash;
  std::atomic_store(&g_geometry, std::shared_ptr<const GeometrySnapshot>(std::move(snapshot)));
}

void SetCosmeticFrame(const std::uint8_t *data, std::size_t size) {
  // Build the new buffer off the lock, then publish it with one atomic store: the render thread's
  // reader only ever takes an atomic load, so it never blocks on this writer and never observes a
  // half-updated vector. A null or empty frame publishes an empty buffer, which stops the reader
  // drawing the previous frame.
  g_frame.publish(data, size);
  // Bump the version after the store so a reader that sees the new version also sees the new buffer.
  g_framePublishedVersion.fetch_add(1, std::memory_order_release);
}

/**
 * A lock-free snapshot of the published frame used by the render thread.
 *
 * The render thread calls this once per frame; it copies the published buffer under no lock (the
 * written slot is only replaced by the writer under the mutex, and the copy reads a consistent
 * published slot because the writer swaps whole vectors, never mutating in place).
 */
bool CosmeticFrameSnapshot(std::vector<std::uint8_t> &out, std::uint64_t &version) {
  // One atomic load pins the published buffer for the whole call: the writer swaps a whole new
  // buffer in, so this snapshot cannot be freed underneath us and is never mutated in place.
  const bool ok = g_frame.snapshot(out);
  version = g_framePublishedVersion.load(std::memory_order_acquire);
  return ok;
}

std::size_t CosmeticFrameSize() { return g_frame.size(); }

std::size_t CosmeticFrameBytes() { return g_frame.size(); }

bool CosmeticFrameData(std::vector<std::uint8_t> &out) { return g_frame.snapshot(out); }

CosmeticFrameHeader ReadCosmeticFrameHeader() {
  CosmeticFrameHeader header;
  // Pin the published buffer and read it in place: no copy for an 8-byte header, and the writer
  // cannot free it mid-read.
  const std::shared_ptr<const std::vector<std::uint8_t>> frame = g_frame.acquire();
  if (frame == nullptr) return header;
  const std::size_t size = frame->size();
  if (size < 8) return header;
  const std::uint8_t *p = frame->data();
  const std::uint32_t magic = static_cast<std::uint32_t>(p[0]) |
                              (static_cast<std::uint32_t>(p[1]) << 8) |
                              (static_cast<std::uint32_t>(p[2]) << 16) |
                              (static_cast<std::uint32_t>(p[3]) << 24);
  if (magic != kCosmeticFrameMagic) return header;
  header.valid = true;
  header.flags = static_cast<std::uint32_t>(p[4]) |
                 (static_cast<std::uint32_t>(p[5]) << 8) |
                 (static_cast<std::uint32_t>(p[6]) << 16) |
                 (static_cast<std::uint32_t>(p[7]) << 24);
  return header;
}

std::size_t RenderGeometrySize() {
  const std::shared_ptr<const GeometrySnapshot> geometry = std::atomic_load(&g_geometry);
  return geometry == nullptr ? 0 : geometry->bytes.size();
}

bool RenderGeometryData(std::vector<std::uint8_t> &out) {
  const std::shared_ptr<const GeometrySnapshot> geometry = std::atomic_load(&g_geometry);
  if (geometry == nullptr || geometry->bytes.empty()) {
    out.clear();
    return false;
  }
  out = geometry->bytes;
  return true;
}

std::uint64_t RenderGeometryHash() {
  const std::shared_ptr<const GeometrySnapshot> geometry = std::atomic_load(&g_geometry);
  return geometry == nullptr ? 0 : geometry->hash;
}

void InitCosmeticsHooks(std::size_t skinCapeVtableIndex, std::size_t textureBindVtableIndex,
                        std::size_t packetReadVtableIndex) {
  // Only install from a validated rule set, the same precondition the decision and render hooks
  // take: an unverified vtable index on an unstripped RTTI name resolves to a real but unrelated
  // function, and hooking it detours whatever that slot happens to be.
  if (!GameHookRulesConfigured()) {
    rustyLoaderLogger.warn(
        "Cosmetics hooks: signature rules were not delivered; not installing cosmetics hooks");
    return;
  }
  std::size_t skinSlot = skinCapeVtableIndex != 0 ? skinCapeVtableIndex : SkinCapeSlotFromRules();
  if (skinSlot == 0) skinSlot = kDefaultSkinCapeSlot;
  std::size_t textureSlot =
      textureBindVtableIndex != 0 ? textureBindVtableIndex : TextureBindSlotFromRules();
  if (textureSlot == 0) textureSlot = kDefaultTextureBindSlot;
  std::size_t packetSlot =
      packetReadVtableIndex != 0 ? packetReadVtableIndex : PacketReadSlotFromRules();
  if (packetSlot == 0) packetSlot = kDefaultPacketReadSlot;

  // NOTE: the "skin/cape" seam is the LivePlayerRenderer render entry, which the player-render feed
  // already hooks (and the cosmetics post-render callback rides on). Installing a second passthrough
  // detour on the same function duplicated the frame accounting and made ownership ambiguous, so it
  // is deliberately NOT installed here; IsSkinCapeHookLive() reports the render feed's liveness.
  InstallSlotHook(kTextureTypeName, textureSlot, pl_runtime_passthrough_textureBind_ptr(),
                  reinterpret_cast<GenericFn>(&pl_runtime_passthrough_textureBind_addr),
                  &g_origTextureBind, g_textureHookInstalled, "texture-bind");
  InstallSlotHook(kPacketHandlerTypeName, packetSlot, pl_runtime_passthrough_packetRead_ptr(),
                  reinterpret_cast<GenericFn>(&pl_runtime_passthrough_packetRead_addr),
                  &g_origPacketRead, g_packetHookInstalled, "player-join-packet");

  // The engine image pipeline. This is the seam that fixes the memory-corruption/black-texture
  // failure: it verifies the recovered loader ABI (sret in x8, flag at +0x10) with a live probe and
  // only then detours the loader, so a custom cape is injected as a buffer the engine itself
  // allocated and owns. It is gated on the same signature rules as everything above and stays
  // fail-closed to the already-proven `SwapCapeImage` struct-swap path.
  InitMceImageHook();
}

bool IsPacketHookLive() {
  return pl_runtime_passthrough_packetRead_ptr()->counter.load(std::memory_order_relaxed) != 0;
}

std::uintptr_t ImageLoaderAddress() {
  return ResolveImageLoader();
}

bool BuildCapeImageFromPng(const std::uint8_t *png, std::size_t size, void *outImage) {
  // Delegates to the corrected loader call in `mce_image_hook.cpp`. The earlier implementation here
  // declared the loader as an ordinary C function, which mapped its arguments to the wrong registers
  // (the real convention is `x0 = out`, `x1 = format`, ... with the return aggregate delivered
  // through `x8`) and never supplied `x8` at all -- the source of the memory corruption / black
  // texture. The hook module declares the return type so the compiler emits the correct ABI and is
  // the single place the loader is ever called.
  return BuildImageFromPng(png, size, outImage);
}

bool SwapCapeImage(void *skinRef, const void *image) {
  // The real pixel substitution: the cape the renderer samples is the mce::Image member of
  // SerializedSkinRef at +0xa8. The whole struct is copied rather than a pointer inside it poked,
  // because mce::Image's internal fields are not recoverable from the stripped binary — so no
  // assumption is made about where the buffer pointer sits.
  if (skinRef == nullptr || image == nullptr) return false;
  auto *destination = static_cast<std::uint8_t *>(skinRef) + skinlayout::kCapeImageData;
  std::memcpy(destination, image, skinlayout::kImageSize);
  return true;
}

bool IsSkinCapeHookLive() {
  // The skin/cape seam is the render entry, which the player-render feed owns; report its
  // liveness rather than a counter that no longer exists.
  return IsPlayerRenderHookLive();
}

bool IsTextureHookLive() {
  return pl_runtime_passthrough_textureBind_ptr()->counter.load(std::memory_order_relaxed) != 0;
}

bool ReadSkinSeam(std::uint32_t out[5]) {
  // The join/texture seam counters, so a bug report can name the stage the skin path
  // reached. The payload fields are not readable in this build (see SkinSeamObservation.hpp), so
  // this reports reach, never a skin id it did not read.
  if (out == nullptr) return false;
  const bool packetInstalled = g_packetHookInstalled.load(std::memory_order_relaxed);
  const std::uint32_t packetCalls =
      pl_runtime_passthrough_packetRead_ptr()->counter.load(std::memory_order_relaxed);
  const bool textureInstalled = g_textureHookInstalled.load(std::memory_order_relaxed);
  const std::uint32_t textureCalls =
      pl_runtime_passthrough_textureBind_ptr()->counter.load(std::memory_order_relaxed);
  const bool skinCaptured = pl::runtime::HasCapturedSkin();
  const auto stage = cosmetics::ClassifySkinSeam(packetInstalled, packetCalls, textureInstalled,
                                                 textureCalls, skinCaptured);
  out[0] = static_cast<std::uint32_t>(stage);
  out[1] = packetInstalled ? 1U : 0U;
  out[2] = packetCalls;
  out[3] = textureCalls;
  out[4] = skinCaptured ? 1U : 0U;
  return true;
}

const char *DescribeSkinSeamStage(std::uint32_t stage) {
  return cosmetics::DescribeSkinSeam(static_cast<cosmetics::SkinSeamStage>(stage));
}

bool ReadCosmeticsStats(std::uint32_t out[4]) {
  if (out == nullptr) return false;
  out[0] = IsPlayerRenderHookLive() ? 1U : 0U;
  out[1] = pl_runtime_passthrough_textureBind_ptr()->counter.load(std::memory_order_relaxed);
  out[2] = static_cast<std::uint32_t>(CapeOverrideCount());
  out[3] = static_cast<std::uint32_t>(TextureOverrideCount());
  return out[0] != 0 || out[1] != 0;
}

} // namespace pl::runtime
