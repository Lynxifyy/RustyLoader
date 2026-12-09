//! Port of `include/pl/runtime/VersionCompare.hpp`.
//!
//! The launcher derives a version code like `26.52` from the APK while the rules file writes
//! `1.26.50.00`. Comparing those literally is wrong (`26 > 1`), so a leading `1.` is dropped before
//! the component-wise comparison. Keeping the rule in one tested function is what stops it being
//! re-inlined (and re-broken) in a second call site.

/// Splits a version string into numeric components, ignoring separators and capping each component
/// at `i32::MAX` so an absurd input cannot overflow the accumulator.
pub fn parse_version_parts(value: &str) -> Vec<i32> {
    let mut parts = Vec::new();
    let mut current: i64 = 0;
    let mut in_number = false;
    for ch in value.chars() {
        if let Some(digit) = ch.to_digit(10) {
            current = (current * 10 + i64::from(digit)).min(i64::from(i32::MAX));
            in_number = true;
        } else if in_number {
            parts.push(current as i32);
            current = 0;
            in_number = false;
        }
    }
    if in_number {
        parts.push(current as i32);
    }
    parts
}

/// Version parts with a leading `1.` dropped, so `26.52` and `1.26.50.00` compare in one space.
pub fn normalize_version_parts(value: &str) -> Vec<i32> {
    let mut parts = parse_version_parts(value);
    if parts.first() == Some(&1) {
        parts.remove(0);
    }
    parts
}

/// Component-wise comparison with missing components treated as zero.
pub fn compare_versions(left: &str, right: &str) -> std::cmp::Ordering {
    use std::cmp::Ordering;
    let left = normalize_version_parts(left);
    let right = normalize_version_parts(right);
    let count = left.len().max(right.len());
    for i in 0..count {
        let a = left.get(i).copied().unwrap_or(0);
        let b = right.get(i).copied().unwrap_or(0);
        match a.cmp(&b) {
            Ordering::Equal => {}
            other => return other,
        }
    }
    Ordering::Equal
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cmp::Ordering;

    #[test]
    fn drops_a_leading_one() {
        assert_eq!(compare_versions("26.52", "1.26.50.00"), Ordering::Greater);
        assert_eq!(compare_versions("1.26.50.00", "26.50"), Ordering::Equal);
    }

    #[test]
    fn missing_components_are_zero() {
        assert_eq!(compare_versions("1.26", "1.26.0.0"), Ordering::Equal);
        assert_eq!(compare_versions("1.26.0.1", "1.26"), Ordering::Greater);
    }

    #[test]
    fn channel_suffixes_are_ignored() {
        assert_eq!(
            compare_versions("1.26.60.28-beta", "1.26.60.28"),
            Ordering::Equal
        );
    }

    #[test]
    fn components_do_not_overflow() {
        let huge = "99999999999999999999.1";
        assert_eq!(compare_versions(huge, huge), Ordering::Equal);
    }
}
