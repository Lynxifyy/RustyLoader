#pragma once

/**
 * @file BerryApiBridge.h
 * @brief Loads the bundled BerryAPI native runtime and reports what it can do.
 *
 * <p>BerryAPI (`libBerryAPI.so`, https://github.com/Lynxifyy/BerryAPI) is a Bedrock client runtime:
 * it installs its own hook backend, drives a per-frame render seam and owns the voice, cosmetics,
 * replay and script subsystems. It is a *separate* library with its own version, so the launcher
 * never links it at build time — this bridge `dlopen`s it and talks to it through the small C ABI
 * BerryAPI exports (`BERRY_Inject`/`BERRY_Detach`/`BERRY_IsAttached`/`BERRY_Version`).
 *
 * <p><b>Fail-closed.</b> Every entry point is resolved by name; a missing library, a missing symbol
 * or a version this build does not understand leaves {@link Available} false and every capability
 * false. Nothing here dereferences a guessed address or claims a subsystem it cannot confirm. When
 * the library is present, its ELF constructor auto-attaches it, so {@link Attached} reflects a live
 * hook backend rather than a promise.
 *
 * <p><b>What this does not do.</b> BerryAPI's World and Combat modules read game state through a
 * `LevelSeam` the embedder supplies; BerryAPI itself ships no Bedrock signature table (see its
 * `ResolveCoreSignatures`, which deliberately closes the table until a module registers one). So
 * {@link Capability::WorldFeed} is false until a seam is bound from a signature pack, and the
 * modules that need an entity feed stay honestly unavailable rather than reporting a reading that
 * was never taken. This bridge is the reporting half; binding the seam is a separate, per-build
 * step.
 */

#include <cstdint>
#include <string>

#include "pl/Export.hpp"
#include "pl/runtime/BerryReplayMirror.hpp"
#include "pl/runtime/BerryGovernorMirror.hpp"
#include "pl/runtime/BerryCosmeticMirror.hpp"

namespace pl::berry {

/**
 * @brief A capability the client can grey a feature on.
 *
 * <p>Only bits this bridge can actually confirm are ever set. `WorldFeed` is present so the client
 * has one place to ask, and it stays clear until an embedder seam is bound.
 */
enum class Capability : std::uint32_t {
  None = 0,
  /** The bundled `libBerryAPI.so` loaded and its C ABI resolved. */
  LibraryLoaded = 1u << 0,
  /** BerryAPI reports an attached hook backend (`BERRY_IsAttached`). */
  Attached = 1u << 1,
  /** A `LevelSeam` is bound, so world/entity reads can return real values. Not yet provided. */
  WorldFeed = 1u << 2,
};

/** Bitwise-or for the capability mask. */
PL_EXPORT Capability operator|(Capability a, Capability b);

/** Bitwise-and, so a caller can test one bit. */
PL_EXPORT Capability operator&(Capability a, Capability b);

/** True when every bit in `flag` is set in `mask`. */
PL_EXPORT bool HasCapability(Capability mask, Capability flag);

/**
 * @brief Loads the bundled BerryAPI library once, and reports whether it is usable.
 *
 * <p>Idempotent: the first call `dlopen`s the library and resolves the ABI; every later call
 * returns the cached answer. Safe to call from any thread. The library is never unloaded, because
 * BerryAPI owns threads and hooks once attached and unloading it would tear them down under a
 * running game.
 */
PL_EXPORT bool EnsureLoaded();

/** True when the library loaded and its C ABI resolved. */
PL_EXPORT bool Available();

/** BerryAPI's own version string (`BERRY_Version`), or an empty string when unavailable. */
PL_EXPORT std::string Version();

/**
 * @brief The last lines BerryAPI logged, joined by newlines.
 *
 * <p>Reads the library's own bounded ring (`Berry::Log::Recent`), which keeps the script-load
 * failure line. Empty when the library is absent. Diagnostic only: the launcher writes it next to
 * the script so a failed load names its reason.
 */
PL_EXPORT std::string RecentLog();

/**
 * @brief Whether BerryAPI reports a live hook backend.
 *
 * <p>Resolved through `BERRY_IsAttached`. False when the library is absent or its own attach
 * failed (for example, no usable hook backend on the device).
 */
PL_EXPORT bool Attached();

/**
 * @brief Attaches BerryAPI if it is not already attached, at most once per process.
 *
 * <p>Loads the library if needed, then calls `BERRY_Inject`. Idempotent: a second call after a
 * successful attach is a cheap query, and a second call after a failure does not retry (a retry
 * would install a half-built hook set). Returns whether BerryAPI now reports an attached hook
 * backend. Safe to call from the launcher's session start; a failure is reported, never fatal.
 */
PL_EXPORT bool EnsureAttached();

/**
 * @brief Attaches BerryAPI with the script host configured, at most once per process.
 *
 * <p>This is the config entry point the launcher uses. It calls `BERRY_InjectWithConfig` with a
 * `BerryConfigC` that carries the per-instance script and data directories, the Ed25519 publisher
 * anchor and the dev-mode flag, so BerryAPI builds its client composition root and loads the script
 * from {@code scriptDirectory}. The plain {@link EnsureAttached} remains the fallback for a library
 * that predates the config ABI; that fallback starts the runtime but leaves scripts off.
 *
 * <p>All strings are borrowed for the duration of the call; BerryAPI copies what it keeps. An empty
 * string is passed as null, which is BerryAPI's documented "not configured" value. Fail-closed: a
 * missing library, a missing config symbol (falls back to `BERRY_Inject`) or a failed attach returns
 * false and leaves {@link Attached} false.
 *
 * @param scriptDirectory directory containing the active script's `manifest.json`, or empty
 * @param anchorKey       hex Ed25519 public key the manifest is verified against, or empty
 * @param devMode         true skips the signature and source-hash checks (debug builds only)
 * @param dataDirectory   root for the sandboxed `fs` store, or empty for in-memory only
 * @param localPlayerId   the local player's runtime entity id, or 0 when not known
 */
PL_EXPORT bool EnsureAttachedWithConfig(const std::string &scriptDirectory,
                                        const std::string &anchorKey,
                                        bool devMode,
                                        const std::string &dataDirectory,
                                        std::uint64_t localPlayerId);

/**
 * @brief Installs this embedder's input injector into BerryAPI, at most once per process.
 *
 * <p>BerryAPI routes a script's {@code intent.request("use_input")} through an injector the
 * embedder installs; while none is installed the binding fails closed. The injector here hands the
 * press to {@code org.chimeramc.client.core.berry.BerryInputBridge}, which posts a real
 * {@code MotionEvent} to the game's dispatcher on the main thread. Nothing reaches into game memory,
 * so the server sees an ordinary throw.
 *
 * <p>Called automatically after a successful attach. Returns false when the library has no such
 * entry point (an older build) or refused the install, in which case a script sees the feature as
 * unavailable rather than a press that vanished. Idempotent and safe from any thread.
 */
PL_EXPORT bool InstallInputInjector();

/**
 * @brief Drives BerryAPI's frame and 20 Hz tick from the game's frame pump.
 *
 * <p>The library installs no tick or frame hook of its own, so the host calls these on the thread
 * that already runs the game's tick and render frame. Safe before attach: a no-op until the
 * symbols resolve. The tick accumulator is capped, so a stall never fast-forwards the script host.
 *
 * @param dtSeconds seconds since the previous frame; a non-positive value only pumps the frame
 */
PL_EXPORT void PumpFrame(double dtSeconds);

/**
 * @brief Presents the overlay batch BerryAPI deferred, on the calling thread.
 *
 * Must be called from the game's present boundary (eglSwapBuffers), where the
 * GL context is current. A no-op until the runtime is loaded.
 */
PL_EXPORT void PresentPending();

/**
 * @brief The live script-host state, as reported by `BERRY_ScriptStatus`.
 *
 * <p>Every string is copied out of the library before this returns: the library's pointers are
 * borrowed only until its next tick.
 */
struct ScriptState {
  bool loaded = false;
  bool suspended = false;
  std::string name;
  std::string version;
  std::string lastError;
  std::uint64_t ticks = 0;
  std::uint64_t frames = 0;
};

/** @brief Reads the live host state; all-empty/false when the library or the symbol is absent. */
PL_EXPORT ScriptState ScriptStatus();

/** @brief Runs one pending reload check; true when a new revision was accepted. */
PL_EXPORT bool ScriptReload();

/**
 * @brief The capability mask, built only from readings that succeeded.
 *
 * <p>`LibraryLoaded` is set once the ABI resolves; `Attached` mirrors {@link Attached}. `WorldFeed`
 * is deliberately never set here: BerryAPI's World module has no seam bound in this build, so the
 * launcher must not present its world/entity features as working.
 */
PL_EXPORT Capability Capabilities();

/**
 * @brief A one-line status for the Diagnostics screen and the About page.
 *
 * <p>Never empty: an unavailable library reports why (for example "BerryAPI: not bundled"), so a
 * missing backend is visible before a launch rather than silently absent.
 */
PL_EXPORT std::string Summary();

/**
 * @brief Binds the launcher's local-player world seam into BerryAPI, if it can.
 *
 * <p>BerryAPI's World/Combat/Render modules read game state through a `LevelSeam`; without one
 * every world/entity read fails closed and the dependent modules stay unavailable. This binds the
 * one seam this build can honestly supply — the local player's position and view rotation, read
 * from the same `ClientInstance` vtable slot the render feed uses (see `GameLocalPlayer`).
 *
 * <p>Order: load BerryAPI, query `BERRY_WorldSeamStructSize`/`BERRY_WorldSeamAbiVersion`, and bind
 * only when the host's mirrored struct matches both. A mismatch (a library built against another
 * ABI) is reported and nothing is bound, so a layout drift can never be bound through. The
 * `WorldFeed` capability turns on only after a successful bind.
 *
 * <p>Idempotent and fail-closed: a missing library, a missing symbol or a mismatch returns false
 * and leaves the world feed off. Safe to call once at session start, after {@link EnsureAttached}.
 */
PL_EXPORT bool BindWorldSeam();

/** True when the launcher's local-player seam is bound into BerryAPI. */
PL_EXPORT bool WorldSeamBound();

/**
 * @brief The replay surface, or null when this library does not provide one.
 *
 * <p>Resolves `BERRY_GetReplayApi` and checks `BERRY_ReplayStructSize`/`BERRY_ReplayAbiVersion`
 * against the host's mirror before returning it, so a layout drift is refused by a number. The
 * returned pointer is owned by the library and stays valid for the process's lifetime; a caller must
 * still treat every field as optional.
 */
PL_EXPORT const ReplayApiMirror *ReplayApi();

/** True when the replay surface resolved and passed its ABI check. */
PL_EXPORT bool ReplayAvailable();

/**
 * @brief The performance-governor surface, or null when this library does not provide one.
 *
 * <p>Resolves `BERRY_GetGovernorApi` and checks `BERRY_GovernorStructSize`/`BERRY_GovernorAbiVersion`
 * against the host's mirror before returning it. The returned pointer is owned by the library.
 */
PL_EXPORT const GovernorApiMirror *GovernorApi();

/** True when the governor surface resolved and passed its ABI check. */
PL_EXPORT bool GovernorAvailable();

/**
 * @brief The cosmetics surface, or null when this library does not provide one.
 *
 * <p>Resolves `BERRY_GetCosmeticApi` and checks `BERRY_CosmeticStructSize`/
 * `BERRY_CosmeticAbiVersion` against the host's mirror before returning it. The returned pointer is
 * owned by the library; a caller must still treat every field as optional.
 */
PL_EXPORT const CosmeticApiMirror *CosmeticApi();

/** True when the cosmetics surface resolved and passed its ABI check. */
PL_EXPORT bool CosmeticAvailable();

} // namespace pl::berry
