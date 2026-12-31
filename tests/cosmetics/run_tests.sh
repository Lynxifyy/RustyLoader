#!/usr/bin/env bash
# Host test runner for the native cosmetics modules.
#
# The geometry parser, animation solver and socket protocol are pure C++ with no Android types, so
# they are verified on the build host rather than the device. This is the same reason the Java
# preview pipeline is unit-tested: a parse or interpolation defect is caught without an emulator.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
nlohmann="${NLOHMANN_JSON_INCLUDE:-}"

if [[ -z "$nlohmann" ]]; then
  # Fall back to the copy Gradle already fetched, if present.
  nlohmann="$(find "$root/../../../.cxx" -path '*nlohmann_json-src/single_include' -type d 2>/dev/null | head -1 || true)"
fi
if [[ -z "$nlohmann" || ! -f "$nlohmann/nlohmann/json.hpp" ]]; then
  # Fetch the single-header release into a cache next to the checkout, so the run is reproducible
  # whether this tree is the submodule inside the client or a standalone clone in CI. The cache is
  # not written inside the checkout, which a read-only or oddly mounted tree would reject.
  nlohmann="${RUSTYLOADER_HOST_CACHE:-${SWEETLOADER_HOST_CACHE:-$root/../.host-tools}}/nlohmann/include"
  if [[ ! -f "$nlohmann/nlohmann/json.hpp" ]]; then
    mkdir -p "$nlohmann/nlohmann"
    echo "Fetching nlohmann/json single header..." >&2
    if ! curl -fsSL -o "$nlohmann/nlohmann/json.hpp" \
        "https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp"; then
      echo "nlohmann/json not found; set NLOHMANN_JSON_INCLUDE to its include dir" >&2
      exit 1
    fi
  fi
fi
if [[ -z "$nlohmann" || ! -f "$nlohmann/nlohmann/json.hpp" ]]; then
  echo "nlohmann/json not found; set NLOHMANN_JSON_INCLUDE to its include dir" >&2
  exit 1
fi

cxx="${CXX:-g++}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# zlib headers. The package archive reader (the .universe / .singularity extractor) inflates a
# package's manifest straight out of the ZIP central directory with zlib's raw inflate, so its host
# test needs the header and the library.
#
# The NDK sysroot's include dir must NOT go on the include path: it carries its own libc headers,
# and pulling those in ahead of the host's breaks every other header (os_defines.h and friends
# fail on undefined glibc feature macros). So the zlib headers are copied into a private include
# dir of their own, which adds zlib.h without shadowing anything else.
zlib_include=""
zlib_source=""
zlib_link=""
for candidate in \
    /usr/include \
    "${ZLIB_INCLUDE:-}" \
    "$(find /opt/android-sdk/ndk /workspace/android-sdk/ndk -type d \
        -path '*sysroot/usr/include' -print -quit 2>/dev/null)" \
    "$root/../libHttpClient/External/zlib"; do
  if [[ -n "$candidate" && -f "$candidate/zlib.h" ]]; then
    zlib_source="$candidate"
    if [[ "$candidate" == "/usr/include" ]]; then
      zlib_include="$candidate"
    else
      zlib_include="$work/zlib-include"
      mkdir -p "$zlib_include"
      cp "$candidate/zlib.h" "$zlib_include/"
      [[ -f "$candidate/zconf.h" ]] && cp "$candidate/zconf.h" "$zlib_include/"
    fi
    break
  fi
done

# Resolve the library to link. A distro often ships only the versioned soname (libz.so.1) with no
# libz.so for `-lz`, so link the versioned file directly when that is all there is; the bundled
# libHttpClient copy is source-only, so compile it in.
if [[ "$zlib_source" == *libHttpClient* ]]; then
  zlib_link="$zlib_source/zlib.c"
else
  zlib_link="-lz"
  for lib in /usr/lib/*/libz.so /usr/lib/*/libz.a /usr/lib/*/libz.so.*; do
    if [[ -e "$lib" ]]; then
      zlib_link="$lib"
      break
    fi
  done
fi

# fmt headers for the one test that links a non-header source which includes Logger.hpp. The Gradle
# build fetches fmt (and nlohmann) through CMake FetchContent into .cxx; the host tests do not run
# CMake, so the include dir is located in that cache and, when it is absent, the pinned single-header
# release is fetched into a gitignored cache. The test compiles it header-only, so no library is
# needed. Only VtableResolveTest uses it, but a missing fmt is reported rather than skipped: a
# silently skipped resolver test is how the walk-base bug survived.
fmt_include=""
if [[ -n "${FMT_INCLUDE:-}" && -f "$FMT_INCLUDE/fmt/format.h" ]]; then
  fmt_include="$FMT_INCLUDE"
fi
if [[ -z "$fmt_include" ]]; then
  fmt_include="$(find "$root/../../../.cxx" -path '*fmt-src/include' -type d 2>/dev/null | head -1 || true)"
fi
if [[ -z "$fmt_include" || ! -f "$fmt_include/fmt/format.h" ]]; then
  # 11.2.0, the commit CMakeLists.txt pins. Cached beside the checkout for the same reason as
  # nlohmann/json above.
  fmt_include="${RUSTYLOADER_HOST_CACHE:-${SWEETLOADER_HOST_CACHE:-$root/../.host-tools}}/fmt/include"
  if [[ ! -f "$fmt_include/fmt/format.h" ]]; then
    mkdir -p "$fmt_include"
    echo "Fetching fmt headers..." >&2
    if ! curl -fsSL -o "$work/fmt.tar.gz" \
        "https://github.com/fmtlib/fmt/archive/40626af88bd7df9a5fb80be7b25ac85b122d6c21.tar.gz" ||
       ! tar xzf "$work/fmt.tar.gz" -C "$work"; then
      echo "fmt headers not found; set FMT_INCLUDE to their include dir" >&2
      exit 1
    fi
    cp -r "$work"/fmt-*/include/fmt "$fmt_include/"
  fi
fi
if [[ -z "$fmt_include" || ! -f "$fmt_include/fmt/format.h" ]]; then
  echo "fmt headers not found; set FMT_INCLUDE to their include dir" >&2
  exit 1
fi

compile_run() {
  local name="$1"; shift
  echo "== $name =="
  "$cxx" -std=c++20 -O1 -g \
    -I"$root/include" -I"$root/src" -I"$nlohmann" ${zlib_include:+-I"$zlib_include"} \
    "$@" -o "$work/$name"
  "$work/$name"
}

compile_run BedrockModelParserTest \
  "$root/src/pl/cosmetics/geometry/BedrockModelParser.cpp" \
  "$here/BedrockModelParserTest.cpp"

compile_run NativeModelMatrixTest \
  "$root/src/pl/cosmetics/NativeModelMatrix.cpp" \
  "$here/NativeModelMatrixTest.cpp"

# The bone locator is the first rung of the cosmetics offset ladder: before any field is guessed it
# must find live bone objects and read their names. The negative cases matter most — a false positive
# sends every later offset down the wrong object.
compile_run BoneProbeTest \
  "$root/src/pl/cosmetics/BoneProbe.cpp" \
  "$here/BoneProbeTest.cpp"

compile_run AnimationSolverTest \
  "$root/src/pl/cosmetics/animation/AnimationSolver.cpp" \
  "$here/AnimationSolverTest.cpp"

compile_run CosmeticSocketProtocolTest \
  "$root/src/pl/cosmetics/network/CosmeticSocketProtocol.cpp" \
  "$here/CosmeticSocketProtocolTest.cpp"

compile_run NativeCosmeticDataTest \
  "$root/src/pl/cosmetics/NativeCosmeticData.cpp" \
  "$root/src/pl/cosmetics/NativeModelMatrix.cpp" \
  "$root/src/pl/cosmetics/geometry/BedrockModelParser.cpp" \
  "$here/NativeCosmeticDataTest.cpp"

compile_run VersionCompareTest \
  "$here/VersionCompareTest.cpp"

# The in-game Mod Menu's font registration. The launcher pushes the faces from the game activity,
# before any frame has created the ImGui context, so a registration that touches ImGui there
# dereferences a null context and takes the game process down (BETA7: fault 0x38 inside
# librustyloader.so, about a second after the graphics context was gained). Compiled by hand because
# it links the vendored ImGui core rather than a single pure source file, and it is given a real face
# because the atlas only reads the bytes when it builds.
echo "== MenuThemeTest =="
"$cxx" -std=c++20 -O1 -g -w -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS \
  -I"$root/third_party/imgui" -I"$root/include" -I"$root/src" \
  "$root/third_party/imgui/imgui.cpp" \
  "$root/third_party/imgui/imgui_draw.cpp" \
  "$root/third_party/imgui/imgui_tables.cpp" \
  "$root/third_party/imgui/imgui_widgets.cpp" \
  "$root/src/pl/menu/MenuTheme.cpp" \
  "$here/MenuThemeTest.cpp" \
  -o "$work/MenuThemeTest"
# The fixture keeps the suite self-contained. The test used to read the client's
# app/src/main/res/font/inter.ttf, which only exists when this tree is the submodule inside the
# app; a standalone checkout (CI) has no parent app, so that path is absent and the test failed.
# Any valid face works, so prefer the committed fixture and keep the old path only as a fallback.
font="$here/fixtures/bebasneue.ttf"
if [[ ! -f "$font" ]]; then
  font="$root/../../../../src/main/res/font/inter.ttf"
fi
if [[ ! -f "$font" ]]; then
  echo "MenuThemeTest: no font fixture at $here/fixtures/bebasneue.ttf" >&2
  exit 1
fi
"$work/MenuThemeTest" "$font"

# The in-game Mod Menu's filter rule: pure, and the one part of the Mods tab whose failure a
# screenshot would not show (a module silently missing looks the same as one never registered).
compile_run MenuFilterTest \
  "$root/src/pl/menu/MenuFilter.cpp" \
  "$here/MenuFilterTest.cpp"

# The menu's layout and input rules, driven through real ImGui frames with a null backend. Hit
# testing, drag-to-scroll and the slider's mapping are the parts of the menu a screenshot cannot
# verify and a device is not needed to check: an ImGui frame builds its draw lists in memory.
# `--dump` also writes the Mods tab as an image, so the layout can be looked at off-device.
echo "== MenuLayoutTest =="
"$cxx" -std=c++20 -O1 -g -w -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS \
  -I"$root/third_party/imgui" -I"$root/include" -I"$root/src" \
  "$root/third_party/imgui/imgui.cpp" \
  "$root/third_party/imgui/imgui_draw.cpp" \
  "$root/third_party/imgui/imgui_tables.cpp" \
  "$root/third_party/imgui/imgui_widgets.cpp" \
  "$root/src/pl/menu/MenuTheme.cpp" \
  "$root/src/pl/menu/MenuWidgets.cpp" \
  "$root/src/pl/menu/MenuRender.cpp" \
  "$root/src/pl/menu/MenuFilter.cpp" \
  "$root/src/pl/menu/MenuMerge.cpp" \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/ReplayUiModel.cpp" \
  "$here/MenuPreviewStub.cpp" \
  "$here/MenuReplayStub.cpp" \
  "$here/MenuLayoutTest.cpp" \
  -o "$work/MenuLayoutTest"
"$work/MenuLayoutTest"
if [[ -n "${MENU_LAYOUT_DUMP:-}" ]]; then
  "$work/MenuLayoutTest" --dump "$MENU_LAYOUT_DUMP"
fi
if [[ -n "${MENU_SETTINGS_DUMP:-}" ]]; then
  "$work/MenuLayoutTest" --dump-settings "$MENU_SETTINGS_DUMP"
fi

# The replay cinematic camera path is pure spline math and needs no device, so it is checked on the
# host like the rest of the replay codec.
compile_run CameraPathTest \
  "$root/src/pl/replay/CameraPath.cpp" \
  "$here/CameraPathTest.cpp"

# The `.universe` Rust-loader bridge: it resolves the loader's C ABI with RTLD_NOLOAD and must
# report "unavailable" (and refuse every call) when the cdylib is not loaded, which is the host's
# case. This is the fail-closed contract, so it is pinned here.
#
# The two `.universe` host tests are compiled directly rather than through compile_run: their
# translation units include Logger.hpp (via the host table), which pulls in <android/log.h> and fmt,
# so the host shims and the fmt include dir must come first (the same reason VtableResolveTest is
# compiled by hand). Both link the host table and its facility stubs.
echo "== UniverseBridgeTest =="
"$cxx" -std=c++20 -O1 -g -DFMT_HEADER_ONLY \
  -I"$here/../host-shims" -I"$here" -I"$root/include" -I"$root/src" -I"$fmt_include" \
  "$root/src/pl/engine/UniverseBridge.cpp" \
  "$root/src/pl/engine/UniverseHostTable.cpp" \
  "$here/UniverseHostTestStubs.cpp" \
  "$here/UniverseBridgeTest.cpp" \
  -o "$work/UniverseBridgeTest"
"$work/UniverseBridgeTest"

# The `.universe` host table: the ABI layout and the per-call fail-closed behaviour a mod depends on.
# The engine facilities (signature resolution, memory access, the local player) are stubbed, so the
# test proves the table wires each capability to its facility and answers "no" rather than faulting
# when the engine is absent — the half that matters before the table ever reaches a real mod.
echo "== UniverseHostTableTest =="
"$cxx" -std=c++20 -O1 -g -DFMT_HEADER_ONLY \
  -I"$here/../host-shims" -I"$here" -I"$root/include" -I"$root/src" -I"$fmt_include" \
  "$root/src/pl/engine/UniverseHostTable.cpp" \
  "$here/UniverseHostTestStubs.cpp" \
  "$here/UniverseHostTableTest.cpp" \
  -o "$work/UniverseHostTableTest"
"$work/UniverseHostTableTest"

# The RTTI vtable-slot resolver: given a type name and a string, find the vtable slot whose function
# references that string. It is what the player-render seam uses to self-locate without a byte
# signature, so the fixture pins the walk base -- the vtable (`_ZTV`), not the typeinfo (`_ZTI`).
#
# This one is compiled directly rather than through compile_run: Vtable.cpp includes the Android-only
# pl/Gloss.h (a hard `#error` off-device) and Logger.hpp includes <android/log.h>, so the shims in
# tests/host-shims must come before -Isrc and -Iinclude. compile_run fixes those first, and the
# quoted `pl/Gloss.h` would resolve to the real header. The shim path is therefore placed ahead of
# them here.
echo "== VtableResolveTest =="
"$cxx" -std=c++20 -O1 -g -DFMT_HEADER_ONLY \
  -I"$here/../host-shims" -I"$root/include" -I"$root/src" -I"$fmt_include" \
  "$root/src/pl/memory/Vtable.cpp" \
  "$here/VtableResolveTest.cpp" \
  -o "$work/VtableResolveTest"
"$work/VtableResolveTest"

# Hook installation must be atomic: two mods hooking the same function as they load must not both
# patch the prologue. This compiles the real Hook.cpp against a fake GlossHook that counts installs
# and races eight threads onto one scratch target; exactly one backend install may happen per round.
# Hand-compiled for the same reason as VtableResolveTest: Hook.cpp includes the Android-only Gloss.h
# and Logger.hpp includes <android/log.h>, so tests/host-shims must precede -Isrc/-Iinclude.
echo "== HookConcurrencyTest =="
"$cxx" -std=c++20 -O1 -g -DFMT_HEADER_ONLY \
  -I"$here/../host-shims" -I"$root/include" -I"$root/src" -I"$fmt_include" \
  "$root/src/pl/memory/Hook.cpp" \
  "$root/src/pl/memory/HookTarget.cpp" \
  "$here/HookConcurrencyTest.cpp" \
  -ldl -pthread -o "$work/HookConcurrencyTest"
"$work/HookConcurrencyTest"

# The input bridge's callback snapshot is a pure header, so it needs no source file of its own.
compile_run CallbackSnapshotTest \
  "$here/CallbackSnapshotTest.cpp"

compile_run OnceReportTest \
  "$here/OnceReportTest.cpp"

compile_run GpuFamilyTest \
  "$here/GpuFamilyTest.cpp"

# The image-override stores are a pure header too.
compile_run ImageOverrideRegistryTest \
  "$here/ImageOverrideRegistryTest.cpp"

# The engine allocator is a pure header as well.
compile_run EngineAllocatorTest \
  "$here/EngineAllocatorTest.cpp"

# The signature pattern parser and anchor selection are pure: it decides which bytes a scan searches
# for, so it is exercised here with wildcards at either end, a fully wild pattern and malformed input.
compile_run SignaturePatternTest \
  "$here/SignaturePatternTest.cpp"

# The maps-line parser and basename match are pure too.
compile_run ModulePathMatchTest \
  "$here/ModulePathMatchTest.cpp" \
  "$root/src/pl/memory/ModulePathMatch.cpp"

# The ELF build-id reader is pure as well.
compile_run ElfBuildIdTest \
  "$here/ElfBuildIdTest.cpp" \
  "$root/src/pl/memory/ElfBuildId.cpp"

# The on-disk scan cache is a pure serialiser: it stores offsets from the load
# base, keyed by the ELF build id, so a repeat launch skips the scan and a game update cannot read
# the previous build's offsets.
compile_run SignatureScanCacheTest \
  "$root/src/pl/memory/SignatureScanCache.cpp" \
  "$here/SignatureScanCacheTest.cpp"

# The native-mod manifest validation is a pure header: it decides whether a manifest is
# well formed and names the field that failed, so an author has something to fix.
compile_run ModManifestValidationTest \
  -I"$root/src" \
  "$here/ModManifestValidationTest.cpp"

# The dependency-ordered load rule is a pure header too: determinism and cycle detection
# decide which mod's hook runs first and which is torn down first.
compile_run ModLoadOrderTest \
  -I"$root/src" \
  "$here/ModLoadOrderTest.cpp"

# The exported C ABI is compile-time-pinned, so a rename fails the build.
compile_run LegacyAbiTest \
  "$here/LegacyAbiTest.cpp"

compile_run Utf8Test \
  "$here/Utf8Test.cpp"

compile_run HookInstallGateTest \
  "$here/HookInstallGateTest.cpp"
compile_run HandleCacheEvictionTest \
  "$here/HandleCacheEvictionTest.cpp"
compile_run CapturedImageSlotTest \
  "$here/CapturedImageSlotTest.cpp"

compile_run JniAttachTest \
  "$here/JniAttachTest.cpp"

# The JNI catalog builders create one string per field/preset; without DeleteLocalRef a large
# catalog exhausts the 512-entry local reference table and ART aborts. This compiles the real
# BerryApiJni.cpp against a counting stub jni.h and asserts the live count stays at the returned
# array for any size. -ffunction-sections + --gc-sections drop the file's other JNI entries, so the
# test does not have to stub the whole BerryAPI surface.
echo "== BerryApiJniLocalRefTest =="
"$cxx" -std=c++20 -O1 -g -ffunction-sections -fdata-sections \
  -I"$here/jni-stub" -I"$root/include" -I"$root/src" \
  "$root/src/pl/runtime/BerryApiJni.cpp" "$here/BerryApiJniLocalRefTest.cpp" \
  -Wl,--gc-sections -o "$work/BerryApiJniLocalRefTest"
"$work/BerryApiJniLocalRefTest"

compile_run SnapshotChannelTest \
  "$here/SnapshotChannelTest.cpp" -pthread

compile_run GameHookRuleMergeTest \
  "$here/GameHookRuleMergeTest.cpp"

# The rules-file parse cache: the readers that used to reopen and reparse the JSON on every call.
compile_run RulesFileCacheTest \
  -I"$root/src" \
  "$here/RulesFileCacheTest.cpp"

compile_run RuleProbeTest \
  "$here/RuleProbeTest.cpp"

compile_run FramePacingTest \
  "$here/FramePacingTest.cpp"

# The rule that decides when the present hook runs a Mod Menu frame. Pure header. Regression for the
# deadlock where the menu could never go live because the hook only ran it once it was open or live.
compile_run MenuFrameGateTest \
  "$here/MenuFrameGateTest.cpp"

# The Mod Menu's appearance settings: the saved form, the clamps and the light-or-dark text rule.
# MenuTheme.cpp needs ImGui's core (a style, an ImColor), which is plain C++ and builds on the host.
compile_run MenuAppearanceTest \
  -I"$root/third_party/imgui" \
  "$here/MenuAppearanceTest.cpp" \
  "$root/src/pl/menu/MenuTheme.cpp" \
  "$root/third_party/imgui/imgui.cpp" \
  "$root/third_party/imgui/imgui_draw.cpp" \
  "$root/third_party/imgui/imgui_tables.cpp" \
  "$root/third_party/imgui/imgui_widgets.cpp"

# The frame-boundary clock that replaced the "gap beyond one second" rule, which froze the render tick
# during play and starved cape/pet physics. Pure header.
compile_run FrameTickClockTest \
  "$here/FrameTickClockTest.cpp"

# The atomic-published blob the cosmetic frame and geometry use to cross from the launcher thread to
# the render thread without a data race (its TSAN run is registered below).
compile_run PublishedBlobTest \
  "$here/PublishedBlobTest.cpp"

# The pure rule that decides whether a local-player snapshot is still live (teardown-aware).
compile_run SnapshotFreshnessTest \
  "$here/SnapshotFreshnessTest.cpp"

# The pure rule that finds the camera view/projection pair in a float buffer.
compile_run CameraBlockScanTest \
  "$here/CameraBlockScanTest.cpp"

# The atomic cache write: a truncated cache is worse than a missing one, because the previous good
# cache is destroyed and the next launch pays a full scan. Pure header.
compile_run AtomicFileWriteTest \
  "$here/AtomicFileWriteTest.cpp"

# The device rules that decide core pinning and the refresh-rate target, with the frequency tables of
# real tri-cluster and bi-cluster SoCs. The old 0.9-ratio rule under-counts a tri-cluster's big cluster
# and silently skipped pinning; the gap rule is pinned against nine tables.
compile_run OptifineDeviceRulesTest \
  "$root/src/pl/runtime/optifine/OptifineDeviceRules.cpp" \
  "$here/OptifineDeviceRulesTest.cpp"

compile_run ProcessMemoryTest \
  -I"$root/src" \
  "$root/src/pl/runtime/ProcessMemory.cpp" \
  "$here/ProcessMemoryTest.cpp"

compile_run PrologueVerifyTest \
  "$here/PrologueVerifyTest.cpp"

compile_run OptifineConfigBoundsTest \
  -I"$root/src" \
  "$root/src/pl/runtime/OptifineConfig.cpp" \
  "$here/OptifineConfigBoundsTest.cpp"

# The dynamic-render-distance hysteresis rule. The governor is a header + one
# translation unit with no Android dependency, so the step, dwell and change-count rules are
# exercised on the host.
compile_run RenderDistanceGovernorTest \
  "$root/src/pl/runtime/optifine/OptifineGovernor.cpp" \
  "$here/RenderDistanceGovernorTest.cpp"

# The adaptive render budget's pure rule: the same sequences as the Rust reference in
# `preloader-core/src/budget.rs`, so the in-process mirror cannot drift from the tested policy.
compile_run AdaptiveRenderBudgetTest \
  "$here/AdaptiveRenderBudgetTest.cpp"

compile_run SkinSeamObservationTest \
  "$here/SkinSeamObservationTest.cpp"

# The BerryAPI world-seam provider is a pure header, so it needs no source file of its own.
compile_run BerrySeamProviderTest \
  "$here/BerrySeamProviderTest.cpp"

# The entity-list walker is a pure header too: the container read, the bounds checks and the
# fail-closed rules are exercised on the host, so a hand-recovered offset is verified before it is
# ever used on the game thread.
compile_run EntityListWalkTest \
  "$here/EntityListWalkTest.cpp"

# The BerryAPI replay ABI mirror is a pure header too: the mirror check and the usable-call rule
# are host-tested without a device.
compile_run BerryReplayMirrorTest \
  "$here/BerryReplayMirrorTest.cpp"

# The BerryAPI governor ABI mirror, same shape.
compile_run BerryGovernorMirrorTest \
  "$here/BerryGovernorMirrorTest.cpp"

# The BerryAPI cosmetic ABI mirror, same shape.
compile_run BerryCosmeticMirrorTest \
  "$here/BerryCosmeticMirrorTest.cpp"

compile_run ModuleMapTest \
  "$root/src/pl/runtime/ModuleMap.cpp" \
  "$here/ModuleMapTest.cpp"

# The per-mod fault-isolation rule. Pure header, no source file of its own.
compile_run ModFaultPolicyTest \
  -I"$root/src" \
  "$here/ModFaultPolicyTest.cpp"

# The debug-only hook time budget. Pure header.
compile_run HookTimingTest \
  "$here/HookTimingTest.cpp"

# Per-feature hook availability, rendered as one JSON report.
compile_run FeatureAvailabilityTest \
  -I"$root/src" \
  "$root/src/pl/runtime/FeatureAvailability.cpp" \
  "$here/FeatureAvailabilityTest.cpp"

# The hook self-test report. Pure header; the runner itself needs a live backend.
compile_run HookSelfTestTest \
  "$here/HookSelfTestTest.cpp"

# Fuzz-shaped invariants for the two parsers that read untrusted data (item 458): the signature
# parser and the Bedrock geometry parser. Deterministic and seeded, so a failure reproduces from the
# seed alone. The .universe manifest reader joins them with its own host test.
compile_run FuzzParseTest \
  -I"$root/src" \
  "$root/src/pl/cosmetics/geometry/BedrockModelParser.cpp" \
  "$here/FuzzParseTest.cpp" "$zlib_link"

# The seqlock's memory model, under ThreadSanitizer. The plain run above proves the payload is never
# torn; this run proves the reader and the writer never touch the buffer without an ordering edge,
# which is the half a torn-read check cannot see and the half that bites on ARM64. TSAN needs ASLR
# disabled on this kernel, so it runs through `setarch -R` and is skipped (with a notice) where the
# sanitizer or `setarch` is unavailable, so the suite still passes on a plain host.
tsan_available=""
if "$cxx" -std=c++20 -fsanitize=thread -x c++ - -o "$work/tsan-probe" >/dev/null 2>&1 <<<'int main(){return 0;}'; then
  if command -v setarch >/dev/null 2>&1 &&
     setarch "$(uname -m)" -R "$work/tsan-probe" >/dev/null 2>&1; then
    tsan_available=1
  fi
fi
if [[ -n "$tsan_available" ]]; then
  echo "== SnapshotChannelTsanTest =="
  # -Wno-tsan: the fences are a no-op under the sanitizer's own model, so the "not supported with
  # -fsanitize=thread" warning is expected and would otherwise hide a real warning in the log.
  "$cxx" -std=c++20 -O1 -g -fsanitize=thread -Wno-tsan \
    -I"$root/include" -I"$root/src" \
    "$here/SnapshotChannelTsanTest.cpp" -o "$work/SnapshotChannelTsanTest"
  setarch "$(uname -m)" -R "$work/SnapshotChannelTsanTest"
else
  echo "== SnapshotChannelTsanTest == (skipped: ThreadSanitizer/setarch unavailable)"
fi

# The local-player seqlock, extracted from GameLocalPlayer.cpp into one shared class so the ordering
# rules are pinned once. The plain run proves the transform is never torn and that a read landing in
# a write window retries rather than reporting "no player"; the TSAN run proves the reader and the
# writer share no unsynchronised access, which is the half the old plain-float fields failed.
compile_run PlayerSnapshotTest \
  "$here/PlayerSnapshotTest.cpp"

# The tri-state read: NotPublished vs Ok vs Contended.
compile_run PlayerSnapshotResultTest \
  "$here/PlayerSnapshotResultTest.cpp"

if [[ -n "$tsan_available" ]]; then
  echo "== PlayerSnapshotTsanTest =="
  "$cxx" -std=c++20 -O1 -g -fsanitize=thread -Wno-tsan \
    -I"$root/include" -I"$root/src" \
    "$here/PlayerSnapshotTsanTest.cpp" -o "$work/PlayerSnapshotTsanTest"
  setarch "$(uname -m)" -R "$work/PlayerSnapshotTsanTest"
else
  echo "== PlayerSnapshotTsanTest == (skipped: ThreadSanitizer/setarch unavailable)"
fi

if [[ -n "$tsan_available" ]]; then
  echo "== PublishedBlobTsanTest =="
  # The publish/snapshot race the cosmetic frame used to have: one publisher, four readers.
  "$cxx" -std=c++20 -O1 -g -fsanitize=thread -Wno-tsan \
    -I"$root/include" -I"$root/src" \
    "$here/PublishedBlobTsanTest.cpp" -o "$work/PublishedBlobTsanTest"
  setarch "$(uname -m)" -R "$work/PublishedBlobTsanTest"
else
  echo "== PublishedBlobTsanTest == (skipped: ThreadSanitizer/setarch unavailable)"
fi

# The present-frame effect math (frame generation + motion blur) is pure arithmetic in a header, so
# it is pinned here off-device. These two functions are the whole honest content of the two modules:
# the blend weight and the interpolation factor, both clamped to [0, 1].
compile_run PresentFrameMathTest \
  "$here/PresentFrameMathTest.cpp"

# The per-frame render-call rule that feeds `callsThisFrame`. A regression here silently pins the
# count at 1 with the present hook live, which hides whether non-local players are rendered.
compile_run FrameCallCounterTest \
  "$here/FrameCallCounterTest.cpp"

# The .crpl2 writer: framing, per-segment CRC and the footer, parsed back by an independent reader.
compile_run Crpl2ArchiveTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$here/Crpl2ArchiveTest.cpp"

# The recorder wiring: a started recording writes both the .crpl and the classified .crpl2, and drops
# the packets the lifecycle table ignores.
compile_run RecorderCrpl2Test \
  "$root/src/pl/replay/ReplayRecorder.cpp" \
  "$root/src/pl/replay/ReplayArchive.cpp" \
  "$root/src/pl/replay/ReplayPacketTable.cpp" \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$here/RecorderCrpl2Test.cpp"

# World records: the block-change and environment codecs match the launcher's byte layout.
compile_run Crpl2WorldRecordsTest \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$here/Crpl2WorldRecordsTest.cpp"

# World playback: block deltas accumulate, the environment is the latest sample, malformed fails.
compile_run Crpl2WorldPlaybackTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$here/Crpl2WorldPlaybackTest.cpp"

# The recorder writes block/environment segments to the .crpl2 sibling.
compile_run RecorderCrpl2WorldTest \
  "$root/src/pl/replay/ReplayRecorder.cpp" \
  "$root/src/pl/replay/ReplayArchive.cpp" \
  "$root/src/pl/replay/ReplayPacketTable.cpp" \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$here/RecorderCrpl2WorldTest.cpp"

# Bookmarks: the /replay bookmark command, the record codec, and the record->read loop.
compile_run ReplayBookmarkTest \
  "$root/src/pl/replay/ReplayRecorder.cpp" \
  "$root/src/pl/replay/ReplayArchive.cpp" \
  "$root/src/pl/replay/ReplayPacketTable.cpp" \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/ReplayCommand.cpp" \
  "$here/ReplayBookmarkTest.cpp"

# The world applier: blocks in order, a repeated write skipped, a failed one retried, env once.
compile_run WorldApplierTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/WorldApplier.cpp" \
  "$here/WorldApplierTest.cpp"

# The offsets pack: the extractor's hand-off, refused unless a class and three slots are present.
compile_run WorldOffsetsTest \
  "$root/src/pl/replay/WorldOffsets.cpp" \
  "$here/WorldOffsetsTest.cpp"

# The world seam: all-or-nothing resolution from a pack.
compile_run WorldSeamTest \
  "$root/src/pl/replay/WorldOffsets.cpp" \
  "$root/src/pl/replay/WorldSeam.cpp" \
  "$here/WorldSeamTest.cpp"

# The seam-backed sink: dispatches through real callbacks, refuses until verified.
compile_run SeamWorldSinkTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/WorldApplier.cpp" \
  "$root/src/pl/replay/WorldOffsets.cpp" \
  "$root/src/pl/replay/WorldSeam.cpp" \
  "$root/src/pl/replay/SeamWorldSink.cpp" \
  "$here/SeamWorldSinkTest.cpp"

# The Replay tab's model: load, inspect, seek clamp, transport, labels.
compile_run ReplayUiModelTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/ReplayUiModel.cpp" \
  "$here/ReplayUiModelTest.cpp"

# The player wiring: packets to the dispatcher, the world to the sink.
compile_run ReplayPlaybackControllerTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$root/src/pl/replay/WorldApplier.cpp" \
  "$root/src/pl/replay/Crpl2Player.cpp" \
  "$root/src/pl/replay/ReplayPlaybackController.cpp" \
  "$here/ReplayPlaybackControllerTest.cpp"

# The .crpl2 reader: a valid file, a cut-off file keeps its prefix, a corrupt segment stops the walk.
compile_run Crpl2ReaderTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$here/Crpl2ReaderTest.cpp"

# The playback model: handshake first, the latest snapshot at or before the tick, then the ordered
# events up to it; a future packet is not dispatched.
compile_run Crpl2PlaybackTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$here/Crpl2PlaybackTest.cpp"

# The player: seek(T) dispatches the handshake, the latest snapshot and the events up to T, in order;
# a refused packet stops the walk and reports why.
compile_run Crpl2PlayerTest \
  "$root/src/pl/replay/Crpl2Archive.cpp" \
  "$root/src/pl/replay/Crpl2Reader.cpp" \
  "$root/src/pl/replay/Crpl2Playback.cpp" \
  "$root/src/pl/replay/Crpl2Player.cpp" \
  "$root/src/pl/replay/Crpl2WorldRecords.cpp" \
  "$here/Crpl2PlayerTest.cpp"

# The handler registry: refuse until the capture detour has seen a handler, forget it on clear.
compile_run PacketHandlerRegistryTest \
  "$root/src/pl/replay/PacketHandlerRegistry.cpp" \
  "$here/PacketHandlerRegistryTest.cpp"

echo "all cosmetics host tests passed"
