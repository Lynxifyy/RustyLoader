#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "pl/runtime/RuleProbe.hpp"

namespace pl::runtime {

struct GameHookSignatures {
  std::string pauseMenuDtor;
  std::string pauseMenuOpen;
  std::string hudScreenDtor;
  std::string hudScreenOpen;
  std::string isShowingMenu;
  std::optional<std::size_t> isShowingMenuVtableIndex;
  std::optional<std::size_t> playerRenderVtableIndex;
  /**
   * The engine's own image loader, `mce::ImageUtils::loadImageFromMemory(mce::Image&, ImageFormat,
   * const unsigned char*, size_t, bool)`. Resolved by byte signature (the class exports no symbol)
   * so the cosmetics path can hand it custom cape PNG bytes and get back a valid `mce::Image`, which
   * is what SwapCapeImage needs. Empty when the build has no verified pattern.
   */
  std::string imageLoaderSig;
  /**
   * `LoopbackPacketSender::sendToServer(Packet&)`, resolved by byte signature (the class exports no
   * symbol). The replay command hook detours it to swallow a `/replay` CommandRequest before the
   * server ever sees it. Empty when the build has no verified pattern, which the hook reports as
   * "/replay is unavailable" instead of installing a detour on a guess.
   */
  std::string sendToServerSig;
};

void ConfigureGameHookRules(std::string rulesPath, std::string minecraftVersion);
std::optional<GameHookSignatures> LoadConfiguredGameHookSignatures();

/**
 * @brief Reads a numeric vtable slot for an Optifine hook target from the version rules.
 *
 * The rules JSON carries one entry per verified target (e.g. {@code particleEngineVtableIndex});
 * a running version whose rule omits the key returns 0, which the caller treats as "no verified
 * hook for this build" rather than guessing a slot. This is the runtime-detected, never
 * version-allowlisted rule the Tier-2 items follow.
 *
 * @param key the rule key, e.g. {@code "particleEngineVtableIndex"}.
 * @return the slot, or 0 when unavailable.
 */
std::size_t ReadConfiguredOptifineSlot(const char *key);

/**
 * @brief Reports whether the running Minecraft version falls within a verified range.
 *
 * A hook whose target was only confirmed against specific builds must not be installed on an
 * unverified one: an RTTI name resolves to a real function on every build, so a wrong vtable
 * index yields a valid-but-unrelated address, and hooking it detours whatever that slot happens
 * to be. The cosmetics player-render hook uses this to stay off on builds whose slot index has
 * not been verified. Comparison is numeric and component-wise, so a leading {@code 1.} and a
 * channel suffix do not affect it. An empty bound means "unbounded on that side"; an empty
 * running version never matches a bounded range.
 */
bool MatchesConfiguredVersion(const std::string &minVersion,
                              const std::string &maxVersion);

/**
 * @brief Reports whether signature rules have actually been delivered to this process.
 *
 * The launcher configures the rules before the hooks are installed. If that call was lost —
 * the sweetloader library was not loaded yet, a stale build, or a different process — the rules
 * path is empty and there is no verified target to hook. Installing a detour against an
 * unresolved address is what faults on the render thread, so hook installation refuses to run
 * when this returns false and the session launches vanilla instead.
 */
bool GameHookRulesConfigured();

/**
 * @brief Reports whether a signature rule matched the running Minecraft version.
 *
 * {@link GameHookRulesConfigured} only says the launcher handed over a path. A build with no
 * matching rule (a new game update, or a version the rule set predates) resolves nothing, so a
 * feature that hooks a fixed slot must stay off instead of installing against a guessed address.
 * Call {@link LoadConfiguredGameHookSignatures} first when the answer is needed before the lazy
 * parse has run.
 */
bool GameHookRulesMatchedVersion();

/**
 * @brief Diagnostics: whether the rules have been loaded at least once this session.
 *
 * Distinguishes "did not hook because the rules were never delivered" from "loaded but nothing
 * resolved" in the report.
 */
bool GameHookRulesLoadAttempted();

/**
 * @brief Diagnostics: whether the rules file was read and parsed into a usable rule set.
 *
 * Distinct from {@link GameHookRulesConfigured} (a path was supplied) and
 * {@link GameHookRulesLoadAttempted} (a read was tried). A path can be supplied and the read tried
 * while the file is missing or malformed, so "loaded" is the field that says the rules are actually
 * in effect.
 */
bool GameHookRulesLoaded();

/** Diagnostics: the revision the loaded rules file declared (0 when unreadable). */
std::uint64_t GameHookRulesRevision();

/**
 * @brief Diagnostics: how many extra rules matched the running version.
 *
 * A value > 0 means multiple rules covered the build, which is exactly the case where first-match
 * selection used to drop a field. The merge now inherits the missing field instead.
 */
int GameHookRulesMergeConflicts();

/** Diagnostics: whether the effective merged rule carries a {@code playerRenderVtableIndex}. */
bool GameHookRulesHaveRenderIndex();

/** Diagnostics: a comma-separated list of the effective rule's resolved fields. */
std::string GameHookRulesSummary();

/**
 * @brief Probe-backed feature gate: whether the matching rule both declares the slot and
 *        carries a resolved probe for it.
 *
 * A generated rule (see `tools/gen_rules.py`) pins a slot index only when it probed the seam to
 * executable code. A rule with a slot but no passing probe must leave the feature off, so a
 * hand-derived or legacy rule cannot detour a stale slot on a build it was not derived from.
 *
 * @return the exact gate reason, for the diagnostics report and the install decision.
 */
pl::runtime::FeatureGate EvaluateConfiguredFeatureGate(pl::runtime::HookFeature feature);

/** Diagnostics: the gate reason for the player-render feature, for the report. */
int ConfiguredRenderGateReason();

} // namespace pl::runtime
