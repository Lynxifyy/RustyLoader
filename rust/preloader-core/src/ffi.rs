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
}
