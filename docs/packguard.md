# PackGuard

PackGuard is the resource-pack budget governor that keeps a heavy pack from turning a server join
into a stall or an out-of-memory kill.

## What is enforced

`packguard-core` inspects a pack **before the engine decodes it**. It reads the archive central
directory, counts entries, measures compressed and expanded bytes, rejects zip-slip paths, parses
PNG headers and estimates decoded texture memory with mipmaps. The result is one of three verdicts:

- `keep` — inside the device's comfortable budget.
- `reduce` — usable, but above the comfortable budget; the launcher keeps it and records the cost.
- `block` — unsafe or too large; the launcher removes it from the active lists, never deletes its
  files.

Limits are derived from the device's RAM and Java heap (`Limits::for_budget`), not from a version
list. A 3 GB phone gets a 307 MiB per-pack texture budget and a 1 GiB expanded ceiling; a 1 GB phone
gets 64 MiB and 256 MiB.

## Where it runs

- `PackGuardRuntime.prepareForLaunch` runs after the bundled packs are written and before the game
  starts. It scans every candidate game-data root and writes `minecraftpe/packguard_report.json`.
- `PackGuardRuntime.startJoinWatch` runs while a server join is in progress. The server downloads
  its packs into the world's list, so the watcher re-scans every two seconds and disables a pack
  that crossed a budget before the engine uploads its textures.
- A pack active only in `world_resource_packs.json` is inspected too. That is the server-pack path;
  inspecting only the global list would miss exactly the pack the feature exists for.

## Failure policy

The Java inspector is the fallback when the Rust library is not loaded or a panic is caught at the
JNI boundary. A pack that cannot be read is kept and the failure is logged: PackGuard must never
block a launch because its own inspector failed. The native side catches every panic and returns an
error object instead of unwinding into the launcher.

## Tests

`cargo test -p packguard-core` covers the pure rules (verdicts, budgets, archive safety, PNG
estimation). `PackGuardPolicyTest` and `PackGuardEnforcerTest` cover the Java list filtering,
world-list repair and server-only pack path on the host.
