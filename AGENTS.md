# AGENTS.md

## Build
- Android-only CMake target (`rustyloader`), C++20, NDK toolchain. `CMakeLists.txt` fails fast
  off-Android, and on any ABI other than `arm64-v8a` (the only ABI the client ships, and the only
  one GlossHook is vendored for). GlossHook static lib lives at `lib/ARM64/libGlossHook.a`.
- Sources are listed explicitly in `RUSTYLOADER_SOURCES`; **a new `.cpp` must be added there** or it
  silently will not build into the library. A new *pure* helper should also be added to
  `tests/cosmetics/run_tests.sh`, which is where the host tests live.
- Fetched dependencies are pinned by commit in `CMakeLists.txt` and listed with their licences in
  `NOTICE`. `README.md` covers the build, the host tests, the mod-facing API and the ABI policy.

## JNI symbol naming
- JNI exports bind to the **`org.chimeramc.client.*`** package
  (`Java_org_chimeramc_client_*`). The launcher's `PreloaderInput` lives at
  `org.chimeramc.client.preloader.PreloaderInput` (its source directory is
  `.../launcher/rustyloader/`, but the package is `org.chimeramc.client.preloader`).
  Verify a build with
  `llvm-nm -D --defined-only <built librustyloader.so> | grep Java_org_chimeramc_client`.

## Pattern scanning / hooks
- `pl::memory::resolveSignature(s)` scans a module's **executable** `/proc/self/maps` regions for
  byte signatures; `resolveVtableFunction("14TypeName", slot, module)` resolves an RTTI-named
  vtable slot through `.rodata`/`.data.rel.ro`; `pl::memory::hook` installs a detour. All are used
  by `GameHooks.cpp` / `GameLocalPlayer.cpp`.
- **Module regions are matched by the exact basename** of the maps path column
  (`pl/memory/ModulePathMatch.hpp`), never `strstr` over the whole line, or `librustyloader.so`
  would also collect `librustyloader_extra.so`.
- **Region bytes are read with `process_vm_readv`**, in 1 MB windows with an overlap, so a region
  that unmaps mid-scan is skipped rather than faulting. The automaton state is reset per window;
  the overlap is what keeps a match spanning a boundary.
- **The signature cache is keyed by the module's ELF build id** (`pl/memory/ElfBuildId.hpp`), so a
  game update relinks `libminecraftpe`, the id changes, and the patterns are re-derived instead of
  answered from the previous build. The module cache is re-validated with two probes (ELF magic at
  the base and the last region), not one per region: bionic unmaps a library's reservation as a
  single range, so per-region probes only bought syscalls.
- **Vtable resolutions are cached on disk too** (`pl/memory/VtableCache.hpp`, `VtableCache.cpp`).
  The resolved RVA is stored per module build id in the same directory as the signature cache
  (`SetSignatureCacheDirectory`, shared through `ResolutionCacheDirectory()`), keyed `v:<type>` for
  an address point and `s:<type>:<slot>` for one slot. A hit is validated against `.data.rel.ro`
  before it is trusted, and a miss falls back to the scan, so an unset directory is the
  always-correct path. Writes go through `WriteFileAtomically`.
- The exact-anchor scan skips the automaton transition for a byte that starts no anchor while it is
  in the root state, and masked patterns are bucketed by the byte values their anchor accepts
  (`BucketByAnchorByte`), so neither cost is paid per byte of `.text`.
- A lookup never `dlopen`s: only `RTLD_NOLOAD`, so resolving a signature cannot load a library as
  a side effect or leak a handle.
- Per-version byte signatures and offsets come from `GameHookRules` JSON, configured
  from the launcher via `nativeConfigureSignatureRules(rulesPath, version)`. Keep new
  rules there rather than hardcoding a build list in C++.

## Adaptive render budget
- `rust/preloader-core/src/budget.rs` is the reference rule (pure, 35 host tests including a
  deterministic 20k-sample property test). `include/pl/runtime/AdaptiveRenderBudget.hpp` is the
  in-process mirror, pinned to the same sequences by `tests/cosmetics/AdaptiveRenderBudgetTest.cpp`.
- The budget sheds the optional present-frame pass first (a real fullscreen pass), then the
  resolution scale, then render distance, with a long restore window. A sample outside `(0, 250]`
  ms is ignored so a loading screen is not treated as a rendering cost.
- **Honest limit:** the game exports no options setter, so only the effects decision is applied.
  The scale/distance are reported, not pushed into Bedrock. Do not claim otherwise.

- **Join grace is the same seam's second lever.** `nativeSetJoinGrace(true)` makes
  `AdaptiveEffectsAllowed()` return false and `JoinGraceActive()` true, so the optional present-frame
  composite stands down while a server pack is downloaded and applied. The launcher owns the timed
  window and re-applies it after the native library loads; the game's own frame is untouched.

## Local-player feed (`GameLocalPlayer`)
- Hooks `ClientInstance` vtable slot 31 (resolved by RTTI name) to capture the live
  local player once per frame; publishes a seqlock-protected snapshot read by Java.
  Fail-closed: no hook / no world reads as "no data". Field offsets `Actor+0x230`
  (position) and `Actor+0x238` (rotation) are shared across the targeted builds.

## Player-render hook (`GamePlayerRender`)
- **Hook point: `LivePlayerRenderer::render`, primary-vtable slot 17**, resolved by RTTI name
  (`resolveVtableFunction("18LivePlayerRenderer", 17, "libminecraftpe.so")`). No per-build code
  address is baked in; the slot index is overridable from the signature rules
  (`playerRenderVtableIndex`), default 17. See `docs/player-render-hook.md` for the full finding
  and the identification method (RTTI name → vtable dump → per-slot string scan: slot 17 is the
  only slot referencing `variable.player_x_rotation` / `is_first_person` / `is_using_vr`).
- **The detour is a pure passthrough.** The game strips symbols, so the render entry's C++
  signature is not recoverable; the hook forwards `x0..x7` unchanged and dereferences nothing.
  That is what makes an unknown ABI safe — a wrong signature cannot read freed memory or corrupt
  a return value because no argument is ever touched.
- **What it provides:** `IsPlayerRenderHookLive()` and `ReadPlayerRenderStats()` →
  `{renderTick, callsThisFrame, totalCalls, msSinceLastRender}`. The renderer runs once per
  rendered player, so `callsThisFrame > 1` is direct evidence it covers non-local players too.
  The render tick is the per-frame clock the launcher's native cape/pet physics advance on.
- **Fail-closed:** unresolved slot / failed install / renderer never ran → the launcher keeps the
  resource-pack path. Never crashes, never partially renders. Runtime-detected, no version
  allowlist.

## Engine image pipeline (`mce_image_hook`) — the cape memory-corruption fix
- **`mce::Image` is opaque; build it through the engine, never by hand.** It is a 0x30-byte handle
  (derived from `SerializedSkinRef`: base skin at `+0x78`, cape at `+0xa8`, exactly 0x30 apart) whose
  backing buffer RenderDragon frees with its own allocator. A launcher-side `malloc`/`std::vector`
  handed to it faults on free or double-frees, and hand-filling the struct gives the black-box
  texture because the internal buffer metadata is wrong. `mce_image_hook.cpp` is the only place the
  engine loader is called; everything goes through `BuildImageFromPng`/`BuildImageFromRgba`.
- **The loader's ABI is sret-in-`x8`, and the previous code got it wrong.** Disassembly of
  `mce::ImageUtils::loadImageFromMemory` at the `imageLoaderSig` address (`0x14df7ce4` in
  1.26.60.28; the pattern matches exactly once) shows `mov x19, x8` in the prologue and the success
  flag written at `[x19, #0x10]` — the AArch64 indirect-return convention with the return pointer
  in `x8`. The real argument mapping is `x0 = out image`, `x1 = ImageFormat`, `x2 = data`,
  `x3 = size`, `x4 = bool`. The old `using LoadImageFn = void(*)(void* sret, void* out, u32, const
  u8*, size_t, bool)` mapped `x0=sret, x1=out, x2=format, ...` and never supplied `x8`, i.e. it
  passed the out-struct where the format belongs — the source of the corruption. **The fix is a type
  fix:** declare the return type as a struct larger than 16 bytes (`LoaderReturn`) and Clang emits
  the `x8` sret ABI itself; the generated code (`add x8, sp, #0x8` before the `blr`, flag read from
  `sret+0x10`) is the proof. Do not go back to a hand-written `void(...)` signature.
- **ImageFormat values the loader accepts are `{0, 1, 3, 4}`** (read from the dispatch in the same
  routine: `cmp w21, #1`, `sub w8, w21, #3; cmp w8, #2`). `0` is auto-detect → `stb_image`, which
  decodes PNG (the cape texture route); `4` is RGBA8 (a memcpy). `renoir::ThirdParty::stbi_*` is
  present in the binary, confirming the PNG path.
- **Installation is gated on a live probe, not a version list.** `InitMceImageHook` runs a one-shot
  probe: build a real 1×1 PNG through the loader. Success proves both the address and the ABI;
  failure refuses the detour and keeps the already-proven `SwapCapeImage` struct-swap. This is the
  runtime-detected, never-allowlisted rule the other seams follow.
- **The loader seam has no id — key substitutions by content hash.** `loadImageFromMemory` receives
  only raw bytes, so `SetContentSubstitution(sourceBytes -> replacementRgba)` keys on the FNV-1a of
  the *incoming* bytes (stable across loads), and `ArmNextImageOverride` is the one-shot for a known
  upload the caller triggers. The detour rewrites `data`/`size`/`format` and calls the original with
  the same sret pointer, so it stays transparent.
- **Texture cache flush is a proven-callback seam, not a fabricated one.** `mce::TextureGroup` /
  `SkinRepository` are not RTTI-resolvable in the stripped binary, so `RequestTextureCacheFlush`
  invokes a caller-installed `TextureFlushFn` and honestly returns false when none is proven (the
  caller then treats the change as next-bind, not live).
- **`EngineAllocate`/`EngineFree` refuse foreign and double frees** (tracked set + stored alignment
  so the aligned `operator delete` matches its `operator new`). Prefer the engine's own allocation
  via `BuildImageFrom*`; use these only when a buffer must exist before the engine call.

## Allocator interposition (removed — do not reintroduce)
- The Tier-1 "allocator" item used to define `malloc`/`free`/... and forward them to a
  statically linked mimalloc (v2.1.7), with the switch flipped by a load-time constructor. It is
  **removed**: `-fvisibility=hidden` meant the definitions never reached the game's allocations,
  while the rustyloader's own `free`s *did* go to `mi_free`. A block from libc (e.g. `strdup` inside
  GlossHook's xdl, freed by `xdl_close`) then faults in mimalloc. `thread_local` in `malloc` also
  recurses under minSdk 28's emulated TLS. `OptifineAllocator.cpp` now registers the item as
  "unavailable" so the launcher still gets a status; `mimalloc` is no longer fetched or linked.
  If interposition is ever retried, it must guard `free`/`realloc`/`malloc_usable_size` with
  `mi_is_in_heap_region(ptr)` and fall back to the system allocator.

## Hook ABI compatibility (`pl::memory::hook`)
- `hook` has **one** exported signature: `(target, detour, original, priority, name)`. The name is
  a parameter rather than a default argument, because a default argument is resolved at the call
  site and emits no separate symbol, so a mod built against a shorter signature would import a
  symbol this library does not export and fail to load.
- The 3- and 4-argument overloads were removed once the client stopped shipping the prebuilt
  `libinbuiltmods.so` that needed them. `LegacyAbiTest` pins the remaining signature at compile
  time, so a future arity change is a build failure rather than a mod that fails at runtime.

## Live resource-pack reload (`GameResourcePackReload`)
- `nativeReloadResourcePacks()` / `pl::runtime::ReloadResourcePacks()` is a **fail-safe
  research seam**, not a working live reload. Reverse-engineering of
  `libminecraftpe.so` (1.26.50.4 / 1.26.60.28) found the pack machinery
  (`ContentManager::reloadSources`, `ResourcePackManager::setStack`/`_doStackOperation`,
  `RepositoryLoading::refreshPacks`/`reloadUserPacks`, `ReloadCommand`,
  `TextureHotReloader`) but **no safe, verifiable in-place refresh**: `reloadSources`
  throws unless its async init task completed (i.e. not during play), the stack
  operations are reached only from world setup/teardown, and game classes export no
  symbols so there is no hook anchor. The export therefore resolves to "no hook",
  returns false, and the launcher falls back to relaunching the instance.
- **Runtime detection, never a version allowlist.** A confirmed refresh (when a
  verified hook lands) marks the running build supported in memory; an unsupported
  build or a failed call is never retried in the same session.
- See `docs/resource-pack-reload.md` for the full finding, the technique
  (strings -> `adrp`/`add` xrefs -> `.eh_frame_hdr` function bounds) and the
  fragility note (a Minecraft update re-verifies from scratch; no list to maintain).

## Mod formats: `.universe` and `.singularity` (the Rust engine)
- The two CaramelClient mod formats are backed by the Rust workspace in `rust/`. A new pure helper
  crate goes in `rust/Cargo.toml`'s `members`; the crates are tested with `cargo test` from `rust/`.
- **`universe-core`** owns everything the formats share: the manifest parsers, the Ed25519
  signature and trusted-key set, the permission model, the ZIP reader (reads `manifest.json`
  straight out of the central directory, before extracting a byte) and the sandboxed extractor
  (zip-slip guarded, staged then renamed), the topological load order and the per-mod fault policy.
- **`singularity-core`** owns world generation: noise, the climate biome registry, deterministic
  structure placement, the greedy mesher, the fluid automaton and the physics integrator. Every
  function is a **pure function of `(seed, coordinates, manifest)`** — no clock, no global RNG.
  That is the format's load-bearing rule: break it and multiplayer desyncs.
- **`Chunk::blocks` is part of the C ABI** (`singularity-jni` copies the flat
  `16 * 16 * height` array into the caller's buffer), so the 16³ paletted sub-chunk storage the
  perf work wants is an ABI break, not an internal refactor: it needs a v2 entry point that returns
  sections, with the flat array kept for the current one.
- **`universe-jni` / `singularity-jni`** are the cdylibs (`libcaramel_universe.so`,
  `libcaramel_singularity.so`). They export JNI entry points **and** a small C ABI
  (`caramel_universe_*` / `caramel_singularity_*`). The C++ runtime reaches the `.universe` loader
  through `pl/engine/UniverseBridge.cpp`, which resolves the **already-loaded** library with
  `dlopen(name, RTLD_NOW | RTLD_NOLOAD)` — never a fresh `dlopen`, so there is one loader instance
  and one owner of the cancellation flag and the BerryAPI pointer. `UniverseBridgeTest` pins the
  fail-closed contract: when the cdylib is not loaded, every operation refuses rather than faulting.
  The `.universe` C ABI covers validate, extract, verify-signature, check-permissions and
  resolve-load-order, so the signature/permission/order rules the format doc promises are enforced
  at runtime, not only in the core crate.
- **The loader itself lives in `universe-jni/src/loader.rs`.** It is the only place a mod's code is
  entered. `ModRuntime::load` applies the plan (`universe-core::runtime::plan`: dependency order,
  cycle refusal, disabled-mod refusal), then `dlopen`s each library with `RTLD_NOW | RTLD_LOCAL` and
  resolves `universe_init`/`universe_tick`/`universe_shutdown`. A library missing any of the three
  is closed and refused — a half-implemented mod is worse than a refused one. Every call into mod
  code is wrapped in `catch_unwind`: a panicking mod is unloaded immediately and counted, and after
  `MAX_FAULTS` it is refused at the next load. One mod's panic never stops another's tick.
- **`catch_unwind` is not a signal handler.** A Rust panic (or a C++ exception unwinding through
  Rust frames) is caught; a `SIGSEGV`/`SIGABRT` from a mod's own C/C++ code kills the process and no
  in-process loader can contain it. The defence against that class is fail-closed *loading* (wrong
  ABI / missing entry point / failed init refused before the mod runs) plus the fault budget. Do not
  describe the loader as containing a crashing native mod; it does not, and `docs/universe-format.md`
  says so explicitly.
- The load lifecycle C ABI is `caramel_universe_load_mods` / `_tick_mods` / `_shutdown_mods` /
  `_live_mods`, wrapped by `pl::engine::UniverseLoadMods` / `UniverseTickMods` /
  `UniverseShutdownMods` / `UniverseLiveMods` in `pl/engine/UniverseBridge.cpp`.
- **`caramel-cli`** packs a directory into a deterministic ZIP, signs it (Ed25519 over the SHA-256),
  verifies, keygens and inspects. `inspect` tries the singularity schema first, then prints raw JSON.
- The mod-author ABI is `include/pl/universe/universe_api.h` and
  `include/pl/singularity/singularity_api.h`. The host table is passed by pointer and checked by
  `size`/`abi_version` first; **append fields, bump the version, never reorder or remove**. Every
  function pointer is nullable (a capability the mod did not declare), so a mod must null-check.
- Cross-compile with `bash rust/build-android.sh` (needs the NDK + an `aarch64-linux-android` Rust
  target). `rust/target` is gitignored.
- `examples/` holds worked packs (`example_universe`, `sky_islands`); a `tests/examples.rs` in
  `singularity-core` parses them through the real code so a stale field fails the build.
- See `docs/universe-format.md` and `docs/singularity-format.md`.

## PackGuard (Rust) — resource-pack budget governor

- `rust/packguard-core` is the pure policy: it inspects a pack **before the engine decodes it**
  (central directory, entry counts, compressed/expanded bytes, zip-slip paths, PNG headers and a
  mipmapped texture estimate) and returns `keep` / `reduce` / `block`. Limits derive from the
  device's RAM and Java heap, never from a version list.
- `rust/packguard-jni` is `libcaramel_packguard.so`: two JNI entry points
  (`PackGuardNative.nativeInspectPath`, `nativeVersion`). Every panic is caught at the boundary and
  returned as `{"error": ...}`; the launcher then uses its Java inspector and keeps the pack rather
  than blocking a launch on the inspector itself.
- The launcher calls `PackGuardRuntime.prepareForLaunch` after bundled packs are written and before
  the game starts, and starts a two-second join watcher during a server join. A server pack is
  active in `world_resource_packs.json`, not the global list, so the enforcer inspects the union of
  both; inspecting only global would miss the heavy pack the feature exists for.
- A blocked pack is removed from the active lists and **its files are kept**; the built-in loading
  UI is never blocked and is written first in every world list, because a world/server pack
  overrides the global list on Bedrock.
- `cargo test -p packguard-core` and the Java `PackGuardPolicyTest` / `PackGuardEnforcerTest` cover
  the rules, the world-list repair and the server-only pack path.

## Preloader core (Rust) — the pure decision layer

- `rust/preloader-core` holds the parts of the preloader that are pure functions: the Minecraft
  version comparison, the per-field `GameHookRuleMerge`, the rule probe gate and the Bedrock offset
  pack reader. It is an `rlib` + `cdylib` with a small C ABI (`preloader_merge_rules_json`,
  `preloader_offsets_entity_seam`, `preloader_offsets_coverage`, `preloader_free_string`) in
  `src/ffi.rs`; panics are caught and reported as `-1`/null, never unwound across the boundary.
- The JNI exports and the in-process detours stay in C++: they must run on the game's render thread
  and are arm64-specific. New *policy* belongs in the crate; new *wiring* belongs in C++.
- `cargo test -p preloader-core` runs the 24 host tests. `cargo run -p preloader-core --bin
  preloader-offsets -- inspect rust/preloader-core/data/offsets_26.60.json` prints the pack's
  coverage; `entity-seam` exits 1 when the four entity-list offsets are absent.
- The vendored 26.60 pack is 13/35 complete: the access chain and ECS seams resolve, but every
  `entity_list` item (0/15) is missing. Do not invent those offsets; the crate reports the gap.
- `RUSTYLOADER_LIBRARY_NAME` (default `rustyloader`) renames the CMake target/output. The old
  `SWEETLOADER_LIBRARY_NAME` spelling is still accepted so an un-updated client links the same
  library. The fetched
  dependencies are guarded by their imported targets, so the second copy reuses the first.
