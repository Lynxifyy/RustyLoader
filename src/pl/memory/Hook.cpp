#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

#include "pl/Gloss.h"
#include "pl/Logger.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/memory/HookTarget.hpp"
#include "pl/memory/PrologueVerify.hpp"

namespace pl::memory {

namespace {

// The post-install prologue read-back rule lives in PrologueVerify.hpp so it is host-testable.
// This wrapper does the (unsafe) read and hands the first instruction to the pure classifier.
bool VerifyPatchedPrologue(FuncPtr target, std::string_view name) {
  (void)name;
  if (target == nullptr) return false;
  // Volatile read: the mapping is executable but may not be cache-coherent with the writer yet; a
  // plain load can be reordered or elided by an optimizing build.
  const volatile std::uint32_t *word =
      reinterpret_cast<const volatile std::uint32_t *>(target);
  return ClassifyPrologue(*word) == PrologueVerdict::Patched;
}

} // namespace

struct HookElement {
  FuncPtr detour{};
  FuncPtr *originalFunc{};
  int priority{};
  int id{};
  // The diagnostic label each detour was installed with. Two mods hooking the same address is legal
  // (the backend chains) but is worth naming: without the labels the chain log says only that
  // *something* was already there.
  std::string name;

  bool operator<(const HookElement &o) const noexcept {
    if (priority != o.priority) {
      return priority < o.priority;
    }
    return id < o.id;
  }
};

struct HookData {
  FuncPtr target{};
  FuncPtr origin{};
  FuncPtr start{};
  GHook glossHandle{};
  int counter{};
  std::set<HookElement> chain;

  ~HookData() {
    if (glossHandle) {
      GlossHookDelete(glossHandle);
    }
  }

  int nextId() noexcept { return ++counter; }

  void rebuildChain() {
    FuncPtr *prev = nullptr;
    for (auto &e : chain) {
      if (!prev) {
        start = e.detour;
        prev = e.originalFunc;
        *prev = origin;
      } else {
        *prev = e.detour;
        prev = e.originalFunc;
      }
    }

    if (prev) {
      *prev = origin;
    } else {
      start = origin;
    }

    if (glossHandle) {
      GlossHookReplaceNewFunc(glossHandle, start);
    }
  }
};

std::unordered_map<FuncPtr, std::shared_ptr<HookData>> &hooks() {
  static std::unordered_map<FuncPtr, std::shared_ptr<HookData>> m;
  return m;
}

std::mutex mtx;

int hook(FuncPtr target, FuncPtr detour, FuncPtr *original,
         HookPriority priority, std::string_view name) {
  if (!target || !detour || !original) {
    rustyLoaderLogger.error("hook({}): refused, null target/detour/original", name);
    return -1;
  }

  // Validate the target before anything is written. A detour on an unmapped or
  // mis-aligned address corrupts the instruction stream and faults the thread that
  // later executes it, so refuse it here rather than half-installing.
  if (!isHookAddressSane(reinterpret_cast<uintptr_t>(target))) {
    rustyLoaderLogger.error("hook({}): refused, target {} is null or mis-aligned",
                          name, target);
    return -1;
  }
  const auto region = queryMemoryRegion(reinterpret_cast<uintptr_t>(target));
  if (!region.readable() || !region.executable()) {
    rustyLoaderLogger.error(
        "hook({}): refused, target {} is not readable+executable ({})", name,
        target, region.describe());
    return -1;
  }

  // An inline hook rewrites whole instructions, so the target must be a real instruction
  // boundary, not an interior byte or a data word a wrong signature landed on. A read that faults
  // into zeros (or the all-ones word some unmapped reads produce) is the shape that always means the
  // address is wrong; refusing it here is what stops a bad signature from corrupting code.
  const volatile std::uint32_t *boundaryWord =
      reinterpret_cast<const volatile std::uint32_t *>(target);
  if (!IsPlausibleInstructionBoundary(*boundaryWord)) {
    rustyLoaderLogger.error(
        "hook({}): refused, target {} does not look like an instruction boundary ({})", name,
        target, region.describe());
    return -1;
  }

  rustyLoaderLogger.info("hook({}): target {} -> {}", name, target,
                       region.describe());

  // GlossInit(false) allocates the trampoline pool and hook bookkeeping. It must NOT be
  // GlossInit(true): that additionally runs LinkerInit(), which re-hooks the Android
  // linker's own functions (do_dlopen/do_dlsym) via an inline hook -- an operation that
  // faults on this build (see the "Start hook linker..." -> SIGSEGV sequence). The
  // inline-hook path used below is independent of the linker init, so false is correct.
  //
  // std::call_once, not a `static bool` checked before the mutex: two threads could both see the
  // flag false and both run GlossInit, allocating two trampoline pools (audit item 27).
  static std::once_flag initFlag;
  std::call_once(initFlag, []() {
    // Surface GlossHook's own "Hook success !" / "Hook failed !" and trampoline-allocation
    // lines, so logcat pinpoints the failing install and whether the trampoline came up.
#ifndef NDEBUG
    GlossEnableLog(true);
#endif
    GlossInit(false);
  });

  std::lock_guard<std::mutex> lock(mtx);
  auto &map = hooks();
  auto it = map.find(target);

  if (it != map.end()) {
    auto h = it->second;
    // An install must be idempotent. The chain is a std::set ordered by priority and a
    // monotonic id, so the same detour inserted twice would be two distinct elements and would run
    // twice per call -- a double draw or a double state change. A repeated install of the same
    // detour on the same target is therefore a no-op that reports success, so an init that runs
    // twice cannot double-hook.
    for (const auto &element : h->chain) {
      if (element.detour == detour) {
        if (original != nullptr) {
          *original = element.originalFunc != nullptr ? *element.originalFunc : h->origin;
        }
        return 0;
      }
    }
    std::string existing;
    for (const auto &element : h->chain) {
      if (!existing.empty()) existing.append(", ");
      existing.append(element.name.empty() ? "<unnamed>" : element.name);
    }
    h->chain.insert(
        {detour, original, static_cast<int>(priority), h->nextId(),
         std::string(name)});
    h->rebuildChain();
    // Warn with both names, because "two mods hook the same address" is a real conflict
    // the user needs to be able to attribute.
    rustyLoaderLogger.warn("hook({}): target {} already hooked by [{}]; chaining (original {})",
                         name, target, existing.empty() ? "<unnamed>" : existing, h->origin);
    return 0;
  }

  auto h = std::make_shared<HookData>();
  h->target = target;
  h->origin = target;

  // Save the caller's prior slot so a rolled-back install never leaves a dangling trampoline.
  const FuncPtr priorOriginal = *original;
  // GlossHook writes the trampoline into this out pointer as it installs the jump. Pass the
  // caller's slot directly, not a local, so the detour can never run against an unset "original":
  // a detour installed while the render thread is presenting used to tail-branch through a null
  // pointer for the window between the patch and rebuildChain() writing the caller's slot.
  h->glossHandle = GlossHook(reinterpret_cast<void *>(target),
                             reinterpret_cast<void *>(detour),
                             reinterpret_cast<void **>(original));
  if (!h->glossHandle) {
    *original = priorOriginal;
    rustyLoaderLogger.error("hook({}): GlossHook install failed at {}", name, target);
    return -1;
  }
  if (*original != nullptr) {
    h->origin = *original;
  }

  // Confirm the jump is actually in place. Read back the first instruction at the target
  // and check it is a real branch, not the unpatched original or a NOP. This catches a hook backend
  // that reported success but wrote nothing (or wrote to the wrong address). A failed check is not
  // merely logged: the install is backed out, because a half-patched entry is worse than no hook
  // (the game would call a trampoline whose prologue was never rewritten) and the caller must see a
  // failure so it fails closed.
  if (!VerifyPatchedPrologue(target, name)) {
    rustyLoaderLogger.error(
        "hook({}): patched-prologue verification FAILED at {}; backing the install out", name,
        target);
    GlossHookDelete(h->glossHandle);
    h->glossHandle = nullptr;
    *original = priorOriginal;
    return -1;
  }

  rustyLoaderLogger.info(
      "hook({}): installed, target {} original {} detour {} (region {})", name,
      target, h->origin, detour, queryMemoryRegion(reinterpret_cast<uintptr_t>(target)).describe());

  h->chain.insert({detour, original, static_cast<int>(priority), h->nextId(),
                   std::string(name)});
  h->rebuildChain();
  map[target] = h;
  return 0;
}

std::size_t hookCount() {
  std::lock_guard<std::mutex> lock(mtx);
  return hooks().size();
}

std::size_t unhookAll() {
  std::lock_guard<std::mutex> lock(mtx);
  auto &map = hooks();
  const std::size_t removed = map.size();
  // Dropping the last reference to each HookData runs its destructor, which calls GlossHookDelete
  // and restores the original bytes at the target.
  map.clear();
  return removed;
}

bool unhook(FuncPtr target, FuncPtr detour) {
  std::lock_guard<std::mutex> lock(mtx);
  auto &map = hooks();
  auto it = map.find(target);
  if (it == map.end()) {
    return false;
  }

  auto &h = it->second;
  bool removed = false;
  for (auto eit = h->chain.begin(); eit != h->chain.end(); ++eit) {
    if (eit->detour == detour) {
      // The caller keeps `original` and may still call through it after unhooking. Rebuild the
      // chain first, then point that slot at the real target instead of leaving it on the detour
      // that is about to be removed from the chain.
      if (eit->originalFunc != nullptr) {
        *eit->originalFunc = h->origin;
      }
      h->chain.erase(eit);
      removed = true;
      break;
    }
  }

  if (!removed) {
    return false;
  }

  if (h->chain.empty()) {
    map.erase(it);
  } else {
    h->rebuildChain();
  }
  return true;
}

} // namespace pl::memory
