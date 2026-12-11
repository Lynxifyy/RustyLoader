//! The C ABI the C++ side calls.
//!
//! Every entry point is a plain `extern "C"` function with a raw-pointer contract, and every one is
//! wrapped in `catch_unwind`: a panic in a decision must become a refusal (`-1` / null), never an
//! unwind through a C++ frame. The ABI is deliberately tiny — a JSON string in, a JSON string or a
//! small `#[repr(C)]` struct out — so the C++ bridge has no layout to agree on beyond these types.

use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};

use serde_json::Value;

use crate::budget::{step_budget, BudgetConfig, BudgetState};
use crate::offsets::{EntitySeamOffsets, OffsetsPack, PackCoverage};
use crate::rules::{evaluate_gate, merge_rule_for_version, HookFeature};

fn read_cstr<'a>(pointer: *const c_char) -> Option<&'a str> {
    if pointer.is_null() {
        return None;
    }
    // SAFETY: the caller promises a NUL-terminated string valid for the call, which is the
    // contract every JNI/C++ caller in this project already follows.
    unsafe { CStr::from_ptr(pointer) }.to_str().ok()
}

/// Merges every rule matching `version` and returns the merged rule as a JSON string.
///
/// Returns null when either input is null/invalid or no rule matches. Free the result with
/// [`preloader_free_string`].
///
/// # Safety
/// `root_json` and `version` must each be a valid NUL-terminated string for the duration of the
/// call.
#[no_mangle]
pub unsafe extern "C" fn preloader_merge_rules_json(
    root_json: *const c_char,
    version: *const c_char,
) -> *mut c_char {
    let result = catch_unwind(AssertUnwindSafe(|| {
        let root = read_cstr(root_json)?;
        let version = read_cstr(version)?;
        let root: Value = serde_json::from_str(root).ok()?;
        let merged = merge_rule_for_version(&root, version)?;
        let text = serde_json::to_string(&merged).ok()?;
        CString::new(text).ok()
    }));
    match result {
        Ok(Some(text)) => text.into_raw(),
        _ => std::ptr::null_mut(),
    }
}

/// Frees a string returned by this module. Null is ignored.
///
/// # Safety
/// `pointer` must be null or a pointer returned by [`preloader_merge_rules_json`] that has not
/// already been freed.
#[no_mangle]
pub unsafe extern "C" fn preloader_free_string(pointer: *mut c_char) {
    if pointer.is_null() {
        return;
    }
    // SAFETY: the pointer came from CString::into_raw in this module and is freed exactly once.
    unsafe {
        drop(CString::from_raw(pointer));
    }
}

/// Evaluates the probe-backed gate for `feature` on the rule merged for `version`.
///
/// Returns 0 enabled, 1 no slot, 2 probe missing, 3 probe unresolved, -1 on invalid input or when
/// no rule matches.
#[no_mangle]
pub extern "C" fn preloader_evaluate_gate(
    root_json: *const c_char,
    version: *const c_char,
    feature: u32,
) -> i32 {
    let result = catch_unwind(AssertUnwindSafe(|| {
        let root = read_cstr(root_json)?;
        let version = read_cstr(version)?;
        let feature = HookFeature::from_u32(feature)?;
        let root: Value = serde_json::from_str(root).ok()?;
        let merged = merge_rule_for_version(&root, version)?;
        Some(evaluate_gate(&merged, feature).code())
    }));
    match result {
        Ok(Some(code)) => code,
        _ => -1,
    }
}

/// Writes the entity-seam offsets the pack carries.
///
/// Returns 0 when all four offsets resolved, 1 when the pack is incomplete (the struct is still
/// written, with zeros for the missing fields), -1 on invalid input.
///
/// # Safety
/// `pack_json` must be a valid NUL-terminated string for the duration of the call, and `out` must
/// point at a writable `EntitySeamOffsets`.
#[no_mangle]
pub unsafe extern "C" fn preloader_offsets_entity_seam(
    pack_json: *const c_char,
    out: *mut EntitySeamOffsets,
) -> i32 {
    if out.is_null() {
        return -1;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let text = read_cstr(pack_json)?;
        let pack = OffsetsPack::from_json(text).ok()?;
        let seam = pack.entity_seam();
        // SAFETY: `out` was checked non-null and points at a writable EntitySeamOffsets, which is
        // repr(C) and therefore layout-compatible with the C++ mirror.
        unsafe {
            out.write(seam.offsets);
        }
        Some(if seam.is_complete() { 0 } else { 1 })
    }));
    match result {
        Ok(Some(code)) => code,
        _ => -1,
    }
}

/// Writes the pack's coverage counters. Returns 0 on success, -1 on invalid input.
///
/// # Safety
/// `pack_json` must be a valid NUL-terminated string for the duration of the call, and `out` must
/// point at a writable `PackCoverage`.
#[no_mangle]
pub unsafe extern "C" fn preloader_offsets_coverage(
    pack_json: *const c_char,
    out: *mut PackCoverage,
) -> i32 {
    if out.is_null() {
        return -1;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let text = read_cstr(pack_json)?;
        let pack = OffsetsPack::from_json(text).ok()?;
        // SAFETY: as above; PackCoverage is repr(C) with four u32 fields.
        unsafe {
            out.write(pack.coverage());
        }
        Some(0)
    }));
    match result {
        Ok(Some(code)) => code,
        _ => -1,
    }
}

/// One adaptive-budget reading, layout-compatible with the C++ mirror.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct BudgetReading {
    pub resolution_scale: f32,
    pub render_distance: i32,
    pub effects_allowed: i32,
    pub changed: i32,
    pub change_count: u32,
}

/// Opaque handle owned by the caller. Create with [`preloader_budget_new`], free with
/// [`preloader_budget_free`].
pub struct BudgetHandle {
    config: BudgetConfig,
    state: BudgetState,
}

/// Creates an adaptive render budget. Returns null on invalid bounds.
///
/// `min_scale`/`max_scale` are resolution multipliers in `(0, 1]`; `min_distance`/`max_distance`
/// are chunk counts. The returned handle must be freed with [`preloader_budget_free`].
#[no_mangle]
pub extern "C" fn preloader_budget_new(
    target_fps: u32,
    min_scale: f32,
    max_scale: f32,
    min_distance: i32,
    max_distance: i32,
) -> *mut BudgetHandle {
    let result = catch_unwind(AssertUnwindSafe(|| {
        if !(min_scale.is_finite() && max_scale.is_finite()) {
            return std::ptr::null_mut();
        }
        if !(0.1..=1.0).contains(&min_scale) || !(min_scale..=1.0).contains(&max_scale) {
            return std::ptr::null_mut();
        }
        if min_distance < 1 || max_distance < min_distance {
            return std::ptr::null_mut();
        }
        let config = BudgetConfig {
            target_fps,
            min_scale,
            max_scale,
            min_distance,
            max_distance,
            ..BudgetConfig::default()
        };
        Box::into_raw(Box::new(BudgetHandle {
            config,
            state: BudgetState::default(),
        }))
    }));
    match result {
        Ok(handle) => handle,
        Err(_) => std::ptr::null_mut(),
    }
}

/// Frees a handle returned by [`preloader_budget_new`]. Null is ignored.
///
/// # Safety
/// `handle` must be null or a pointer returned by [`preloader_budget_new`] that has not already
/// been freed.
#[no_mangle]
pub unsafe extern "C" fn preloader_budget_free(handle: *mut BudgetHandle) {
    if handle.is_null() {
        return;
    }
    // SAFETY: the pointer came from Box::into_raw in this module and is freed exactly once.
    unsafe {
        drop(Box::from_raw(handle));
    }
}

/// Feeds one frame time and writes the reading. Returns 0 on success, -1 on a null handle or out.
///
/// # Safety
/// `handle` must be a live handle, and `out` must point at a writable [`BudgetReading`].
#[no_mangle]
pub unsafe extern "C" fn preloader_budget_sample(
    handle: *mut BudgetHandle,
    frame_ms: f32,
    now_ms: i64,
    out: *mut BudgetReading,
) -> i32 {
    if handle.is_null() || out.is_null() {
        return -1;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: the caller promises a live handle for the duration of the call.
        let handle = unsafe { &mut *handle };
        let decision = step_budget(&handle.config, &mut handle.state, frame_ms, now_ms);
        let reading = BudgetReading {
            resolution_scale: decision.resolution_scale,
            render_distance: decision.render_distance,
            effects_allowed: i32::from(decision.effects_allowed),
            changed: i32::from(decision.changed),
            change_count: handle.state.change_count,
        };
        // SAFETY: `out` was checked non-null and points at a writable BudgetReading.
        unsafe {
            out.write(reading);
        }
        0
    }));
    match result {
        Ok(code) => code,
        Err(_) => -1,
    }
}

/// Returns the handle to its initial full-quality state. Returns 0 on success, -1 on null.
///
/// # Safety
/// `handle` must be a live handle returned by [`preloader_budget_new`].
#[no_mangle]
pub unsafe extern "C" fn preloader_budget_reset(handle: *mut BudgetHandle) -> i32 {
    if handle.is_null() {
        return -1;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: as above.
        let handle = unsafe { &mut *handle };
        handle.state = BudgetState::default();
    }));
    match result {
        Ok(()) => 0,
        Err(_) => -1,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn c(value: &str) -> CString {
        CString::new(value).unwrap()
    }

    #[test]
    fn merge_round_trips_through_the_c_abi() {
        let root = c(r#"{"rules":[{"min":"1.26.30.00","playerRenderVtableIndex":17}]}"#);
        let version = c("1.26.33.1");
        let pointer = unsafe { preloader_merge_rules_json(root.as_ptr(), version.as_ptr()) };
        assert!(!pointer.is_null());
        // SAFETY: pointer is a live CString from the function above.
        let merged = unsafe { CStr::from_ptr(pointer) }
            .to_str()
            .unwrap()
            .to_string();
        unsafe { preloader_free_string(pointer) };
        assert!(merged.contains("\"playerRenderVtableIndex\":17"));
    }

    #[test]
    fn no_match_is_null() {
        let root = c(r#"{"rules":[{"min":"1.26.30.00","playerRenderVtableIndex":17}]}"#);
        let version = c("1.20.0");
        assert!(unsafe { preloader_merge_rules_json(root.as_ptr(), version.as_ptr()) }.is_null());
    }

    #[test]
    fn gate_codes_cross_the_abi() {
        let root = c(r#"{"rules":[{"min":"1.26.30.00","playerRenderVtableIndex":17}]}"#);
        let version = c("1.26.33.1");
        assert_eq!(
            preloader_evaluate_gate(root.as_ptr(), version.as_ptr(), 0),
            0
        );
        assert_eq!(
            preloader_evaluate_gate(root.as_ptr(), version.as_ptr(), 1),
            1
        );
        assert_eq!(
            preloader_evaluate_gate(root.as_ptr(), version.as_ptr(), 99),
            -1
        );
    }

    #[test]
    fn entity_seam_reports_incomplete_without_field_offsets() {
        let pack = c(r#"{"version":"x","groups":{"access_chain":[]}}"#);
        let mut out = EntitySeamOffsets::default();
        assert_eq!(
            unsafe { preloader_offsets_entity_seam(pack.as_ptr(), &mut out) },
            1
        );
        assert_eq!(out, EntitySeamOffsets::default());
    }

    #[test]
    fn coverage_crosses_the_abi() {
        let pack = c(r#"{"summary":{"total":3,"found":2,"partial":0,"missing":1}}"#);
        let mut out = PackCoverage::default();
        assert_eq!(
            unsafe { preloader_offsets_coverage(pack.as_ptr(), &mut out) },
            0
        );
        assert_eq!(
            out,
            PackCoverage {
                total: 3,
                found: 2,
                partial: 0,
                missing: 1
            }
        );
    }

    #[test]
    fn budget_handle_reports_and_frees() {
        let handle = preloader_budget_new(60, 0.5, 1.0, 4, 12);
        assert!(!handle.is_null());
        let mut out = BudgetReading::default();
        assert_eq!(
            unsafe { preloader_budget_sample(handle, 16.0, 0, &mut out) },
            0
        );
        assert_eq!(out.resolution_scale, 1.0);
        assert_eq!(out.render_distance, 12);
        assert_eq!(out.effects_allowed, 1);
        // The default window is 30 samples, so one slow frame is not a dip; sustain it.
        for i in 0..40 {
            assert_eq!(
                unsafe { preloader_budget_sample(handle, 40.0, 100 + i * 16, &mut out) },
                0
            );
        }
        assert_eq!(out.effects_allowed, 0);
        assert_eq!(unsafe { preloader_budget_reset(handle) }, 0);
        assert_eq!(
            unsafe { preloader_budget_sample(handle, 16.0, 200, &mut out) },
            0
        );
        assert_eq!(out.effects_allowed, 1);
        unsafe { preloader_budget_free(handle) };
    }

    #[test]
    fn budget_refuses_invalid_bounds() {
        assert!(preloader_budget_new(60, 1.5, 1.0, 4, 12).is_null());
        assert!(preloader_budget_new(60, 0.5, 1.0, 12, 4).is_null());
        assert_eq!(
            unsafe { preloader_budget_sample(std::ptr::null_mut(), 16.0, 0, std::ptr::null_mut()) },
            -1
        );
    }
}
