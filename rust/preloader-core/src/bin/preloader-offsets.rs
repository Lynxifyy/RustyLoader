//! `preloader-offsets` — inspect and compare Bedrock offset packs, and exercise the rule merge.
//!
//! This is the host-side tool the rewrite needs: it can answer "does this pack carry the entity
//! seam?" and "did any found RVA move between two builds?" without a device, and it can print the
//! merged rule the loader would install. A pack that is missing the entity seam exits non-zero, so
//! a release check cannot mistake "13 class vtables found" for "the culling offsets are present".

use std::env;
use std::fs;
use std::process::ExitCode;

use preloader_core::offsets::OffsetsPack;
use preloader_core::rules::{evaluate_gate, merge_rule_for_version, HookFeature};
use serde_json::Value;

fn usage() -> ExitCode {
    eprintln!(
        "usage:\n  preloader-offsets inspect <pack.json>\n  preloader-offsets entity-seam <pack.json>\n  preloader-offsets diff <before.json> <after.json>\n  preloader-offsets merge-rules <rules.json> <version>\n  preloader-offsets gate <rules.json> <version> <player-render|packet-read|skin-cape|texture-bind|particle-engine>"
    );
    ExitCode::from(2)
}

fn read(path: &str) -> Result<String, ExitCode> {
    fs::read_to_string(path).map_err(|error| {
        eprintln!("{path}: {error}");
        ExitCode::from(1)
    })
}

fn load_pack(path: &str) -> Result<OffsetsPack, ExitCode> {
    let text = read(path)?;
    OffsetsPack::from_json(&text).map_err(|error| {
        eprintln!("{path}: {error}");
        ExitCode::from(1)
    })
}

fn inspect(path: &str) -> ExitCode {
    let pack = match load_pack(path) {
        Ok(pack) => pack,
        Err(code) => return code,
    };
    let coverage = pack.coverage();
    println!("pack:    {}", path);
    println!("version: {}", pack.version);
    if let Some(engine) = &pack.engine_version {
        println!("engine:  {engine}");
    }
    println!(
        "coverage: {}/{} found, {} partial, {} missing",
        coverage.found, coverage.total, coverage.partial, coverage.missing
    );
    for (group, items) in &pack.groups {
        let found = items.iter().filter(|item| item.is_found()).count();
        println!("  {group}: {found}/{} found", items.len());
    }
    let chain = pack.access_chain();
    if !chain.is_empty() {
        println!("access chain:");
        for (name, rva) in chain {
            println!("  {name} @ 0x{rva:x}");
        }
    }
    let seam = pack.entity_seam();
    if seam.is_complete() {
        println!(
            "entity seam: level={:#x} runtime-id={:#x} position={:#x} rotation={:#x}",
            seam.offsets.level_entity_list,
            seam.offsets.entity_runtime_id,
            seam.offsets.entity_position,
            seam.offsets.entity_rotation
        );
    } else {
        println!(
            "entity seam: INCOMPLETE (missing: {})",
            seam.missing.join(", ")
        );
    }
    ExitCode::SUCCESS
}

fn entity_seam(path: &str) -> ExitCode {
    let pack = match load_pack(path) {
        Ok(pack) => pack,
        Err(code) => return code,
    };
    let seam = pack.entity_seam();
    println!(
        "level_entity_list={:#x} entity_runtime_id={:#x} entity_position={:#x} entity_rotation={:#x}",
        seam.offsets.level_entity_list,
        seam.offsets.entity_runtime_id,
        seam.offsets.entity_position,
        seam.offsets.entity_rotation
    );
    if seam.is_complete() {
        ExitCode::SUCCESS
    } else {
        eprintln!("incomplete: {}", seam.missing.join(", "));
        ExitCode::from(1)
    }
}

fn diff(before_path: &str, after_path: &str) -> ExitCode {
    let before = match load_pack(before_path) {
        Ok(pack) => pack,
        Err(code) => return code,
    };
    let after = match load_pack(after_path) {
        Ok(pack) => pack,
        Err(code) => return code,
    };
    let changes = before.diff(&after);
    if changes.is_empty() {
        println!("no found RVA changed");
        return ExitCode::SUCCESS;
    }
    for change in changes {
        let before = change
            .before
            .map(|value| format!("0x{value:x}"))
            .unwrap_or_else(|| "missing".to_string());
        let after = change
            .after
            .map(|value| format!("0x{value:x}"))
            .unwrap_or_else(|| "missing".to_string());
        println!("{}/{}: {before} -> {after}", change.group, change.name);
    }
    ExitCode::SUCCESS
}

fn merge_rules(path: &str, version: &str) -> ExitCode {
    let text = match read(path) {
        Ok(text) => text,
        Err(code) => return code,
    };
    let root: Value = match serde_json::from_str(&text) {
        Ok(value) => value,
        Err(error) => {
            eprintln!("{path}: {error}");
            return ExitCode::from(1);
        }
    };
    match merge_rule_for_version(&root, version) {
        Some(merged) => {
            println!(
                "{}",
                serde_json::to_string_pretty(&merged).unwrap_or_default()
            );
            ExitCode::SUCCESS
        }
        None => {
            eprintln!("no rule matches {version}");
            ExitCode::from(1)
        }
    }
}

fn feature_from_name(name: &str) -> Option<HookFeature> {
    match name {
        "player-render" => Some(HookFeature::PlayerRender),
        "packet-read" => Some(HookFeature::PacketRead),
        "skin-cape" => Some(HookFeature::SkinCape),
        "texture-bind" => Some(HookFeature::TextureBind),
        "particle-engine" => Some(HookFeature::ParticleEngine),
        _ => None,
    }
}

fn gate(path: &str, version: &str, feature: &str) -> ExitCode {
    let Some(feature) = feature_from_name(feature) else {
        eprintln!("unknown feature: {feature}");
        return ExitCode::from(2);
    };
    let text = match read(path) {
        Ok(text) => text,
        Err(code) => return code,
    };
    let root: Value = match serde_json::from_str(&text) {
        Ok(value) => value,
        Err(error) => {
            eprintln!("{path}: {error}");
            return ExitCode::from(1);
        }
    };
    match merge_rule_for_version(&root, version) {
        Some(merged) => {
            let gate = evaluate_gate(&merged, feature);
            println!("{}", gate.label());
            if gate == preloader_core::FeatureGate::Enabled {
                ExitCode::SUCCESS
            } else {
                ExitCode::from(1)
            }
        }
        None => {
            eprintln!("no rule matches {version}");
            ExitCode::from(1)
        }
    }
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    match args.as_slice() {
        [command, path] if command == "inspect" => inspect(path),
        [command, path] if command == "entity-seam" => entity_seam(path),
        [command, before, after] if command == "diff" => diff(before, after),
        [command, path, version] if command == "merge-rules" => merge_rules(path, version),
        [command, path, version, feature] if command == "gate" => gate(path, version, feature),
        _ => usage(),
    }
}
