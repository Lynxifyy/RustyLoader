# Adaptive render budget

The adaptive render budget is the one performance feature that changes how much work is done
instead of only measuring it. It is deliberately conservative about what it can honestly apply.

## What it does

- Samples the present interval the swap veneer already stamps.
- Averages the frame time over a short window, so one slow frame is not a dip.
- Sheds the optional present-frame pass (frame generation / motion blur) on the first over-budget
  sample. That pass is a fullscreen composite; dropping it is a real reduction in GPU work and is
  free to restore.
- Lowers the resolution scale one step at a time under a sustained dip, then lowers the render
  distance once the scale is at its floor.
- Restores quality only after a long, sustained recovery, so the picture does not oscillate.
- Ignores a sample outside `(0, 250]` ms: a loading screen, a resume or a backgrounded app is not a
  rendering cost.

## What it cannot do yet

`libminecraftpe.so` exports no symbols, so there is no verified setter for the game's own render
resolution or render distance. The budget therefore:

- **applies** the present-frame-pass decision, which is owned by RustyLoader;
- **reports** the resolution scale and render distance it would choose, and the launcher labels
  them as a proposal rather than a changed game setting.

The moment a version-specific options setter is recovered, it is one call from the item wiring. Do
not describe the reported scale as applied until that setter exists.

## Where the rule lives

- `rust/preloader-core/src/budget.rs` is the reference implementation and carries the host tests,
  including a deterministic property test over 20,000 arbitrary samples.
- `include/pl/runtime/AdaptiveRenderBudget.hpp` is the in-process mirror. It exists because the
  present hook runs on the game's render thread and the preloader cdylib is not packaged into the
  client yet. Both are pure and are tested against the same sequences
  (`tests/cosmetics/AdaptiveRenderBudgetTest.cpp`).
- `src/pl/runtime/optifine/OptifineRenderDistance.cpp` wires the budget to the present feed and the
  existing Optifine item. `src/pl/render/PresentFrameEffect.cpp` consults the effects decision.

## Settings

The launcher configures the target frame rate and the resolution floor through
`nativeConfigureAdaptiveBudget(targetFps, minScale, maxScale, scaleStep)` and reads the current
reading through `nativeReadAdaptiveBudget()`, which returns a small JSON object. Both are
fail-closed: a missing library leaves the item off and the present pass unchanged.

## Join grace

A server that ships a large resource pack makes the join the heaviest moment of the session: the
game downloads and applies the pack while its own loading UI is already drawing. RustyLoader cannot
make Bedrock's pack work cheaper, but it can stop adding work of its own.

`nativeSetJoinGrace(true)` puts the optional present-frame pass on hold and reports
`JoinGraceActive()`. The launcher starts the window when it queues a server connect, re-applies it
once the native library is loaded, and ends it when the renderer has been drawing steadily for a
few samples or after a timeout. The game's own frame is never touched; only RustyLoader's optional
composite stands down. A build without the native library keeps working.
