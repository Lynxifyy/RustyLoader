#pragma once

/**
 * @file HookInstallGate.hpp
 * @brief Decides when the deferred game-hook install may run.
 *
 * <p>The hooks used to install from the rustyloader's `enableLoadedMods` call, which the game activity
 * makes in `onCreate` <em>before</em> the engine's graphics backend and the `libminecraftpe.so`
 * relocation have finished. Two things go wrong there:
 *
 * <ul>
 *   <li>The RTTI/vtable resolution reads the game module's `.rela.dyn` and vtables, which are not
 *       fully mapped yet, so the slot resolves to nothing and the install silently bails — the
 *       "Hook installed: no" the diagnostics report.</li>
 *   <li>Even when it resolves, the render seam it hooks is not yet being driven, so the first frames
 *       the feed needs to observe are gone before the hook exists.</li>
 * </ul>
 *
 * <p>The install is therefore deferred to the game's own frame tick, which by definition runs after
 * the runtime is up and on the same thread that calls the render entry (so the code patch never
 * races the renderer). This gate is the pure rule for when that deferred install runs, so the
 * "installed exactly once, never waited forever" invariants are host-tested without a device.
 *
 * <p>A single frame tick is <em>not</em> proof the runtime is settled: {@code ArmGameHookInstall}
 * runs from the activity's {@code onCreate}, and the first frame can arrive before
 * {@code libminecraftpe.so} is fully mapped and relocated, which is exactly the "Hook installed: no"
 * case this gate exists to avoid. The gate therefore observes a short grace of frame ticks first
 * (each tick is a real rendered frame, so the grace is measured in frames, not wall time), and the
 * give-up deadline is checked even while the grace is still running, so a runtime that never
 * produces enough frames still settles.
 */

#include <atomic>
#include <cstdint>

namespace pl::runtime {

/** What the caller should do on this frame. */
enum class InstallDecision {
    /** Not yet: keep ticking. */
    Wait,
    /** The runtime is up — install the hooks now. */
    Install,
    /** The wait exceeded its budget; give up so the state is never left "pending" forever. */
    GiveUp,
};

/**
 * @brief Whether the runtime-up probe is satisfied.
 *
 * <p>The frame floor alone is not proof the engine is up: {@code ArmGameHookInstall} runs from the
 * activity's {@code onCreate}, and a frame tick can arrive before {@code libminecraftpe.so} is fully
 * mapped and relocated. The present probe ({@code eglSwapBuffers}) is the real "the engine has
 * rendered a frame" signal. This is the pure rule the gate consults.
 *
 * @param presentProbeLive whether the present hook is installed
 * @param presents        the present counter, when the probe is live
 * @return true when the probe is unavailable (nothing to block on — the frame floor still gates the
 *         install), or when it is live and has observed at least one present
 */
inline bool RuntimeProbeSatisfied(bool presentProbeLive, std::uint64_t presents) {
    if (!presentProbeLive) return true;
    return presents != 0;
}

/**
 * @brief The deferred-install state machine.
 *
 * <p>Pure and allocation-free: it only counts frame ticks against a monotonic clock. {@link #start}
 * arms it at rustyloader-init time; {@link #tick} is called once per game frame and reports the
 * decision. Once it has decided (install or give up) it stays resolved and reports {@code Wait}
 * forever, so the install can never run twice.
 */
class HookInstallGate {
public:
    /**
     * Frames to observe before installing.
     *
     * <p>Four, not one: the first frames after {@code onCreate} can run before the game module is
     * fully mapped and relocated, so the install would resolve nothing. Four rendered frames are a
     * few tens of milliseconds — imperceptible on a loading screen, but enough for the runtime to
     * settle.
     */
    static constexpr int kMinFrameTicks = 4;
    /** Never wait longer than this for the runtime; a stuck loading screen must not pend forever. */
    static constexpr long long kGiveUpMs = 30'000;

    /** Never defer more than this many times; a runtime that never delivers rules must settle. */
    static constexpr int kMaxDefers = 8;

    /**
     * Arms the gate. {@code nowMs} is a monotonic millisecond timestamp.
     *
     * <p>Called from the enable thread while {@link #tick} runs on the game thread, so every field
     * is atomic: the two threads share this object without a lock, and a plain {@code bool} here was
     * a data race.
     */
    void start(long long nowMs) {
        startedMs_.store(nowMs, std::memory_order_relaxed);
        frameTicks_.store(0, std::memory_order_relaxed);
        deferredCount_.store(0, std::memory_order_relaxed);
        resolved_.store(false, std::memory_order_relaxed);
    }

    /** @return true once the gate has produced a decision and will never produce another. */
    bool isResolved() const { return resolved_.load(std::memory_order_acquire); }

    /**
     * Re-arms after a deferred install.
     *
     * <p>A tick can decide {@code Install} while the install body is not yet able to run (the
     * launcher has not delivered the signature rules). Without this the gate stays resolved and
     * every later tick reports {@code Wait}, so the hooks never install even once the rules arrive
     * - the deferred install would be lost for the whole session. Re-arming schedules another
     * attempt and counts it, so a runtime that never delivers the rules still gives up eventually
     * rather than retrying forever.
     *
     * @param nowMs the monotonic time to re-arm at
     * @return the number of deferred re-arms so far
     */
    int defer(long long nowMs) {
        startedMs_.store(nowMs, std::memory_order_relaxed);
        resolved_.store(false, std::memory_order_relaxed);
        return deferredCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    /** How many times the install was deferred and re-armed. */
    int deferredCount() const { return deferredCount_.load(std::memory_order_relaxed); }

    /** The number of frame ticks observed so far (diagnostics). */
    int frameTicks() const { return frameTicks_.load(std::memory_order_relaxed); }

    /**
     * Advances one frame and returns the decision. A resolved gate always returns Wait.
     *
     * <p>Installing requires <em>both</em> the frame floor and the runtime-up probe: a frame tick is
     * not proof the engine has settled, so a satisfied floor with an unsatisfied probe keeps waiting
     * (the deadline still fires, so a runtime that never presents settles rather than pending
     * forever). The one-argument overload keeps the old behaviour for a caller with no probe.
     */
    InstallDecision tick(long long nowMs, bool runtimeUp) {
        if (resolved_.load(std::memory_order_acquire)) return InstallDecision::Wait;
        const int ticks = frameTicks_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (ticks >= kMinFrameTicks && runtimeUp) {
            resolved_.store(true, std::memory_order_release);
            return InstallDecision::Install;
        }
        // Check the deadline even while the frame grace is still running: a runtime that never
        // delivers enough frames (or never satisfies the probe) must still settle rather than pend
        // forever.
        if (nowMs - startedMs_.load(std::memory_order_relaxed) >= kGiveUpMs) {
            resolved_.store(true, std::memory_order_release);
            return InstallDecision::GiveUp;
        }
        return InstallDecision::Wait;
    }

    /** Advances one frame with no probe, treating the runtime as up once the frame floor is met. */
    InstallDecision tick(long long nowMs) { return tick(nowMs, /*runtimeUp=*/true); }

private:
    std::atomic<long long> startedMs_{0};
    std::atomic<int> frameTicks_{0};
    std::atomic<int> deferredCount_{0};
    std::atomic<bool> resolved_{false};
};

} // namespace pl::runtime
