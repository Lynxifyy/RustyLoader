//! Port of `include/pl/runtime/GameHookRuleMerge.hpp` and `include/pl/runtime/RuleProbe.hpp`.
//!
//! The rules file carries one entry per verified build and a running version can match more than
//! one entry. Selecting the *first* match dropped every field it omitted (1.26.33.1 lost its
//! `playerRenderVtableIndex` that way). The merge takes each field from the first matching rule
//! that declares it, so a field only a broader entry carries is still inherited.
//!
//! The gate is the second half: a rule may only turn a feature on when it declares the slot *and*
//! its own probe for that seam resolved. A rule with no `probes` block is a legacy/hand-derived
//! rule whose slot was verified against the builds it names; that shape stays trusted.

use serde_json::{Map, Value};
use std::cmp::Ordering;

use crate::version::compare_versions;

/// Keys whose value is an integer vtable index / slot, resolved first-wins on merge.
pub const RULE_INDEX_KEYS: [&str; 9] = [
    "isShowingMenuVtableIndex",
    "playerRenderVtableIndex",
    "skinCapeVtableIndex",
    "packetReadVtableIndex",
    "particleEngineVtableIndex",
    "textureBindVtableIndex",
    "entityRenderVtableIndex",
    "appPlatformTickVtableIndex",
    "hudScreenUpdateVtableIndex",
];

/// Signature keys carried inside a rule's `sigs` object.
pub const RULE_SIG_KEYS: [&str; 6] = [
    "pauseMenuDtorSig",
    "pauseMenuOpenSig",
    "hudScreenDtorSig",
    "hudScreenOpenSig",
    "isShowingMenuSig",
    "imageLoaderSig",
];

fn non_blank_string<'a>(object: &'a Map<String, Value>, key: &str) -> Option<&'a str> {
    object
        .get(key)
        .and_then(Value::as_str)
        .filter(|value| !value.is_empty())
}

fn is_index_value(value: &Value) -> bool {
    value.is_u64() || value.is_i64()
}

/// True when a rule's `min`/`max` range contains `version`.
pub fn rule_matches_version(rule: &Value, version: &str) -> bool {
    let Some(object) = rule.as_object() else {
        return false;
    };
    let min = object.get("min").and_then(Value::as_str).unwrap_or("");
    let max = object.get("max").and_then(Value::as_str).unwrap_or("");
    if version.is_empty() {
        return min.is_empty() && max.is_empty();
    }
    if !min.is_empty() && compare_versions(version, min) == Ordering::Less {
        return false;
    }
    if !max.is_empty() && compare_versions(version, max) == Ordering::Greater {
        return false;
    }
    true
}

/// Merges every rule matching `version` into one effective rule object.
///
/// Each field is taken from the first matching rule that declares it, so file order still decides
/// which signatures win while a field the first matching rule omits is inherited from a later one.
pub fn merge_rule_for_version(root: &Value, version: &str) -> Option<Value> {
    let rules = root.as_object()?.get("rules")?.as_array()?;
    let mut merged = Map::new();
    let mut merged_sigs = Map::new();
    let mut matched = false;

    for rule in rules {
        if !rule_matches_version(rule, version) {
            continue;
        }
        matched = true;

        let rule_object = rule.as_object()?;
        let sigs = rule_object
            .get("sigs")
            .and_then(Value::as_object)
            .unwrap_or(rule_object);
        for key in RULE_SIG_KEYS {
            if merged_sigs.contains_key(key) {
                continue;
            }
            if let Some(value) = non_blank_string(sigs, key) {
                merged_sigs.insert(key.to_string(), Value::String(value.to_string()));
            }
        }

        for key in RULE_INDEX_KEYS {
            if merged.contains_key(key) {
                continue;
            }
            if let Some(value) = rule_object.get(key) {
                if is_index_value(value) {
                    merged.insert(key.to_string(), value.clone());
                }
            }
        }

        for key in ["min", "max"] {
            if merged.contains_key(key) {
                continue;
            }
            if let Some(value) = rule_object.get(key).and_then(Value::as_str) {
                merged.insert(key.to_string(), Value::String(value.to_string()));
            }
        }

        // The probes block must survive the merge. Dropping it turned a probe-backed rule into a
        // legacy one, which the gate then trusted on the slot index alone.
        if let Some(probes) = rule_object.get("probes").and_then(Value::as_object) {
            let entry = merged
                .entry("probes".to_string())
                .or_insert_with(|| Value::Object(Map::new()));
            if let Some(existing) = entry.as_object_mut() {
                for (key, value) in probes {
                    if !existing.contains_key(key) {
                        existing.insert(key.clone(), value.clone());
                    }
                }
            } else {
                *entry = Value::Object(probes.clone());
            }
        }
    }

    if !matched {
        return None;
    }
    merged.insert("sigs".to_string(), Value::Object(merged_sigs));
    Some(Value::Object(merged))
}

/// A native feature whose enablement a rule can gate.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(u32)]
pub enum HookFeature {
    PlayerRender = 0,
    PacketRead = 1,
    SkinCape = 2,
    TextureBind = 3,
    ParticleEngine = 4,
}

impl HookFeature {
    /// The rule key and probe key for the feature. Both are the same string by construction.
    pub const fn rule_key(self) -> &'static str {
        match self {
            HookFeature::PlayerRender => "playerRenderVtableIndex",
            HookFeature::PacketRead => "packetReadVtableIndex",
            HookFeature::SkinCape => "skinCapeVtableIndex",
            HookFeature::TextureBind => "textureBindVtableIndex",
            HookFeature::ParticleEngine => "particleEngineVtableIndex",
        }
    }

    pub const fn from_u32(value: u32) -> Option<Self> {
        match value {
            0 => Some(HookFeature::PlayerRender),
            1 => Some(HookFeature::PacketRead),
            2 => Some(HookFeature::SkinCape),
            3 => Some(HookFeature::TextureBind),
            4 => Some(HookFeature::ParticleEngine),
            _ => None,
        }
    }
}

/// Why a feature is or is not enabled.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FeatureGate {
    Enabled,
    NoRuleSlot,
    ProbeMissing,
    ProbeUnresolved,
}

impl FeatureGate {
    /// A stable code for the C ABI: 0 enabled, 1 no slot, 2 probe missing, 3 probe unresolved.
    pub const fn code(self) -> i32 {
        match self {
            FeatureGate::Enabled => 0,
            FeatureGate::NoRuleSlot => 1,
            FeatureGate::ProbeMissing => 2,
            FeatureGate::ProbeUnresolved => 3,
        }
    }

    pub const fn label(self) -> &'static str {
        match self {
            FeatureGate::Enabled => "enabled",
            FeatureGate::NoRuleSlot => "no slot in the matching rule",
            FeatureGate::ProbeMissing => "rule carries no probe for this seam",
            FeatureGate::ProbeUnresolved => "rule probe reports the seam did not resolve",
        }
    }
}

fn rule_declares_slot(merged: &Value, feature: HookFeature) -> bool {
    let Some(object) = merged.as_object() else {
        return false;
    };
    object.get(feature.rule_key()).is_some_and(is_index_value)
}

fn rule_probe_resolved(merged: &Value, feature: HookFeature) -> bool {
    let Some(object) = merged.as_object() else {
        return false;
    };
    let Some(probes) = object.get("probes").and_then(Value::as_object) else {
        return false;
    };
    let Some(probe) = probes.get(feature.rule_key()).and_then(Value::as_object) else {
        return false;
    };
    probe.get("resolved").and_then(Value::as_bool) == Some(true)
}

/// The pure gate: enabled when the rule declares the slot and, if the rule carries a probes block,
/// that probe for the seam resolved.
pub fn evaluate_gate(merged: &Value, feature: HookFeature) -> FeatureGate {
    if !rule_declares_slot(merged, feature) {
        return FeatureGate::NoRuleSlot;
    }
    let Some(object) = merged.as_object() else {
        return FeatureGate::NoRuleSlot;
    };
    // No probes block: a legacy/hand-derived rule, whose slot is the whole claim.
    if !object.contains_key("probes") {
        return FeatureGate::Enabled;
    }
    let Some(probes) = object.get("probes").and_then(Value::as_object) else {
        return FeatureGate::ProbeMissing;
    };
    if !probes.contains_key(feature.rule_key()) {
        return FeatureGate::ProbeMissing;
    }
    if !rule_probe_resolved(merged, feature) {
        return FeatureGate::ProbeUnresolved;
    }
    FeatureGate::Enabled
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn rule(min: Option<&str>, max: Option<&str>, render_slot: Option<i64>, menu: bool) -> Value {
        let mut object = Map::new();
        if let Some(min) = min {
            object.insert("min".into(), json!(min));
        }
        if let Some(max) = max {
            object.insert("max".into(), json!(max));
        }
        if menu {
            object.insert("isShowingMenuVtableIndex".into(), json!(151));
        }
        if let Some(slot) = render_slot {
            object.insert("playerRenderVtableIndex".into(), json!(slot));
        }
        object.insert(
            "sigs".into(),
            json!({
                "pauseMenuDtorSig": "AABB",
                "pauseMenuOpenSig": "CCDD",
                "hudScreenDtorSig": "EEFF",
                "hudScreenOpenSig": "1122",
                "isShowingMenuSig": "3344",
            }),
        );
        Value::Object(object)
    }

    fn shipped_shape() -> Value {
        json!({
            "revision": 5,
            "rules": [
                rule(Some("1.26.50.00"), None, Some(17), true),
                rule(Some("1.26.40.00"), None, Some(17), true),
                rule(Some("1.26.30.00"), None, None, false),
                rule(Some("1.21.132"), Some("1.26.39.99"), Some(17), false),
            ],
        })
    }

    #[test]
    fn inherits_a_slot_from_a_later_matching_rule() {
        let merged = merge_rule_for_version(&shipped_shape(), "1.26.33.1").unwrap();
        assert_eq!(merged["playerRenderVtableIndex"], json!(17));
        assert!(!merged
            .as_object()
            .unwrap()
            .contains_key("isShowingMenuVtableIndex"));
        assert_eq!(merged["sigs"]["pauseMenuDtorSig"], json!("AABB"));
        assert_eq!(merged["sigs"]["isShowingMenuSig"], json!("3344"));
    }

    #[test]
    fn compares_the_apk_form_and_the_rules_form_in_one_space() {
        let merged = merge_rule_for_version(&shipped_shape(), "26.52").unwrap();
        assert_eq!(merged["playerRenderVtableIndex"], json!(17));
    }

    #[test]
    fn a_version_below_the_floor_matches_nothing() {
        assert!(merge_rule_for_version(&shipped_shape(), "1.20.0").is_none());
    }

    #[test]
    fn does_not_invent_a_slot() {
        let root = json!({
            "rules": [
                rule(Some("1.26.30.00"), None, None, false),
                rule(Some("1.21.132"), Some("1.26.39.99"), None, false),
            ],
        });
        let merged = merge_rule_for_version(&root, "1.26.33.1").unwrap();
        assert!(!merged
            .as_object()
            .unwrap()
            .contains_key("playerRenderVtableIndex"));
    }

    #[test]
    fn a_probes_block_survives_the_merge_and_gates_the_feature() {
        let mut narrow = rule(Some("1.21.132"), Some("1.26.39.99"), Some(17), false);
        narrow["probes"] = json!({"playerRenderVtableIndex": {"resolved": true}});
        let root = json!({
            "rules": [
                rule(Some("1.26.30.00"), None, Some(17), false),
                narrow,
            ],
        });
        let merged = merge_rule_for_version(&root, "1.26.33.1").unwrap();
        assert_eq!(
            merged["probes"]["playerRenderVtableIndex"]["resolved"],
            json!(true)
        );
        assert_eq!(
            evaluate_gate(&merged, HookFeature::PlayerRender),
            FeatureGate::Enabled
        );

        let failed = json!({
            "rules": [{
                "min": "1.26.30.00",
                "playerRenderVtableIndex": 17,
                "probes": {"playerRenderVtableIndex": {"resolved": false}},
            }],
        });
        let merged = merge_rule_for_version(&failed, "1.26.33.1").unwrap();
        assert_eq!(
            evaluate_gate(&merged, HookFeature::PlayerRender),
            FeatureGate::ProbeUnresolved
        );
    }

    #[test]
    fn every_index_key_survives_the_merge() {
        let mut rich = rule(Some("1.26.30.00"), None, Some(17), true);
        rich["textureBindVtableIndex"] = json!(23);
        rich["entityRenderVtableIndex"] = json!(41);
        rich["appPlatformTickVtableIndex"] = json!(9);
        rich["hudScreenUpdateVtableIndex"] = json!(12);
        rich["probes"] = json!({"textureBindVtableIndex": {"resolved": true}});
        let root = json!({"rules": [rich]});

        let merged = merge_rule_for_version(&root, "1.26.35.1").unwrap();
        assert_eq!(merged["textureBindVtableIndex"], json!(23));
        assert_eq!(merged["entityRenderVtableIndex"], json!(41));
        assert_eq!(merged["appPlatformTickVtableIndex"], json!(9));
        assert_eq!(merged["hudScreenUpdateVtableIndex"], json!(12));
        assert_eq!(
            evaluate_gate(&merged, HookFeature::TextureBind),
            FeatureGate::Enabled
        );
    }

    #[test]
    fn a_legacy_rule_without_probes_is_trusted() {
        let merged = json!({"playerRenderVtableIndex": 17});
        assert_eq!(
            evaluate_gate(&merged, HookFeature::PlayerRender),
            FeatureGate::Enabled
        );
    }

    #[test]
    fn a_probes_block_that_omits_the_seam_fails_closed() {
        let merged = json!({
            "playerRenderVtableIndex": 17,
            "probes": {"textureBindVtableIndex": {"resolved": true}},
        });
        assert_eq!(
            evaluate_gate(&merged, HookFeature::PlayerRender),
            FeatureGate::ProbeMissing
        );
    }

    #[test]
    fn a_missing_slot_is_reported_as_such() {
        let merged = json!({"probes": {}});
        assert_eq!(
            evaluate_gate(&merged, HookFeature::ParticleEngine),
            FeatureGate::NoRuleSlot
        );
    }
}
