/**
 * @file SwapFrameBoundary.cpp
 * @brief Installs a hook on the engine's present call to get the true frame boundary.
 *
 * The player-render detour fires once per rendered player model, so the frame boundary has to be
 * inferred and the inference is wrong whenever the visible-model count changes. `eglSwapBuffers` is
 * called exactly once per presented frame and is an exported libEGL symbol, so hooking it gives the
 * real boundary. This is audit item 111, and it is the input every other frame-time item needs.
 *
 * The detour target is the register-preserving veneer, not a C++ function: the present call returns
 * an `EGLBoolean` in `w0` and may take an FP argument, and a C++ detour would clobber both.
 */

#include "pl/runtime/SwapFrameBoundary.h"

#include <dlfcn.h>

#include <atomic>
#include <mutex>

#include "pl/Logger.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/runtime/RegisterAwareHook.h"

namespace pl::runtime {
namespace {

std::mutex g_installMutex;
std::atomic_bool g_live{false};
std::atomic<const char *> g_symbol{""};

// Resolves the first present symbol libEGL exports. `eglSwapBuffersWithDamageKHR` is preferred when
// present because some drivers route the real present through it, but the plain `eglSwapBuffers` is
// the one every driver has, so it is the fallback rather than the other way round.
void *ResolveSwapSymbol(const char **outName) {
  void *handle = nullptr;
  // RTLD_NOLOAD only: libEGL is already mapped by the engine, and this library must never pull a
  // new native library into the process (RustyLoader's AGENTS.md rule). The old RTLD_NOW fallback
  // would dlopen it fresh if it were not loaded, which changes the module the game uses.
  for (const char *name : {"libEGL.so", "libEGL.so.1"}) {
    handle = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
    if (handle) break;
  }
  if (handle == nullptr) return nullptr;

  for (const char *name : {"eglSwapBuffers", "eglSwapBuffersWithDamageKHR"}) {
    void *symbol = dlsym(handle, name);
    if (symbol != nullptr) {
      *outName = name;
      // The engine keeps libEGL mapped for the whole session, so the address stays valid; the
      // reference this lookup took is dropped here rather than leaked.
      dlclose(handle);
      return symbol;
    }
  }
  dlclose(handle);
  return nullptr;
}

} // namespace

bool InstallSwapFrameBoundary() {
  if (g_live.load(std::memory_order_acquire)) return true;

  // Serialised, and a failure does not latch: the first call can run before the graphics backend
  // has mapped libEGL (the Mod Menu installs this before the engine's first frame), and the frame
  // pump retries until the symbol appears. Latching "attempted" here would mean a menu that never
  // draws on a perfectly hookable build.
  std::lock_guard<std::mutex> lock(g_installMutex);
  if (g_live.load(std::memory_order_relaxed)) return true;

  const char *name = "";
  void *target = ResolveSwapSymbol(&name);
  if (target == nullptr) {
    // Vulkan-only RenderDragon builds have no libEGL present call. That is a normal outcome, not an
    // error: the caller keeps the inferred frame clock.
    rustyLoaderLogger.info(
        "Swap frame boundary: no libEGL eglSwapBuffers to hook; keeping the inferred frame clock");
    return false;
  }

  // The veneer is the detour target; the trampoline goes straight into the veneer's context so the
  // veneer can tail-branch to the original. The slot stays a plain pointer because the hook backend
  // owns it and rewrites it when another detour chains onto eglSwapBuffers; the veneer reads it with
  // __atomic_load_n(acquire) so this install/publish is ordered against the render thread's read. A
  // present that races the install reads null (first install) and the veneer's null guard returns
  // instead of branching to 0x0.
  pl_runtime_passthrough_ctx_swapBuffers.label = "eglSwapBuffers";
  pl_runtime_passthrough_ctx_swapBuffers.original = nullptr;
  std::atomic_thread_fence(std::memory_order_release);
  if (pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(target),
                       reinterpret_cast<pl::memory::FuncPtr>(
                           pl_runtime_passthrough_swapBuffers_addr),
                       reinterpret_cast<pl::memory::FuncPtr *>(
                           &pl_runtime_passthrough_ctx_swapBuffers.original),
                       pl::memory::HookPriority::Normal, "eglSwapBuffers") != 0) {
    rustyLoaderLogger.warn("Swap frame boundary: hook install failed for {}", name);
    return false;
  }
  g_symbol.store(name, std::memory_order_relaxed);
  // Release: a reader that observes `live` must also observe the symbol just stored. On ARM's weak
  // memory model a relaxed store here lets another core see live==true while the symbol is still
  // empty, which is what the stats reader would then report.
  g_live.store(true, std::memory_order_release);
  rustyLoaderLogger.info("Swap frame boundary: hooked {}", name);
  return true;
}

bool IsSwapFrameBoundaryLive() { return g_live.load(std::memory_order_relaxed); }

SwapFrameBoundaryStats ReadSwapFrameBoundaryStats() {
  SwapFrameBoundaryStats stats;
  // Acquire pairs with the release store in InstallSwapFrameBoundary, so seeing installed==true
  // guarantees the symbol read below is the one stored alongside it.
  stats.installed = g_live.load(std::memory_order_acquire);
  stats.symbol = g_symbol.load(std::memory_order_relaxed);
  stats.presents = pl_runtime_swap_buffers_count.load(std::memory_order_relaxed);
  stats.lastPresentUs = pl_runtime_swap_buffers_last_us.load(std::memory_order_relaxed);
  return stats;
}

} // namespace pl::runtime
