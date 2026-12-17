#include "pl/runtime/GameHooks.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "pl/Logger.hpp"
#include "pl/cosmetics/NativeRenderHook.hpp"
#include "pl/memory/Hook.hpp"
#include "pl/memory/Signature.hpp"
#include "pl/memory/Vtable.hpp"
#include "pl/runtime/FeatureAvailability.hpp"
#include "pl/runtime/GameHookRules.h"
#include "pl/runtime/GameCosmetics.h"
#include "pl/runtime/GameLocalPlayer.h"
#include "pl/replay/ReplayRuntime.hpp"
#include "pl/runtime/SwapFrameBoundary.h"
#include "pl/runtime/GamePlayerRender.h"
#include "pl/runtime/HookInstallGate.hpp"
#include "pl/runtime/HookSelfTest.hpp"

namespace pl::runtime {
namespace {

std::atomic_bool g_isPauseMenuOpen{false};
std::atomic_bool g_isHudScreenOpen{false};
std::atomic_bool g_isShowingMenu{false};
std::atomic_bool g_forceGlobalModMenu{false};
// The install body used to be a std::call_once. It now runs under a mutex with an explicit
// "completed" flag: the body can return early while the background signature scan is still running,
// and a consumed call_once would have made that early return permanent.
std::mutex g_installMutex;
bool g_installDone = false;
std::atomic_bool g_installAttempted{false};

// Hook sites resolved on a worker thread. The signature scan walks the executable regions of
// libminecraftpe.so (hundreds of megabytes) and the RTTI/vtable lookups walk type tables; doing that
// inside the frame tick hitched the first rendered frame for seconds. The scan is read-only, so it
// is safe off the game thread; only the code patch stays on the tick.
struct ResolvedHookSites {
  bool ready = false;
  uintptr_t pauseDtor = 0;
  uintptr_t pauseOpen = 0;
  uintptr_t hudDtor = 0;
  uintptr_t hudOpen = 0;
  uintptr_t isShowingMenu = 0;
  std::size_t playerRenderVtableIndex = 0;
};
std::mutex g_resolveMutex;
ResolvedHookSites g_resolvedSites;
std::atomic_bool g_resolveStarted{false};
std::once_flag g_armOnce;

// The deferred-install gate. Armed at rustyloader init; ticked from the game's frame pump. Guarded by
// an atomic flag so the common per-frame path is a single load and returns.
HookInstallGate g_installGate;
std::atomic_bool g_installArmed{false};
std::atomic_bool g_installResolved{false};
std::atomic_int g_installGiveUps{0};
// The overlay-hook batch's outcome, recorded for the per-feature availability report.
// "Attempted" and "installed" are different facts: the batch installs atomically, so a partial
// failure rolls back and the overlay feature is simply unavailable.
std::atomic_bool g_overlayHooksInstalled{false};

long long MonotonicMs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<long long>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

void (*orig_PauseMenuDtor)(void *) = nullptr;
void hook_PauseMenuDtor(void *_this) {
  g_isPauseMenuOpen.store(false, std::memory_order_relaxed);
  if (orig_PauseMenuDtor) {
    orig_PauseMenuDtor(_this);
  }
}

void (*orig_PauseMenuOpen)(void *) = nullptr;
void hook_PauseMenuOpen(void *_this) {
  g_isPauseMenuOpen.store(true, std::memory_order_relaxed);
  g_isShowingMenu.store(true, std::memory_order_relaxed);
  if (orig_PauseMenuOpen) {
    orig_PauseMenuOpen(_this);
  }
}

void (*orig_HudScreenDtor)(void *) = nullptr;
void hook_HudScreenDtor(void *_this) {
  g_isHudScreenOpen.store(false, std::memory_order_relaxed);
  g_isPauseMenuOpen.store(false, std::memory_order_relaxed);
  g_isShowingMenu.store(false, std::memory_order_relaxed);
  if (orig_HudScreenDtor) {
    orig_HudScreenDtor(_this);
  }
}

void (*orig_HudScreenOpen)(void *) = nullptr;
void hook_HudScreenOpen(void *_this) {
  g_isHudScreenOpen.store(true, std::memory_order_relaxed);
  g_isPauseMenuOpen.store(false, std::memory_order_relaxed);
  g_isShowingMenu.store(false, std::memory_order_relaxed);
  if (orig_HudScreenOpen) {
    orig_HudScreenOpen(_this);
  }
}

bool (*orig_isShowingMenu)(void *) = nullptr;
bool hook_isShowingMenu(void *_this) {
  bool res = false;
  if (orig_isShowingMenu) {
    res = orig_isShowingMenu(_this);
  }
  g_isShowingMenu.store(res, std::memory_order_relaxed);
  return res;
}

uintptr_t ResolveResult(
    const std::unordered_map<std::string, uintptr_t> &results,
    const std::string &signature) {
  auto it = results.find(signature);
  return it == results.end() ? 0 : it->second;
}

void StartHookSiteResolution();

// Resolves every hook site. Pure reads: no hook is installed here, so it can run on a worker while
// the game thread renders. On success the sites are published under g_resolveMutex and marked ready;
// if the rules have not been delivered yet nothing is published, so a later attempt can retry.
void ResolveHookSitesOnWorker() {
  auto signatures = LoadConfiguredGameHookSignatures();
  if (!signatures) {
    rustyLoaderLogger.info(
        "RustyLoader hook signature scan deferred: the signature rules are not loaded yet");
    g_resolveStarted.store(false, std::memory_order_release);
    return;
  }

  ResolvedHookSites sites;
  sites.playerRenderVtableIndex = signatures->playerRenderVtableIndex.value_or(0);

  std::vector<std::string> requestedSignatures{
      signatures->pauseMenuDtor, signatures->pauseMenuOpen,
      signatures->hudScreenDtor, signatures->hudScreenOpen};
  if (!signatures->isShowingMenu.empty()) {
    requestedSignatures.push_back(signatures->isShowingMenu);
  }
  const auto results = pl::memory::resolveSignatures(
      requestedSignatures, "libminecraftpe.so");

  sites.pauseDtor = ResolveResult(results, signatures->pauseMenuDtor);
  sites.pauseOpen = ResolveResult(results, signatures->pauseMenuOpen);
  sites.hudDtor = ResolveResult(results, signatures->hudScreenDtor);
  sites.hudOpen = ResolveResult(results, signatures->hudScreenOpen);
  if (signatures->isShowingMenuVtableIndex) {
    sites.isShowingMenu = pl::memory::resolveVtableFunction(
        "14ClientInstance", *signatures->isShowingMenuVtableIndex,
        "libminecraftpe.so");
  } else if (!signatures->isShowingMenu.empty()) {
    sites.isShowingMenu = ResolveResult(results, signatures->isShowingMenu);
  }
  sites.ready = true;

  {
    std::lock_guard<std::mutex> lock(g_resolveMutex);
    g_resolvedSites = sites;
  }
  rustyLoaderLogger.info(
      "RustyLoader hook signature scan finished (pause/HUD targets resolved: {}/5)",
      static_cast<int>(sites.pauseDtor != 0) + static_cast<int>(sites.pauseOpen != 0) +
          static_cast<int>(sites.hudDtor != 0) + static_cast<int>(sites.hudOpen != 0) +
          static_cast<int>(sites.isShowingMenu != 0));
}

void StartHookSiteResolution() {
  bool expected = false;
  if (g_resolveStarted.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    std::thread(ResolveHookSitesOnWorker).detach();
  }
}

bool InstallHook(uintptr_t target, pl::memory::FuncPtr detour,
                 pl::memory::FuncPtr *original,
                 const char *name) {
  if (!target) {
    rustyLoaderLogger.warn("RustyLoader hook target is missing: {}", name);
    return false;
  }

  if (pl::memory::hook(reinterpret_cast<pl::memory::FuncPtr>(target), detour,
                       original, pl::memory::HookPriority::Normal, name) != 0) {
    rustyLoaderLogger.warn("Failed to install RustyLoader hook: {}", name);
    return false;
  }
  return true;
}

// One hook in a batch. Kept together with its rollback inputs so an install that
// fails part-way can be fully undone instead of leaving the process half-patched.
struct PendingHook {
  uintptr_t target;
  pl::memory::FuncPtr detour;
  pl::memory::FuncPtr *original;
  const char *name;
};

bool InstallHookBatch(const std::vector<PendingHook> &batch) {
  std::vector<const PendingHook *> installed;
  installed.reserve(batch.size());

  for (const auto &h : batch) {
    if (!InstallHook(h.target, h.detour, h.original, h.name)) {
      rustyLoaderLogger.error(
          "RustyLoader hook install aborted at '{}'; rolling back {} hook(s) already "
          "installed",
          h.name, installed.size());
      for (const auto *done : installed) {
        pl::memory::unhook(reinterpret_cast<pl::memory::FuncPtr>(done->target),
                           done->detour);
      }
      return false;
    }
    installed.push_back(&h);
  }
  return true;
}

} // namespace

/** Defined below; forward-declared so the install can round-trip the sites before hooking them. */
void CacheHookSelfTest(const std::vector<HookSite> &sites, bool fromInstall);

void ConfigureGameHooks(std::string rulesPath, std::string minecraftVersion) {
  ConfigureGameHookRules(std::move(rulesPath), std::move(minecraftVersion));
  g_forceGlobalModMenu.store(false, std::memory_order_relaxed);
}

void InitGameHooks() {
  // The present hook is installed before the rules gate, deliberately. `eglSwapBuffers` is an
  // exported libEGL symbol, so hooking it needs no per-version byte signature; it is what
  // `pl::menu::Frame()` draws from, so an uncovered build (rules stop at 1.26.50.99) still gets a
  // working Mod Menu instead of an install that bails and a launcher that loops
  // `mod_menu_not_live_body`. Every hook that does need a signature stays below the gate and
  // fail-closed; only the menu's frame boundary moves out of it.
  pl::runtime::InstallSwapFrameBoundary();

  // Recording needs no byte signatures - the packet seam resolves through RTTI - so it arms before
  // the rules gate. A build whose signature rules have not arrived still records; only the parts
  // that need a signature wait.
  pl::replay::StartReplayRuntime();

  // Rules gate BEFORE the signature-gated install, deliberately: if the launcher has not delivered
  // the signature rules yet (the library was loaded after the rules call, a stale build, or a
  // different process), install nothing AND do not mark the attempt complete. A later
  // PumpGameHookInstall after delivery then gets a clean attempt instead of permanently skipping
  // cosmetics.
  if (!GameHookRulesConfigured()) {
    rustyLoaderLogger.warn(
        "RustyLoader signature rules were not delivered; deferring hook install (will retry "
        "when they arrive)");
    return;
  }

  std::lock_guard<std::mutex> installLock(g_installMutex);
  if (g_installDone) return;
  // Truthful diagnostics: the install has been *attempted* from here on, even if resolution then
  // bails. It is only "resolved" once a terminal decision has been reached.
  g_installAttempted.store(true, std::memory_order_release);
  g_forceGlobalModMenu.store(false, std::memory_order_relaxed);

  // The local-player feed is independent of the pause/HUD hooks and is useful on
  // its own (the voice nametag icons), so it is installed even when the overlay
  // hooks below cannot be resolved.
  InitLocalPlayerSource();

  ResolvedHookSites sites;
  {
    std::lock_guard<std::mutex> resolveLock(g_resolveMutex);
    sites = g_resolvedSites;
  }
  if (!sites.ready) {
    // The background scan has not finished (or the rules arrived after it ran). Leave the install
    // unresolved so the gate schedules another attempt; the next tick retries the scan.
    rustyLoaderLogger.info(
        "RustyLoader hook install waiting for the background signature scan");
    StartHookSiteResolution();
    return;
  }

  // The player-render feed is independent of the overlay hooks: the native cosmetics path
  // uses it to know the renderer is live and to drive its physics off a real render tick. It
  // is fail-closed, so a build where the slot does not resolve simply keeps the pack path.
  InitPlayerRenderSource(sites.playerRenderVtableIndex);

  // The true frame boundary, from the engine's present call (audit item 111). It is installed
  // before this point (the rules gate above cannot block it), and repeated here for the callers
  // that reach the signature-gated path. Fail-closed: a Vulkan-only build with no libEGL present
  // call keeps the inferred frame clock.
  pl::runtime::InstallSwapFrameBoundary();

  // The native cosmetics render interception (Task 2). It hooks the same LivePlayerRenderer slot
  // the render feed above uses, which is why the hook backend chains: the two detours both run,
  // in install order. Ownership is fail-closed, so a build outside the verified range keeps the
  // resource-pack path.
  pl::cosmetics::InitNativeCosmeticRenderHook(sites.playerRenderVtableIndex);

  // The native cosmetics seams (skin/cape retrieval and the texture binder). Like the render
  // feed they are fail-closed: a build whose slot does not resolve keeps the resource-pack path.
  InitCosmeticsHooks(0, 0, 0);

  if (!sites.pauseDtor || !sites.pauseOpen || !sites.hudDtor || !sites.hudOpen ||
      !sites.isShowingMenu) {
    rustyLoaderLogger.warn(
        "RustyLoader runtime data is incomplete; game-only overlays remain hidden");
    g_installDone = true;
    g_installResolved.store(true, std::memory_order_release);
    return;
  }

  // Install the overlay hooks as one atomic batch: abort on the first failure, roll
  // back the hooks already installed, and never leave the process half-patched.
  const std::vector<PendingHook> overlayHooks{
      {sites.pauseDtor, (pl::memory::FuncPtr)hook_PauseMenuDtor,
       (pl::memory::FuncPtr *)&orig_PauseMenuDtor, "PauseMenuDtor"},
      {sites.pauseOpen, (pl::memory::FuncPtr)hook_PauseMenuOpen,
       (pl::memory::FuncPtr *)&orig_PauseMenuOpen, "PauseMenuOpen"},
      {sites.hudDtor, (pl::memory::FuncPtr)hook_HudScreenDtor,
       (pl::memory::FuncPtr *)&orig_HudScreenDtor, "HudScreenDtor"},
      {sites.hudOpen, (pl::memory::FuncPtr)hook_HudScreenOpen,
       (pl::memory::FuncPtr *)&orig_HudScreenOpen, "HudScreenOpen"},
      {sites.isShowingMenu, (pl::memory::FuncPtr)hook_isShowingMenu,
       (pl::memory::FuncPtr *)&orig_isShowingMenu, "isShowingMenu"},
  };

  // Round-trip every resolved site once, before the real install. The targets are
  // untouched at this point, so the round-trip tests the original code rather than chaining a
  // detour onto one already installed. The result is cached for the diagnostics report.
  CacheHookSelfTest({
      {"LivePlayerRenderer::render", PlayerRenderHookTarget(), nullptr, nullptr,
       "libminecraftpe.so"},
      {"ClientInstance::getLocalPlayer", LocalPlayerHookTarget(), nullptr, nullptr,
       "libminecraftpe.so"},
      {"PauseMenuDtor", sites.pauseDtor, nullptr, nullptr, "libminecraftpe.so"},
      {"PauseMenuOpen", sites.pauseOpen, nullptr, nullptr, "libminecraftpe.so"},
      {"HudScreenDtor", sites.hudDtor, nullptr, nullptr, "libminecraftpe.so"},
      {"HudScreenOpen", sites.hudOpen, nullptr, nullptr, "libminecraftpe.so"},
      {"isShowingMenu", sites.isShowingMenu, nullptr, nullptr, "libminecraftpe.so"},
  }, /*fromInstall=*/true);

  if (!InstallHookBatch(overlayHooks)) {
    rustyLoaderLogger.warn(
        "RustyLoader runtime hooks are incomplete; game-only overlays remain hidden");
    g_installDone = true;
    g_installResolved.store(true, std::memory_order_release);
    return;
  }

  g_overlayHooksInstalled.store(true, std::memory_order_relaxed);
  g_installDone = true;
  g_installResolved.store(true, std::memory_order_release);
  rustyLoaderLogger.info("RustyLoader runtime hooks installed (5/5)");
}

void ArmGameHookInstall() {
  std::call_once(g_armOnce, [] {
    g_installGate.start(MonotonicMs());
    g_installArmed.store(true, std::memory_order_release);
    // Resolve the hook sites now, off the game thread, so the frame that finally triggers the
    // install only has to patch. The scan is read-only and the module is already mapped by the time
    // the enable entry runs.
    StartHookSiteResolution();
    rustyLoaderLogger.info(
        "RustyLoader hook install armed; resolving signatures in the background until the game "
        "runtime is up");
  });
}

namespace {
// How many give-ups are tolerated before the install is marked resolved permanently. The gate's
// kGiveUpMs is a safety net for a stuck loading screen; a handful of retries with a backoff covers
// a runtime that starts slowly (or rules that arrive late) without spinning forever.
constexpr int kMaxGiveUps = 3;
constexpr long long kGiveUpBackoffMs = 5'000;
} // namespace

/** The cached self-test JSON. The install-time report is authoritative; a fallback only fills in. */
std::mutex g_selfTestMutex;
std::string g_selfTestJson;
bool g_selfTestAuthoritative = false;

void CacheHookSelfTest(const std::vector<HookSite> &sites, bool fromInstall = false) {
  std::lock_guard<std::mutex> lock(g_selfTestMutex);
  // A report read before the install ran covers only the two always-resolved sites. Caching it
  // for good (a std::call_once did exactly that) hid the real seven-site install result from the
  // diagnostics screen for the rest of the session.
  if (g_selfTestAuthoritative) return;
  if (!fromInstall && !g_selfTestJson.empty()) return;
  g_selfTestJson = RunHookSelfTest(sites).toJson();
  g_selfTestAuthoritative = fromInstall;
}

std::string RunGameHookSelfTest() {
  // The self-test normally runs inside InitGameHooks, before the real install, so the targets are
  // pristine. This fallback covers a caller that reads the report before an install has happened:
  // it round-trips whatever resolved so far, which at worst reports the sites as unresolved.
  CacheHookSelfTest({
      {"LivePlayerRenderer::render", PlayerRenderHookTarget(), nullptr, nullptr,
       "libminecraftpe.so"},
      {"ClientInstance::getLocalPlayer", LocalPlayerHookTarget(), nullptr, nullptr,
       "libminecraftpe.so"},
  });
  std::lock_guard<std::mutex> lock(g_selfTestMutex);
  return g_selfTestJson;
}

bool GameHookSelfTestHasRun() { return HookSelfTestHasRun(); }

bool PumpGameHookInstall() {
  // Retried here, before any early return, until libEGL is mapped. The Mod Menu draws from this
  // hook and it needs no signature rule, so it must not be coupled to the install state below
  // (which resolves or gives up with the rules). Cheap once live: one acquire load.
  pl::runtime::InstallSwapFrameBoundary();

  if (g_installResolved.load(std::memory_order_acquire)) return true;
  if (!g_installArmed.load(std::memory_order_acquire)) return false;

  const long long nowMs = MonotonicMs();
  // The runtime-up probe. A frame tick is not proof the engine has settled: ArmGameHookInstall runs
  // from the activity's onCreate, and a tick can arrive before libminecraftpe.so is fully mapped and
  // relocated. When the present hook is live, require it to have observed a real present; when the
  // present hook could not be installed (a Vulkan-only build, no libEGL), the probe does not block
  // and the frame floor alone gates the install.
  const bool runtimeUp = RuntimeProbeSatisfied(
      pl::runtime::IsSwapFrameBoundaryLive(),
      pl_runtime_swap_buffers_count.load(std::memory_order_relaxed));
  const InstallDecision decision = g_installGate.tick(nowMs, runtimeUp);
  if (decision == InstallDecision::Wait) return false;

  if (decision == InstallDecision::GiveUp) {
    // The runtime did not come up within the gate's budget. Retry after a backoff instead of
    // giving up permanently: a slow start, or signature rules delivered after the library was
    // loaded, can be resolved by a later attempt. Only after kMaxGiveUps is the state sealed,
    // leaving the game vanilla rather than patching something half-mapped.
    if (g_installGiveUps.fetch_add(1, std::memory_order_relaxed) + 1 >= kMaxGiveUps) {
      g_installResolved.store(true, std::memory_order_release);
      rustyLoaderLogger.warn(
          "RustyLoader hook install gave up after {} attempts; the runtime did not come up",
          g_installGiveUps.load(std::memory_order_relaxed));
      return true;
    }
    g_installGate.start(nowMs + kGiveUpBackoffMs);
    rustyLoaderLogger.warn(
        "RustyLoader hook install wait exceeded the gate budget after {} frame tick(s); retrying in "
        "{}ms",
        g_installGate.frameTicks(), kGiveUpBackoffMs);
    return false;
  }

  // Install path. InitGameHooks defers when the signature rules have not been delivered yet; a
  // deferral is not a permanent skip, so the gate is re-armed to schedule another attempt. Without
  // the re-arm the gate would already be resolved and every later tick would report Wait, losing the
  // install for the whole session even after the rules arrived.
  rustyLoaderLogger.info("RustyLoader hook install running after {} frame tick(s)",
                       g_installGate.frameTicks());
  InitGameHooks();
  if (GameHookInstallResolved()) return true;
  if (g_installGate.deferredCount() >= HookInstallGate::kMaxDefers) {
    g_installResolved.store(true, std::memory_order_release);
    rustyLoaderLogger.warn(
        "RustyLoader hook install deferred {} times; the signature rules never arrived, leaving the "
        "game unpatched", g_installGate.deferredCount());
    return true;
  }
  g_installGate.defer(nowMs);
  rustyLoaderLogger.warn(
      "RustyLoader hook install deferred (signature rules not delivered yet); retrying on a later "
      "frame tick");
  return false;
}

bool GameHookInstallResolved() { return g_installResolved.load(std::memory_order_acquire); }

bool GameHookInstallPending() {
  return g_installArmed.load(std::memory_order_acquire)
      && !g_installResolved.load(std::memory_order_acquire);
}

int GameHookInstallState() {
  if (!g_installArmed.load(std::memory_order_acquire)) return 0;
  return g_installResolved.load(std::memory_order_acquire) ? 2 : 1;
}

bool GameHookInstallAttempted() {
  return g_installAttempted.load(std::memory_order_acquire);
}

int GameHookInstallFrameTicks() { return g_installGate.frameTicks(); }

bool IsPauseMenuOpen() {
  return g_isPauseMenuOpen.load(std::memory_order_relaxed);
}

bool IsHudScreenOpen() {
  return g_isHudScreenOpen.load(std::memory_order_relaxed);
}

bool IsShowingMenu() {
  return g_isShowingMenu.load(std::memory_order_relaxed);
}

bool ShouldForceGlobalModMenu() {
  return g_forceGlobalModMenu.load(std::memory_order_relaxed);
}

void RefreshGameFeatureAvailability() {
  FeatureAvailability &table = GameFeatureAvailability();

  // Overlay hooks: installed as one atomic batch, so the feature is either on or off.
  if (g_overlayHooksInstalled.load(std::memory_order_relaxed)) {
    table.set(Feature::OverlayHooks, FeatureState::Available);
  } else if (GameHookInstallPending()) {
    table.set(Feature::OverlayHooks, FeatureState::Pending);
  } else {
    table.set(Feature::OverlayHooks, FeatureState::Unavailable,
              "pause/HUD signature or the menu slot did not resolve on this build");
  }

  // Local-player feed: the slot resolved and the detour installed.
  if (IsLocalPlayerHookInstalled()) {
    table.set(Feature::LocalPlayerFeed, FeatureState::Available);
  } else if (GameHookInstallPending()) {
    table.set(Feature::LocalPlayerFeed, FeatureState::Pending);
  } else {
    table.set(Feature::LocalPlayerFeed, FeatureState::Unavailable,
              "ClientInstance local-player slot did not resolve on this build");
  }

  // Player-render feed: installed is not the same as "has run"; report installed, and note the
  // frame state in the reason so a loading screen is not mistaken for a failure.
  if (IsPlayerRenderHookInstalled()) {
    table.set(Feature::PlayerRenderFeed, FeatureState::Available,
              IsPlayerRenderHookLive() ? "" : "hook installed; the renderer has not drawn yet");
  } else if (GameHookInstallPending()) {
    table.set(Feature::PlayerRenderFeed, FeatureState::Pending);
  } else {
    table.set(Feature::PlayerRenderFeed, FeatureState::Unavailable,
              "LivePlayerRenderer render slot did not resolve on this build");
  }

  // Native cosmetics interception rides the same render slot as the feed.
  if (pl::cosmetics::IsNativeCosmeticRenderHookLive()) {
    table.set(Feature::NativeCosmetics, FeatureState::Available);
  } else if (IsPlayerRenderHookInstalled()) {
    table.set(Feature::NativeCosmetics, FeatureState::Available,
              "registered on the render feed; no frame drawn yet");
  } else if (GameHookInstallPending()) {
    table.set(Feature::NativeCosmetics, FeatureState::Pending);
  } else {
    table.set(Feature::NativeCosmetics, FeatureState::Unavailable,
              "render slot did not resolve; cosmetics stay preview-only");
  }

  // Skin/cape seam is the render entry, reported through the same accessor the launcher uses.
  table.set(Feature::SkinCapeSeam,
            IsSkinCapeHookLive() ? FeatureState::Available : FeatureState::Unavailable,
            IsSkinCapeHookLive() ? "" : "render entry not live on this build");

  // Texture-bind seam.
  table.set(Feature::TextureBindSeam,
            IsTextureHookLive() ? FeatureState::Available : FeatureState::Unavailable,
            IsTextureHookLive() ? "" : "texture-bind slot did not resolve on this build");

  // Join-packet seam.
  table.set(Feature::JoinPacketSeam,
            IsPacketHookLive() ? FeatureState::Available : FeatureState::Unavailable,
            IsPacketHookLive() ? "" : "player-join packet slot did not resolve on this build");
}

} // namespace pl::runtime
