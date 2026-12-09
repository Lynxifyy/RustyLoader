//! Reader for the Bedrock offset-extractor pack (`caramel/offsets_<version>.json`).
//!
//! The extractor is the authority on what a build actually contains. Its pack records every item
//! it looked for and, when it found one, the RVA. This module parses that document without trusting
//! it: an item is "found" only when its status says so *and* its address parses, and the entity-seam
//! offsets the loader needs are resolved only from explicit `field_offset` items. A pack that does
//! not carry them yields four zeros and a list of what is missing — the same fail-closed contract
//! `EntitySeamOffsets` has in C++.
//!
//! The 26.60 pack is the worked example: it finds every class vtable on the access chain and none
//! of the entity-list fields, because those are not recorded in a stripped library. The CLI reports
//! that honestly instead of guessing.

use serde::Deserialize;
use std::collections::BTreeMap;

#[derive(Debug, Clone, Deserialize, Default)]
pub struct OffsetItem {
    #[serde(default)]
    pub name: String,
    #[serde(default)]
    pub kind: String,
    #[serde(default)]
    pub status: String,
    #[serde(default)]
    pub rva: Option<String>,
    #[serde(default)]
    pub file_offset: Option<String>,
    /// A struct-field offset, when the extractor emits one. Distinct from `rva` so a vtable
    /// address can never be mistaken for a field offset.
    #[serde(default)]
    pub offset: Option<String>,
    #[serde(default)]
    pub matched: Option<String>,
    #[serde(default)]
    pub why: Option<String>,
    #[serde(default)]
    pub evidence: Option<String>,
    #[serde(default)]
    pub confidence: Option<String>,
}

impl OffsetItem {
    pub fn is_found(&self) -> bool {
        self.status == "found"
    }

    /// The item's RVA, or `None` when it is missing or not a hex address.
    pub fn rva_address(&self) -> Option<u64> {
        self.rva.as_deref().and_then(parse_hex)
    }

    /// The item's struct-field offset, or `None`.
    ///
    /// Only an item the extractor classified as `field_offset` can answer. A vtable's `rva` is a
    /// code/data address, not a member offset, and letting it answer here is how a vtable address
    /// would be mistaken for `Actor+0x230`.
    pub fn field_offset(&self) -> Option<u32> {
        if self.kind != "field_offset" {
            return None;
        }
        let raw = self.offset.as_deref().or(self.rva.as_deref())?;
        let value = parse_hex(raw)?;
        u32::try_from(value).ok()
    }
}

#[derive(Debug, Clone, Deserialize, Default)]
pub struct PackSummary {
    #[serde(default)]
    pub total: u32,
    #[serde(default)]
    pub found: u32,
    #[serde(default)]
    pub partial: u32,
    #[serde(default)]
    pub missing: u32,
}

#[derive(Debug, Clone, Deserialize, Default)]
pub struct OffsetsPack {
    #[serde(default)]
    pub version: String,
    #[serde(default, rename = "engineVersion")]
    pub engine_version: Option<String>,
    #[serde(default)]
    pub groups: BTreeMap<String, Vec<OffsetItem>>,
    #[serde(default)]
    pub summary: Option<PackSummary>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(C)]
pub struct PackCoverage {
    pub total: u32,
    pub found: u32,
    pub partial: u32,
    pub missing: u32,
}

/// The four struct-field offsets the real entity/particle culling needs.
///
/// Zero means "not known for this build", which is why the loader refuses to run the culling pass
/// until every field is non-zero. It is a real sentinel: no Minecraft build places an entity list
/// at offset 0 of its owning object.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct EntitySeamOffsets {
    pub level_entity_list: u32,
    pub entity_runtime_id: u32,
    pub entity_position: u32,
    pub entity_rotation: u32,
}

impl EntitySeamOffsets {
    pub fn is_complete(&self) -> bool {
        self.level_entity_list != 0
            && self.entity_runtime_id != 0
            && self.entity_position != 0
            && self.entity_rotation != 0
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EntitySeamResolution {
    pub offsets: EntitySeamOffsets,
    /// The names the pack did not carry. Empty exactly when `offsets.is_complete()`.
    pub missing: Vec<String>,
}

impl EntitySeamResolution {
    pub fn is_complete(&self) -> bool {
        self.missing.is_empty() && self.offsets.is_complete()
    }
}

/// One changed item between two packs, for the build-to-build diff.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct OffsetDiff {
    pub group: String,
    pub name: String,
    pub before: Option<u64>,
    pub after: Option<u64>,
}

impl OffsetsPack {
    pub fn from_json(text: &str) -> Result<Self, serde_json::Error> {
        serde_json::from_str(text)
    }

    pub fn items(&self) -> impl Iterator<Item = (&str, &OffsetItem)> {
        self.groups
            .iter()
            .flat_map(|(group, items)| items.iter().map(move |item| (group.as_str(), item)))
    }

    pub fn coverage(&self) -> PackCoverage {
        if let Some(summary) = &self.summary {
            return PackCoverage {
                total: summary.total,
                found: summary.found,
                partial: summary.partial,
                missing: summary.missing,
            };
        }
        let mut coverage = PackCoverage::default();
        for (_, item) in self.items() {
            coverage.total += 1;
            match item.status.as_str() {
                "found" => coverage.found += 1,
                "partial" => coverage.partial += 1,
                _ => coverage.missing += 1,
            }
        }
        coverage
    }

    /// The RVA of a found class vtable in `group`, by its RTTI name.
    pub fn class_vtable(&self, group: &str, name: &str) -> Option<u64> {
        self.groups.get(group)?.iter().find_map(|item| {
            (item.is_found() && item.kind == "class_vtable" && item.name == name)
                .then(|| item.rva_address())
                .flatten()
        })
    }

    /// Every found class vtable in the access chain, as `(name, rva)`.
    pub fn access_chain(&self) -> Vec<(&str, u64)> {
        self.groups
            .get("access_chain")
            .map(|items| {
                items
                    .iter()
                    .filter(|item| item.is_found() && item.kind == "class_vtable")
                    .filter_map(|item| item.rva_address().map(|rva| (item.name.as_str(), rva)))
                    .collect()
            })
            .unwrap_or_default()
    }

    /// Resolves the four entity-seam offsets from explicit `field_offset` items.
    pub fn entity_seam(&self) -> EntitySeamResolution {
        let wanted: [(&str, &[&str]); 4] = [
            (
                "level_entity_list",
                &[
                    "levelEntityListOffset",
                    "Level::entityList",
                    "Level::mEntities",
                ],
            ),
            (
                "entity_runtime_id",
                &[
                    "entityRuntimeIdOffset",
                    "Entity::mRuntimeId",
                    "Actor::mRuntimeId",
                ],
            ),
            (
                "entity_position",
                &[
                    "entityPositionOffset",
                    "Entity::mPosition",
                    "Actor::mPosition",
                ],
            ),
            (
                "entity_rotation",
                &[
                    "entityRotationOffset",
                    "Entity::mRotation",
                    "Actor::mRotation",
                ],
            ),
        ];

        let mut offsets = EntitySeamOffsets::default();
        let mut missing = Vec::new();
        for (label, names) in wanted {
            let found = self.items().find_map(|(_, item)| {
                (item.kind == "field_offset"
                    && item.is_found()
                    && names.iter().any(|name| item.name == *name))
                .then(|| item.field_offset())
                .flatten()
            });
            match found {
                Some(value) => match label {
                    "level_entity_list" => offsets.level_entity_list = value,
                    "entity_runtime_id" => offsets.entity_runtime_id = value,
                    "entity_position" => offsets.entity_position = value,
                    _ => offsets.entity_rotation = value,
                },
                None => missing.push(label.to_string()),
            }
        }
        EntitySeamResolution { offsets, missing }
    }

    /// Items whose found RVA changed between two packs.
    pub fn diff(&self, other: &OffsetsPack) -> Vec<OffsetDiff> {
        let mut changes = Vec::new();
        for (group, items) in &self.groups {
            for item in items {
                let Some(before) = item.rva_address() else {
                    continue;
                };
                let after = other
                    .groups
                    .get(group)
                    .and_then(|candidates| {
                        candidates
                            .iter()
                            .find(|candidate| candidate.name == item.name)
                    })
                    .and_then(OffsetItem::rva_address);
                if after != Some(before) {
                    changes.push(OffsetDiff {
                        group: group.clone(),
                        name: item.name.clone(),
                        before: Some(before),
                        after,
                    });
                }
            }
        }
        changes
    }
}

/// Parses a `0x`-prefixed address, or a bare hexadecimal value.
pub fn parse_hex(value: &str) -> Option<u64> {
    let value = value.trim();
    let value = value
        .strip_prefix("0x")
        .or_else(|| value.strip_prefix("0X"))
        .unwrap_or(value);
    u64::from_str_radix(value, 16)
        .ok()
        .or_else(|| value.parse::<u64>().ok())
}

#[cfg(test)]
mod tests {
    use super::*;

    const FIXTURE: &str = r#"{
      "version": "26.60",
      "engineVersion": "1.0.12",
      "summary": {"total": 3, "found": 2, "partial": 0, "missing": 1},
      "groups": {
        "access_chain": [
          {"name": "MinecraftGame", "kind": "class_vtable", "status": "found", "rva": "0x1389f8a8"},
          {"name": "ClientInstance", "kind": "class_vtable", "status": "found", "rva": "0x1388fe60"},
          {"name": "ClientInstance::getLocalPlayer", "kind": "function", "status": "missing"}
        ]
      }
    }"#;

    #[test]
    fn reads_the_access_chain_and_coverage() {
        let pack = OffsetsPack::from_json(FIXTURE).unwrap();
        assert_eq!(pack.version, "26.60");
        assert_eq!(pack.engine_version.as_deref(), Some("1.0.12"));
        assert_eq!(
            pack.coverage(),
            PackCoverage {
                total: 3,
                found: 2,
                partial: 0,
                missing: 1
            }
        );
        assert_eq!(
            pack.class_vtable("access_chain", "ClientInstance"),
            Some(0x1388fe60)
        );
        assert_eq!(pack.access_chain().len(), 2);
    }

    #[test]
    fn entity_seam_is_fail_closed_without_field_offsets() {
        let pack = OffsetsPack::from_json(FIXTURE).unwrap();
        let seam = pack.entity_seam();
        assert!(!seam.is_complete());
        assert_eq!(seam.offsets, EntitySeamOffsets::default());
        assert_eq!(seam.missing.len(), 4);
    }

    #[test]
    fn entity_seam_reads_explicit_field_offsets() {
        let text = r#"{
          "version": "test",
          "groups": {
            "entity_list": [
              {"name": "levelEntityListOffset", "kind": "field_offset", "status": "found", "offset": "0x1a0"},
              {"name": "entityRuntimeIdOffset", "kind": "field_offset", "status": "found", "offset": "0x1b8"},
              {"name": "entityPositionOffset", "kind": "field_offset", "status": "found", "offset": "0x230"},
              {"name": "entityRotationOffset", "kind": "field_offset", "status": "found", "offset": "0x238"}
            ]
          }
        }"#;
        let pack = OffsetsPack::from_json(text).unwrap();
        let seam = pack.entity_seam();
        assert!(seam.is_complete());
        assert_eq!(
            seam.offsets,
            EntitySeamOffsets {
                level_entity_list: 0x1a0,
                entity_runtime_id: 0x1b8,
                entity_position: 0x230,
                entity_rotation: 0x238,
            }
        );
    }

    #[test]
    fn a_vtable_address_is_never_a_field_offset() {
        let pack = OffsetsPack::from_json(FIXTURE).unwrap();
        let item = &pack.groups["access_chain"][0];
        assert_eq!(item.rva_address(), Some(0x1389f8a8));
        assert_eq!(item.field_offset(), None);
    }

    #[test]
    fn diff_reports_a_moved_item_and_a_dropped_one() {
        let before = OffsetsPack::from_json(FIXTURE).unwrap();
        let after = OffsetsPack::from_json(
            r#"{"version":"next","groups":{"access_chain":[
              {"name":"MinecraftGame","kind":"class_vtable","status":"found","rva":"0x13900000"},
              {"name":"ClientInstance","kind":"class_vtable","status":"missing"}
            ]}}"#,
        )
        .unwrap();
        let changes = before.diff(&after);
        assert!(changes
            .iter()
            .any(|change| change.name == "MinecraftGame" && change.after == Some(0x13900000)));
        assert!(changes
            .iter()
            .any(|change| change.name == "ClientInstance" && change.after.is_none()));
    }

    #[test]
    fn parses_hex_and_decimal() {
        assert_eq!(parse_hex("0x230"), Some(0x230));
        assert_eq!(parse_hex("230"), Some(0x230));
        assert_eq!(parse_hex("nope"), None);
    }
}
