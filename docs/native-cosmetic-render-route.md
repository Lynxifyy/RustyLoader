# Native cosmetic render route — raw GLES vs the engine's own geometry

This note records the research for Phase D: instead of rasterising cosmetics with raw GLES from the
player-render hook, could the launcher attach the cosmetic geometry to the engine's own model and let
the engine draw it?

## Where the two routes stand

**Raw GLES (removed).** `pl::cosmetics::NativeCosmeticRenderer` used to draw the cape chain, hat and
pet as its own meshes inside the hooked `LivePlayerRenderer::render` pass, through a runtime-resolved
GLES function table (never linked, so a Vulkan-only RenderDragon build left it null and failed
closed). The class and its draw path are no longer in `src/pl/cosmetics/`. It was retired because of
the three limits it could not fix: it was a second draw pass, so it had to save/restore GL state (the
state-query bug — wrong pnames — was what corrupted the game's program/VAO); placement depended on a
recovered view-projection matrix (`pl::render::CameraSource`) or a first-person fallback
(`ComputeViewProjection`) because the hook arguments are an unknown ABI; and it could not attach a
cosmetic to another player's model without re-deriving that model's pose.

**Engine image pipeline (current).** A cosmetic now reaches the game through the engine's own
texture/image pipeline. `mce_image_hook.cpp` builds the image with the engine loader
(`mce::ImageUtils::loadImageFromMemory`, a verified sret ABI) and substitutes it for the cape
texture, so nothing needs a GL draw and the path works on a Vulkan-only backend. The player-render
hook (`GamePlayerRender`, `NativeRenderHook`) stays installed as the live frame tick and seam marker:
`OnPlayerRenderFrame()` records that the renderer ran, and `ReadPlayerRenderStats()` reports the
per-frame clock the launcher's cape/pet physics advance on. It does not rasterise anything.

**Engine geometry (research target).** The engine already draws the player model from its own
geometry (bones, `.geo.json` in a resource pack or the client entity file). If a cosmetic could be
added as extra bones to *that* model, the engine would pose, transform and draw it with the player —
no second pass, no state save/restore, no separate matrix.

## Why the engine route is not reachable from this build

- **Game classes export no symbols.** The shipped `libminecraftpe.so` has no `_ZN...` game symbols,
  so there is no `GeometryPtr`/`Model`/`Skeleton` accessor to call, and no vtable slot whose meaning
  is confirmed for a "add a bone / register geometry" operation. The RTTI names that *do* resolve
  (`LivePlayerRenderer`, `ClientInstance`, `ClientNetworkHandler`) give render entries and accessors,
  not a mutable geometry registry.
- **The render entry's arguments are opaque.** `render` is a passthrough detour (`x0..x7` forwarded,
  nothing dereferenced), so even the `this` renderer pointer is not safely usable to reach its model
  without knowing the object layout, which the stripped binary does not expose.
- **A resource pack is the supported "engine geometry" path**, and it is exactly the route this
  project moved away from: a pack cannot carry a client cosmetic (the engine strips custom entity
  animations / bone retargeting outside a registered `animation_controller` in a world context), it
  only applies on a world reload, and it is visible only to players who also run the pack.

## Consequence

The honest deliverable is the engine image pipeline plus the live render seam, not a native draw: the
texture swap is what the player sees, and the hook establishes the frame tick and resolves the slot
by RTTI name across builds. Adding bones to the engine's own geometry would need a disassembler pass
to recover the engine's model/geometry object layout on each build — a per-build research project,
not a one-off change — so it is **not** in this change.

## What IS reachable and shipped

- The render slot is resolved at runtime (by the diagnostic string its body references, then the
  per-version rule, then the default), so the hook works across builds instead of one.
- The engine image swap: `SetContentSubstitution` keys on the incoming bytes and
  `ArmNextImageOverride` is the one-shot for a known upload, and the detour is only trusted after a
  one-shot 1×1 PNG probe proves both the loader address and its ABI.
- The Bedrock model parser, the per-piece texture loader, the ÷16 scale, the Bedrock→player
  orientation conversion and the real-camera/pose anchor, so a future engine-geometry route has the
  geometry and the anchoring arithmetic ready and host-tested.
- `CosmeticFrame` (Java → native) drives the per-segment cape lean/sway, the hat head-look and the
  pet per-bone pose from the game's own frame tick.

If a future build's `LivePlayerRenderer` model object layout is recovered, a `BoneMatrixSource`
(already declared in `NativeRenderHook.hpp`) can feed real bone matrices in place of the
`world * offset` anchors without changing the draw code.
