/**
 * @file HookConcurrencyTest.cpp
 * @brief Pins the rule that a target is patched at most once, even under concurrent installs.
 *
 * `.universe` mods install their hooks as they initialise, and more than one can target the same
 * render or packet function. The check ("is this target already hooked?") and the install must be
 * one atomic step: if two threads both pass the check before either records the hook, the backend
 * patches the prologue twice and the second trampoline executes corrupted instructions.
 *
 * This compiles the real src/pl/memory/Hook.cpp against a fake GlossHook that counts real installs
 * and writes a branch-like word into an executable scratch page. It then races many threads onto one
 * target and asserts the backend was invoked exactly once and one target is recorded.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <thread>
#include <vector>

#include "pl/Gloss.h"
#include "pl/memory/Hook.hpp"

// --- fake GlossHook backend -------------------------------------------------------------------
namespace {

std::atomic<int> g_installCount{0};
std::atomic<int> g_deleteCount{0};
// When false the fake "succeeds" without writing the jump, which is the half-patched entry the
// post-install prologue read-back exists to catch.
std::atomic<bool> g_writeBranch{true};

// A plausible, non-branch AArch64 word (`add x29, sp, #0`) for the scratch target's prologue.
constexpr std::uint32_t kPlausiblePrologue = 0x910003FDU;
// `B .` -- branch-like, so Hook.cpp's post-install prologue read-back sees a patch.
constexpr std::uint32_t kBranchWord = 0x14000000U;

} // namespace

extern "C" int __android_log_print(int, const char *, const char *, ...) { return 0; }

extern "C" uintptr_t GlossGetLibSection(const char *, const char *, std::size_t *) { return 0; }
extern "C" void GlossInit(bool) {}
extern "C" void GlossEnableLog(bool) {}

extern "C" GHook GlossHook(void *sym_addr, void *new_func, void **old_func) {
  g_installCount.fetch_add(1, std::memory_order_relaxed);
  if (g_writeBranch.load(std::memory_order_relaxed)) {
    *static_cast<std::uint32_t *>(sym_addr) = kBranchWord;
  }
  if (old_func != nullptr) *old_func = sym_addr;
  (void)new_func;
  return reinterpret_cast<GHook>(0x1);
}

extern "C" void GlossHookDelete(GHook) { g_deleteCount.fetch_add(1, std::memory_order_relaxed); }
extern "C" void GlossHookReplaceNewFunc(GHook, void *) {}

namespace {

int checks = 0;

void expect(bool condition, const char *what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::abort();
  }
}

// Distinct detour addresses, so every thread's install is a distinct chain element rather than the
// idempotent same-detour path.
void Detour0() {}
void Detour1() {}
void Detour2() {}
void Detour3() {}
void Detour4() {}
void Detour5() {}
void Detour6() {}
void Detour7() {}

constexpr int kThreads = 8;
constexpr int kRounds = 200;

pl::memory::FuncPtr g_detours[kThreads] = {
    reinterpret_cast<pl::memory::FuncPtr>(&Detour0), reinterpret_cast<pl::memory::FuncPtr>(&Detour1),
    reinterpret_cast<pl::memory::FuncPtr>(&Detour2), reinterpret_cast<pl::memory::FuncPtr>(&Detour3),
    reinterpret_cast<pl::memory::FuncPtr>(&Detour4), reinterpret_cast<pl::memory::FuncPtr>(&Detour5),
    reinterpret_cast<pl::memory::FuncPtr>(&Detour6), reinterpret_cast<pl::memory::FuncPtr>(&Detour7),
};

pl::memory::FuncPtr g_originals[kThreads] = {};

} // namespace

int main() {
  const long pageSize = ::sysconf(_SC_PAGESIZE);
  if (pageSize <= 0) {
    std::printf("HookConcurrencyTest: skipped (no page size)\n");
    return 0;
  }
  void *const page = ::mmap(nullptr, static_cast<std::size_t>(pageSize),
                            PROT_READ | PROT_WRITE | PROT_EXEC,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (page == MAP_FAILED) {
    // A kernel with W^X enforcement refuses an RWX anonymous mapping; skip rather than fail.
    std::printf("HookConcurrencyTest: skipped (RWX mapping refused)\n");
    return 0;
  }
  *static_cast<std::uint32_t *>(page) = kPlausiblePrologue;
  pl::memory::FuncPtr const target = page;

  // Same-detour installs are idempotent: a second init must not patch the target again.
  {
    g_installCount.store(0);
    expect(pl::memory::hook(target, g_detours[0], &g_originals[0],
                            pl::memory::HookPriority::Normal, "idem") == 0,
           "the first install succeeds");
    expect(pl::memory::hook(target, g_detours[0], &g_originals[0],
                            pl::memory::HookPriority::Normal, "idem") == 0,
           "reinstalling the same detour reports success");
    expect(g_installCount.load() == 1, "the same detour does not patch the target twice");
    expect(pl::memory::hookCount() == 1, "one target is recorded");
    pl::memory::unhookAll();
  }

  // A backend that reports success but writes nothing must be backed out, and the caller's
  // `original` slot must be restored: leaving the trampoline pointer behind would let a mod that
  // checks "is the hook active?" call into a deleted trampoline.
  {
    g_installCount.store(0);
    g_deleteCount.store(0);
    *static_cast<std::uint32_t *>(page) = kPlausiblePrologue;
    g_writeBranch.store(false);
    pl::memory::FuncPtr const prior = g_detours[7];
    pl::memory::FuncPtr slot = prior;
    expect(pl::memory::hook(target, g_detours[0], &slot,
                            pl::memory::HookPriority::Normal, "rollback") == -1,
           "an install whose prologue read-back fails is refused");
    expect(slot == prior, "a rolled-back install restores the caller's original slot");
    expect(g_deleteCount.load() == 1, "the failed install deletes its backend hook");
    expect(pl::memory::hookCount() == 0, "a rolled-back install records no target");
    g_writeBranch.store(true);
    *static_cast<std::uint32_t *>(page) = kPlausiblePrologue;
  }

  // Race many threads onto one fresh target. Exactly one backend install may happen.
  for (int round = 0; round < kRounds; ++round) {
    g_installCount.store(0);
    g_deleteCount.store(0);
    std::atomic<int> succeeded{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([i, target, &succeeded]() {
        if (pl::memory::hook(target, g_detours[i], &g_originals[i],
                             pl::memory::HookPriority::Normal, "race") == 0) {
          succeeded.fetch_add(1, std::memory_order_relaxed);
        }
      });
    }
    for (std::thread &thread : threads) thread.join();

    expect(succeeded.load() == kThreads, "every concurrent install reports success");
    expect(pl::memory::hookCount() == 1, "one target is recorded regardless of thread count");
    expect(g_installCount.load() == 1, "the backend patched the target exactly once");

    pl::memory::unhookAll();
    expect(g_deleteCount.load() == 1, "tearing down deletes the one backend hook once");
    expect(pl::memory::hookCount() == 0, "no target survives teardown");
  }

  ::munmap(page, static_cast<std::size_t>(pageSize));
  std::printf("HookConcurrencyTest: %d checks passed over %d rounds x %d threads\n", checks,
              kRounds, kThreads);
  return 0;
}
