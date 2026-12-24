/**
 * @file CameraSource.cpp
 * @brief One-time camera matrix resolution + cheap per-frame read.
 */

#include "pl/render/CameraSource.h"

#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <inttypes.h>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "pl/Logger.hpp"
#include "pl/memory/ModulePathMatch.hpp"
#include "pl/render/CameraBlockScan.hpp"

namespace pl::render {
namespace {

constexpr const char *kGameModule = "libminecraftpe.so";

struct Region {
  std::uintptr_t start = 0;
  std::uintptr_t end = 0;
};

// The resolved camera block: a view matrix immediately followed by a projection matrix, in the
// game's writable data. 0 when nothing was found.
std::atomic<std::uintptr_t> g_viewAddress{0};
std::atomic<std::uintptr_t> g_projectionAddress{0};
// A resolved pair latches for the session. Until then the scan is retried on a cooldown: the first
// attempt can run during a loading screen before the engine allocates its camera matrices, and a
// one-shot scan that gave up there used to leave the camera unresolved for the whole session.
std::atomic<std::int64_t> g_nextScanAllowedMs{0};
std::atomic_bool g_scanRunning{false};
constexpr std::int64_t kScanRetryCooldownMs = 2000;
constexpr int kMaxBackgroundScanAttempts = 30;

void ReadableRegionsFor(const std::string &moduleName, std::vector<Region> &out) {
  std::FILE *maps = std::fopen("/proc/self/maps", "r");
  if (!maps) return;
  char line[4096];
  while (std::fgets(line, sizeof(line), maps)) {
    // Match the module by the basename of the maps path column, not `strstr`: the latter also
    // matches `libminecraftpe.so.bak`, a path that merely contains the name, or a tag such as
    // `[anon:libminecraftpe.so]`, which would scan the wrong regions.
    pl::memory::MapsLine parsed{};
    if (!pl::memory::ParseMapsLine(line, parsed)) continue;
    if (!pl::memory::MapsPathNamesModule(parsed.path, moduleName)) continue;
    if (parsed.end <= parsed.start) continue;
    // The camera lives in writable data (.data / .bss), not code. Scanning r-xp as well would
    // only add false positives from constant pools.
    if (!pl::memory::MapsPermsReadable(parsed.perms) ||
        !pl::memory::MapsPermsWritable(parsed.perms)) {
      continue;
    }
    out.push_back(Region{parsed.start, parsed.end});
  }
  std::fclose(maps);
}

bool Finite(float v) { return std::isfinite(v); }

std::int64_t NowMs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<std::int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// Copies floats out of the game's memory through process_vm_readv instead of dereferencing a raw
// pointer. The cached camera address can be unmapped or repurposed when the renderer is torn down;
// a direct read there is a SIGSEGV, while a failed read here just returns false and the caller falls
// back to ComputeViewProjection. Reading our own pid is always allowed.
bool SafeReadFloats(std::uintptr_t addr, float *out, std::size_t count) {
  if (addr == 0 || count == 0) return false;
  struct iovec local{out, count * sizeof(float)};
  struct iovec remote{reinterpret_cast<void *>(addr), count * sizeof(float)};
  const ssize_t n = ::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0);
  if (n == static_cast<ssize_t>(count * sizeof(float))) return true;
  // Some kernels/SELinux policies reject process_vm_readv even on our own pid (EPERM) or do not
  // implement it (ENOSYS). That is not fatal: the caller falls back to ComputeViewProjection. Log
  // once so a device where the fast path never works is diagnosable instead of silently degraded.
  static std::atomic_bool logged{false};
  if (!logged.exchange(true, std::memory_order_relaxed)) {
    rustyLoaderLogger.warn("Camera source: process_vm_readv failed (errno {}); using ComputeViewProjection",
                errno);
  }
  return false;
}

} // namespace

bool CameraSource::ValidateProjection(const float *m) {
  return IsPerspectiveProjection(m);
}

bool CameraSource::ValidateView(const float *m) {
  return IsRigidView(m);
}

void CameraSource::ResolveOnce() {
  if (HasResolvedAddress()) return;

  // Only one scan at a time. A second caller returns immediately and picks up the result next frame.
  bool expected = false;
  if (!g_scanRunning.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
  struct RunGuard {
    ~RunGuard() { g_scanRunning.store(false, std::memory_order_release); }
  } runGuard;

  if (NowMs() < g_nextScanAllowedMs.load(std::memory_order_acquire)) return;

  std::vector<Region> regions;
  ReadableRegionsFor(kGameModule, regions);
  if (regions.empty()) {
    rustyLoaderLogger.info("Camera source: no writable game regions to scan");
    g_nextScanAllowedMs.store(NowMs() + kScanRetryCooldownMs, std::memory_order_release);
    return;
  }

  for (const Region &region : regions) {
    const std::size_t count = (region.end - region.start) / sizeof(float);
    if (count < 32) continue;
    const float *base = reinterpret_cast<const float *>(region.start);
    const std::size_t found = FindViewProjectionPair(base, count);
    if (found == kNoCameraPair) continue;

    const std::uintptr_t viewAddr = region.start + found * sizeof(float);
    const std::uintptr_t projAddr = viewAddr + 16 * sizeof(float);
    g_viewAddress.store(viewAddr, std::memory_order_release);
    g_projectionAddress.store(projAddr, std::memory_order_release);
    rustyLoaderLogger.info("Camera source: resolved view {:x} projection {:x}", viewAddr, projAddr);
    return;
  }
  // Not found yet: the engine may not have allocated its matrices (a loading screen). Retry later
  // rather than latching a permanent miss.
  g_nextScanAllowedMs.store(NowMs() + kScanRetryCooldownMs, std::memory_order_release);
  rustyLoaderLogger.info(
      "Camera source: no view/projection pair yet; will retry (callers fall back to "
      "ComputeViewProjection)");
}

void CameraSource::ResolveAsync() {
  // The scan walks hundreds of megabytes of writable data and must never run on the render thread.
  // A detached worker runs the scan and retries on a cooldown until it finds a pair or exhausts its
  // attempts; the render path reads whatever is published and falls back to ComputeViewProjection
  // until then.
  static std::once_flag s_requested;
  std::call_once(s_requested, [] {
    std::thread([] {
      rustyLoaderLogger.info("Camera source: background scan started");
      for (int attempt = 0; attempt < kMaxBackgroundScanAttempts; ++attempt) {
        ResolveOnce();
        if (HasResolvedAddress()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kScanRetryCooldownMs));
      }
      rustyLoaderLogger.info("Camera source: gave up after {} scan attempts",
                             kMaxBackgroundScanAttempts);
    }).detach();
  });
}

bool CameraSource::HasResolvedAddress() {
  return g_viewAddress.load(std::memory_order_acquire) != 0 &&
         g_projectionAddress.load(std::memory_order_acquire) != 0;
}

CameraSource::Frame CameraSource::ReadFrame() {
  Frame frame;
  const std::uintptr_t viewAddr = g_viewAddress.load(std::memory_order_acquire);
  if (viewAddr == 0) return frame;

  // The projection immediately follows the view, so one safe read copies both. The cached address
  // can be unmapped or repurposed if the renderer was torn down; reading through process_vm_readv
  // turns that into a fallback instead of a SIGSEGV on the render thread.
  float block[32];
  if (!SafeReadFloats(viewAddr, block, 32)) return frame;
  const float *view = block;
  const float *projection = block + 16;
  // Re-validate every frame: a repurposed block must not become a wrong matrix.
  if (!ValidateView(view) || !ValidateProjection(projection)) return frame;

  std::memcpy(frame.view.m, view, sizeof(float) * 16);
  std::memcpy(frame.projection.m, projection, sizeof(float) * 16);
  frame.hasView = true;
  frame.hasProjection = true;
  frame.viewProjection = pl::cosmetics::Mat4::multiply(frame.projection, frame.view);
  frame.hasViewProjection = frame.viewProjection.isFinite();
  return frame;
}

} // namespace pl::render
