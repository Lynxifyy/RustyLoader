#include "pl/runtime/RegisterAwareHook.h"

#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <ctime>

#include "pl/render/PresentFrameEffect.hpp"
#include "pl/runtime/OptifineMode.h"
#include "pl/runtime/BerryApiBridge.h"

#if !defined(__aarch64__)
#error "RegisterAwareHook is only implemented for AArch64; the rustyloader builds arm64-v8a only."
#endif

using pl::runtime::PassthroughContext;

extern "C" void *RecordPassthroughCall(PassthroughContext *context) {
  if (context != nullptr) {
    context->counter.fetch_add(1, std::memory_order_relaxed);
    return reinterpret_cast<void *>(__atomic_load_n(&context->original, __ATOMIC_ACQUIRE));
  }
  return nullptr;
}

// Per-detour states, with C linkage so the assembly can reference them by their plain symbol names.
extern "C" {

PassthroughContext pl_runtime_passthrough_ctx_skinCape{};
PassthroughContext pl_runtime_passthrough_ctx_textureBind{};
PassthroughContext pl_runtime_passthrough_ctx_packetRead{};
PassthroughContext pl_runtime_passthrough_ctx_swapBuffers{};

PassthroughContext *pl_runtime_passthrough_skinCape_ptr() {
  return &pl_runtime_passthrough_ctx_skinCape;
}
PassthroughContext *pl_runtime_passthrough_textureBind_ptr() {
  return &pl_runtime_passthrough_ctx_textureBind;
}
PassthroughContext *pl_runtime_passthrough_packetRead_ptr() {
  return &pl_runtime_passthrough_ctx_packetRead;
}
PassthroughContext *pl_runtime_passthrough_swapBuffers_ptr() {
  return &pl_runtime_passthrough_ctx_swapBuffers;
}

// The per-detour record stubs. A veneer cannot itself take the address of its context through
// `@PAGE`/`@PAGEOFF` in inline assembly (the integrated assembler rejects the ADRP fixup for a
// data symbol), so each veneer `bl`s its own stub instead; the stub does the addressing in C++
// where the compiler emits a correct relocation, bumps the counter and returns the original
// trampoline in x0 for the veneer to tail-branch to.
void *pl_runtime_passthrough_skinCape_record() {
  return RecordPassthroughCall(&pl_runtime_passthrough_ctx_skinCape);
}
void *pl_runtime_passthrough_textureBind_record() {
  return RecordPassthroughCall(&pl_runtime_passthrough_ctx_textureBind);
}
void *pl_runtime_passthrough_packetRead_record() {
  return RecordPassthroughCall(&pl_runtime_passthrough_ctx_packetRead);
}

// The swap veneer's own counters. Kept separate from PassthroughContext so the frame-boundary stamp
// is written only by this seam, and the other three veneers pay no clock read.
std::atomic<std::uint64_t> pl_runtime_swap_buffers_count{0};
std::atomic<long long> pl_runtime_swap_buffers_last_us{0};

// The TID of the thread that runs the present call (the render/game thread), latched on the first
// present. 0 until then. Used to pin the real render thread rather than the process main thread.
std::atomic<int> pl_runtime_render_tid{0};

// The swap record stub: stamps the frame boundary, then returns the original trampoline for the
// veneer to tail-branch to. The veneer has already saved the argument registers it must preserve
// (x0..x18 and q0..q7), so the present call's incoming arguments survive untouched.
void *pl_runtime_passthrough_swapBuffers_record() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  const long long nowUs =
      static_cast<long long>(ts.tv_sec) * 1000000LL + ts.tv_nsec / 1000LL;
  pl_runtime_swap_buffers_last_us.store(nowUs, std::memory_order_relaxed);
  pl_runtime_swap_buffers_count.fetch_add(1, std::memory_order_relaxed);
  // Latch the render thread's TID once, so CPU-affinity pinning targets the thread that draws rather
  // than whatever thread ran the apply pass.
  if (pl_runtime_render_tid.load(std::memory_order_relaxed) == 0) {
    pl_runtime_render_tid.store(static_cast<int>(::gettid()), std::memory_order_relaxed);
  }
  // The same stamp is the in-game frame-rate feed for the dynamic-render-distance governor: it is
  // the only clock read on this path, and a no-op unless that item is enabled.
  pl::runtime::NotePresentFrame(nowUs);
  // Run the present-frame effects (frame generation / motion blur) here, before the real swap: the
  // back buffer still holds the frame the engine just drew, which is what they blend. This is a
  // no-op unless a module is enabled and the seam installed, and it fails closed inside.
  // BerryAPI's overlay batch is built on the tick thread (no GL context) and
  // presented here, on the render thread, before the real swap.
  pl::berry::PresentPending();
  pl::render::OnPresentBoundary();
  return reinterpret_cast<void *>(
      __atomic_load_n(&pl_runtime_passthrough_ctx_swapBuffers.original, __ATOMIC_ACQUIRE));
}

} // extern "C"

// ---------------------------------------------------------------------------------------------
// Return-transparent passthrough veneer (AArch64).
//
// Frame layout, pushed low-to-high (SP after each store):
//   stp q0,q1 [sp,#-32]!   q0..q7   -> 128 bytes (4 pairs of 128-bit regs, 32 bytes each)
//   stp x0,x1 ... x14,x15 [sp,#-16]! -> 128 bytes (8 pairs of 64-bit regs, 16 bytes each)
//   stp x16,x17 [sp,#-16]!           -> 16 bytes (scratch, reused for the branch target)
//   stp x18,x30 [sp,#-16]!           -> 16 bytes (platform reg + return address)
//        total     288 bytes, 16 aligned.
//
// Sequence:
//   1. save q0..q7, x0..x15, x16..x17, x18/x30
//   2. x0 = &context; bl RecordPassthroughCall (returns original trampoline in x0)
//   3. stash the trampoline into the x16 slot [sp,#16] (x16 is scratch; the original
//      function does not read it as an argument)
//   4. restore x18/x30, pick up the trampoline into x16, skip the x16/x17 slot, restore
//      x14..x0 and q0..q7
//   5. br x16  -> the original returns straight to the detour's caller; LR untouched, so
//      whatever the game function returns (x0 pointer, x8 sret, q0 FP value) survives.
//
// x19..x29 are callee-saved; RecordPassthroughCall preserves them under AAPCS, and the veneer
// never touches them, so they ride through untouched as well.
//
// Register set, and why it is enough: these veneers attach only at a standard AAPCS64 entry (an
// exported function or a vtable slot). At such an entry the caller already treats q16..q31, NZCV
// and FPCR/FPSR as clobbered by the callee, so the veneer does not need to preserve them for the
// caller. What it MUST preserve is the argument set the tail-called original reads: x0..x7, x8
// (the indirect-result pointer) and q0..q7 (HFA/SIMD arguments) -- which is exactly the set saved
// across the recordStub call. If a hook is ever placed at a non-standard or mid-function site,
// that assumption breaks and q16..q31/NZCV would have to be saved too; do not attach this veneer
// there without revisiting this.

#define PASSTHROUGH_VENEER(symbol, recordStub)                                        \
  extern "C" __attribute__((naked, used, noinline)) void symbol(void) {                \
    __asm__ __volatile__(                                                              \
        /* 1. save volatile registers */                                               \
        "stp q0, q1, [sp, #-32]!\n"                                                    \
        "stp q2, q3, [sp, #-32]!\n"                                                    \
        "stp q4, q5, [sp, #-32]!\n"                                                    \
        "stp q6, q7, [sp, #-32]!\n"                                                    \
        "stp x0, x1, [sp, #-16]!\n"                                                    \
        "stp x2, x3, [sp, #-16]!\n"                                                    \
        "stp x4, x5, [sp, #-16]!\n"                                                    \
        "stp x6, x7, [sp, #-16]!\n"                                                    \
        "stp x8, x9, [sp, #-16]!\n"                                                    \
        "stp x10, x11, [sp, #-16]!\n"                                                  \
        "stp x12, x13, [sp, #-16]!\n"                                                  \
        "stp x14, x15, [sp, #-16]!\n"                                                  \
        "stp x16, x17, [sp, #-16]!\n"                                                  \
        "stp x18, x30, [sp, #-16]!\n"                                                  \
        /* 2. record + get the original trampoline: the stub does the context addressing in \
            C++ (a data-symbol ADRP fixup is rejected in inline asm) and returns the original \
            trampoline in x0. */                                                       \
        "bl " #recordStub "\n"                                                         \
        /* 3. stash the trampoline into the x16 slot (sp + 16: x16,x17 were saved there) */ \
        "str x0, [sp, #16]\n"                                                          \
        /* 4. restore, ending with sp back at entry */                                 \
        "ldp x18, x30, [sp], #16\n"                                                    \
        "ldr x16, [sp]\n" /* x16 = original trampoline */                              \
        "add sp, sp, #16\n" /* skip the x16/x17 slot */                                \
        "ldp x14, x15, [sp], #16\n"                                                    \
        "ldp x12, x13, [sp], #16\n"                                                    \
        "ldp x10, x11, [sp], #16\n"                                                    \
        "ldp x8, x9, [sp], #16\n"                                                      \
        "ldp x6, x7, [sp], #16\n"                                                      \
        "ldp x4, x5, [sp], #16\n"                                                      \
        "ldp x2, x3, [sp], #16\n"                                                      \
        "ldp x0, x1, [sp], #16\n"                                                      \
        "ldp q6, q7, [sp], #32\n"                                                      \
        "ldp q4, q5, [sp], #32\n"                                                      \
        "ldp q2, q3, [sp], #32\n"                                                      \
        "ldp q0, q1, [sp], #32\n"                                                      \
        /* 5. tail-branch to the original. Guard a null trampoline: if the backend   \
            has not published `original` yet, `br x16` would fault at 0x0. Returning \
            0 records the call and does nothing instead of crashing the render thread. */ \
        "cbz x16, 1f\n"                                                                \
        "br x16\n"                                                                     \
        "1:\n"                                                                         \
        "mov x0, #0\n"                                                                 \
        "ret\n"                                                                        \
        : /* no outputs */                                                             \
        : /* no inputs */                                                              \
        : "memory");                                                                   \
  }

PASSTHROUGH_VENEER(pl_runtime_passthrough_skinCape_addr,
                   pl_runtime_passthrough_skinCape_record)
PASSTHROUGH_VENEER(pl_runtime_passthrough_textureBind_addr,
                   pl_runtime_passthrough_textureBind_record)
PASSTHROUGH_VENEER(pl_runtime_passthrough_packetRead_addr,
                   pl_runtime_passthrough_packetRead_record)
PASSTHROUGH_VENEER(pl_runtime_passthrough_swapBuffers_addr,
                   pl_runtime_passthrough_swapBuffers_record)