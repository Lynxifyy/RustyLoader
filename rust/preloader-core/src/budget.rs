//! Adaptive render budget: the pure rule that decides how much quality to shed when frames run
//! long, and when to give it back.
//!
//! The rule is deliberately asymmetric and dwell-gated. A short dip lowers the resolution scale
//! first (the cheapest lever for a GPU-bound frame), then the render distance once the scale is at
//! its floor. Quality is restored only after a long, sustained recovery, so the picture does not
//! oscillate around the threshold.
//!
//! Nothing here touches the game. The caller applies what it can (the present-frame effect is the
//! first consumer) and reports the proposed scale/distance honestly; a build with no verified
//! engine setter never claims the game's own settings changed.

/// Bounds and thresholds for [`StepBudget`].
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BudgetConfig {
    /// The frame rate the device is expected to hold.
    pub target_fps: u32,
    /// Lowest resolution multiplier the rule may choose. `1.0` disables resolution scaling.
    pub min_scale: f32,
    /// Highest resolution multiplier. Usually `1.0`.
    pub max_scale: f32,
    /// Resolution removed per accepted step.
    pub scale_step: f32,
    /// Lowest render distance, in chunks.
    pub min_distance: i32,
    /// Highest render distance, in chunks.
    pub max_distance: i32,
    /// Chunks removed per accepted step.
    pub distance_step: i32,
    /// Milliseconds over target before a down-step is accepted.
    pub drop_sustain_ms: i64,
    /// Milliseconds under target before an up-step is accepted.
    pub restore_sustain_ms: i64,
    /// Minimum milliseconds between any two accepted changes.
    pub min_dwell_ms: i64,
    /// Samples in the frame-time average. A larger window reacts more slowly.
    pub sample_window: u32,
}

impl Default for BudgetConfig {
    fn default() -> Self {
        Self {
            target_fps: 60,
            min_scale: 0.55,
            max_scale: 1.0,
            scale_step: 0.05,
            min_distance: 4,
            max_distance: 12,
            distance_step: 1,
            drop_sustain_ms: 1_500,
            restore_sustain_ms: 12_000,
            min_dwell_ms: 4_000,
            sample_window: 30,
        }
    }
}

/// State carried between samples. Initialise to `Default::default()`.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BudgetState {
    pub ewma_frame_ms: f32,
    pub resolution_scale: f32,
    pub render_distance: i32,
    pub effects_allowed: bool,
    pub below_since_ms: i64,
    pub above_since_ms: i64,
    pub last_change_ms: i64,
    pub change_count: u32,
    pub initialized: bool,
}

impl Default for BudgetState {
    fn default() -> Self {
        Self {
            ewma_frame_ms: 0.0,
            resolution_scale: 1.0,
            render_distance: 0,
            effects_allowed: true,
            below_since_ms: 0,
            above_since_ms: 0,
            last_change_ms: 0,
            change_count: 0,
            initialized: false,
        }
    }
}

/// What the caller should do after one sample.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BudgetDecision {
    pub resolution_scale: f32,
    pub render_distance: i32,
    /// False when the expensive present-frame pass should be skipped for this frame.
    pub effects_allowed: bool,
    /// `true` when this sample accepted a change.
    pub changed: bool,
}

/// Feeds one frame time (milliseconds) and returns the budget to use now.
///
/// A sample outside `(0, 250]` ms is ignored: a loading screen, a resume or a backgrounded app is
/// not a rendering cost, and treating it as one would shed quality for a stall that was not the
/// game's fault.
pub fn step_budget(
    config: &BudgetConfig,
    state: &mut BudgetState,
    frame_ms: f32,
    now_ms: i64,
) -> BudgetDecision {
    let min_scale = config.min_scale.max(0.1);
    let max_scale = config.max_scale.max(min_scale);
    let min_distance = config.min_distance.max(1);
    let max_distance = config.max_distance.max(min_distance);

    if !state.initialized {
        state.resolution_scale = max_scale;
        state.render_distance = max_distance;
        state.effects_allowed = true;
        state.last_change_ms = now_ms;
        state.initialized = true;
    }
    state.resolution_scale = state.resolution_scale.clamp(min_scale, max_scale);
    state.render_distance = state.render_distance.clamp(min_distance, max_distance);

    if !(frame_ms.is_finite() && frame_ms > 0.0 && frame_ms <= 250.0) {
        return BudgetDecision {
            resolution_scale: state.resolution_scale,
            render_distance: state.render_distance,
            effects_allowed: state.effects_allowed,
            changed: false,
        };
    }

    let window = config.sample_window.max(1) as f32;
    let alpha = 2.0 / (window + 1.0);
    state.ewma_frame_ms = if state.ewma_frame_ms <= 0.0 {
        frame_ms
    } else {
        state.ewma_frame_ms + alpha * (frame_ms - state.ewma_frame_ms)
    };

    let target_ms = 1000.0 / config.target_fps.max(1) as f32;
    let over = state.ewma_frame_ms > target_ms * 1.12;
    let under = state.ewma_frame_ms < target_ms * 0.82;

    // Shedding the extra fullscreen pass is immediate and free to restore: it is the one lever that
    // costs nothing to reverse, so it does not wait for the dwell.
    state.effects_allowed = !over;

    let dwell_elapsed = config.min_dwell_ms <= 0
        || now_ms.saturating_sub(state.last_change_ms) >= config.min_dwell_ms;
    let mut changed = false;

    if over {
        state.above_since_ms = 0;
        if state.below_since_ms == 0 {
            state.below_since_ms = now_ms;
        }
        if dwell_elapsed && now_ms.saturating_sub(state.below_since_ms) >= config.drop_sustain_ms {
            if state.resolution_scale > min_scale + 0.0001 {
                state.resolution_scale =
                    (state.resolution_scale - config.scale_step.max(0.0)).max(min_scale);
                changed = true;
            } else if state.render_distance > min_distance {
                state.render_distance =
                    (state.render_distance - config.distance_step.max(1)).max(min_distance);
                changed = true;
            }
            if changed {
                state.last_change_ms = now_ms;
                state.change_count = state.change_count.saturating_add(1);
            }
            state.below_since_ms = now_ms;
        }
    } else if under {
        state.below_since_ms = 0;
        if state.above_since_ms == 0 {
            state.above_since_ms = now_ms;
        }
        if dwell_elapsed && now_ms.saturating_sub(state.above_since_ms) >= config.restore_sustain_ms
        {
            if state.resolution_scale < max_scale - 0.0001 {
                state.resolution_scale =
                    (state.resolution_scale + config.scale_step.max(0.0)).min(max_scale);
                changed = true;
            } else if state.render_distance < max_distance {
                state.render_distance =
                    (state.render_distance + config.distance_step.max(1)).min(max_distance);
                changed = true;
            }
            if changed {
                state.last_change_ms = now_ms;
                state.change_count = state.change_count.saturating_add(1);
            }
            state.above_since_ms = now_ms;
        }
    } else {
        // Inside the dead band: neither timer may keep running, or a value that hovers just over
        // the restore threshold would eventually restore on accumulated time it did not earn.
        state.below_since_ms = 0;
        state.above_since_ms = 0;
    }

    BudgetDecision {
        resolution_scale: state.resolution_scale,
        render_distance: state.render_distance,
        effects_allowed: state.effects_allowed,
        changed,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn config() -> BudgetConfig {
        BudgetConfig {
            target_fps: 60,
            min_scale: 0.5,
            max_scale: 1.0,
            scale_step: 0.1,
            min_distance: 4,
            max_distance: 12,
            distance_step: 1,
            drop_sustain_ms: 1_000,
            restore_sustain_ms: 10_000,
            min_dwell_ms: 0,
            sample_window: 1,
        }
    }

    #[test]
    fn starts_at_full_quality() {
        let mut state = BudgetState::default();
        let decision = step_budget(&config(), &mut state, 16.0, 0);
        assert_eq!(decision.resolution_scale, 1.0);
        assert_eq!(decision.render_distance, 12);
        assert!(decision.effects_allowed);
    }

    #[test]
    fn a_long_frame_sheds_effects_immediately() {
        let mut state = BudgetState::default();
        step_budget(&config(), &mut state, 16.0, 0);
        let decision = step_budget(&config(), &mut state, 40.0, 100);
        assert!(
            !decision.effects_allowed,
            "an over-budget frame drops the extra pass"
        );
    }

    #[test]
    fn a_sustained_dip_lowers_resolution_before_distance() {
        let mut state = BudgetState::default();
        let config = config();
        step_budget(&config, &mut state, 16.0, 0);
        step_budget(&config, &mut state, 40.0, 100);
        let decision = step_budget(&config, &mut state, 40.0, 1_100);
        assert!(decision.resolution_scale < 1.0, "scale is the first lever");
        assert_eq!(
            decision.render_distance, 12,
            "distance is untouched while scale can move"
        );
    }

    #[test]
    fn distance_moves_once_scale_is_at_its_floor() {
        let mut state = BudgetState::default();
        let mut config = config();
        config.min_scale = 0.9;
        step_budget(&config, &mut state, 16.0, 0);
        step_budget(&config, &mut state, 40.0, 100);
        let first = step_budget(&config, &mut state, 40.0, 1_100);
        assert!((first.resolution_scale - 0.9).abs() < 0.001);
        assert_eq!(
            first.render_distance, 12,
            "one lever moves per accepted change"
        );
        let second = step_budget(&config, &mut state, 40.0, 2_100);
        assert_eq!(second.render_distance, 11);
    }

    #[test]
    fn restoration_needs_the_long_window() {
        let mut state = BudgetState::default();
        let config = config();
        step_budget(&config, &mut state, 16.0, 0);
        step_budget(&config, &mut state, 40.0, 100);
        step_budget(&config, &mut state, 40.0, 1_100);
        // A single good frame is not enough.
        let early = step_budget(&config, &mut state, 10.0, 1_200);
        assert!(early.resolution_scale < 1.0);
        // Sustained recovery restores one step.
        let late = step_budget(&config, &mut state, 10.0, 11_200);
        assert!(late.resolution_scale > early.resolution_scale);
    }

    #[test]
    fn a_load_screen_sample_is_ignored() {
        let mut state = BudgetState::default();
        let config = config();
        step_budget(&config, &mut state, 16.0, 0);
        let decision = step_budget(&config, &mut state, 900.0, 100);
        assert!(decision.effects_allowed, "a pause is not a rendering cost");
        assert_eq!(decision.resolution_scale, 1.0);
    }

    #[test]
    fn a_value_inside_the_dead_band_does_not_accumulate_restore_time() {
        let mut state = BudgetState::default();
        let mut config = config();
        config.min_scale = 0.9;
        step_budget(&config, &mut state, 16.0, 0);
        step_budget(&config, &mut state, 40.0, 100);
        step_budget(&config, &mut state, 40.0, 1_100);
        // 14 ms is neither over 18.6 nor under 13.6 at 60 fps; it must not bank time.
        for now in (1_200..20_000).step_by(100) {
            step_budget(&config, &mut state, 14.0, now);
        }
        assert!((state.resolution_scale - 0.9).abs() < 0.001);
    }

    #[test]
    fn the_window_smooths_a_single_bad_frame() {
        let mut state = BudgetState::default();
        let mut config = config();
        config.sample_window = 30;
        step_budget(&config, &mut state, 16.0, 0);
        let decision = step_budget(&config, &mut state, 25.0, 100);
        assert!(
            decision.effects_allowed,
            "one frame in a 30-frame window is not a dip"
        );
    }

    #[test]
    fn arbitrary_sequences_stay_inside_the_bounds() {
        // A deterministic LCG, not a random crate: the sequence is reproducible, so a failure is a
        // test failure and not a flake.
        let mut seed: u64 = 0x9E37_79B9_7F4A_7C15;
        let mut next = || {
            seed = seed
                .wrapping_mul(6364136223846793005)
                .wrapping_add(1442695040888963407);
            seed
        };
        let config = BudgetConfig::default();
        let mut state = BudgetState::default();
        for step in 0..20_000 {
            let frame = ((next() % 40_000) as f32) / 100.0 - 50.0;
            let now = step * 16;
            let decision = step_budget(&config, &mut state, frame, now);
            assert!(decision.resolution_scale >= config.min_scale - 0.001);
            assert!(decision.resolution_scale <= config.max_scale + 0.001);
            assert!(decision.render_distance >= config.min_distance);
            assert!(decision.render_distance <= config.max_distance);
            assert!(state.change_count <= 20_000);
        }
    }
}
