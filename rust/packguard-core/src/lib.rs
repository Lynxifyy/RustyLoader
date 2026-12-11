//! PackGuard: a fail-closed budget governor for Bedrock resource packs.
//!
//! The engine, not this crate, decodes and uploads a pack's textures. What this crate can do
//! before the engine touches a pack is inspect it: count entries, measure compressed and expanded
//! bytes, parse PNG headers, estimate decoded texture memory (including mipmaps), and refuse a pack
//! whose archive is unsafe or whose texture budget cannot fit the device. That is the part that
//! prevents a malformed or absurd server pack from turning a join into an out-of-memory kill.
//!
//! Every function is a pure decision over bytes and metadata. There is no clock, no global state and
//! no engine call, so the rules are host-tested and the same decision is made on every device.

use std::collections::HashSet;
use std::fs::{self, File};
use std::io::Read;
use std::path::{Component, Path};

use serde::{Deserialize, Serialize};

pub const MIB: u64 = 1024 * 1024;

/// What the launcher knows about the device before it asks for a decision.
#[derive(Clone, Copy, Debug, Default, Serialize, Deserialize)]
pub struct DeviceBudget {
    pub ram_bytes: u64,
    pub heap_bytes: u64,
}

/// The limits derived from a device budget. Public so the launcher can print the same numbers the
/// core used instead of guessing at them in a UI string.
#[derive(Clone, Copy, Debug, Serialize, Deserialize)]
pub struct Limits {
    pub max_entries: usize,
    pub max_expanded_bytes: u64,
    pub max_entry_bytes: u64,
    pub max_compression_ratio: u64,
    pub max_texture_edge: u32,
    pub max_texture_bytes: u64,
    pub per_pack_texture_bytes: u64,
}

impl Limits {
    /// Derives conservative limits from the device's RAM.
    ///
    /// The texture budget is deliberately a fraction of RAM, not of the Java heap: RenderDragon's
    /// texture allocations are native. A 3 GB phone gets a 307 MiB per-pack texture budget and a
    /// 1 GiB hard expanded-size ceiling; a 1 GB phone gets 64 MiB and 256 MiB. Those are ceilings,
    /// not targets - a pack below them is still reported with its real cost.
    pub fn for_budget(budget: DeviceBudget) -> Self {
        let ram = budget.ram_bytes.max(512 * MIB);
        let heap = budget.heap_bytes.max(64 * MIB);
        // Heap matters when it is unusually small for the process (some 32-bit-like configs), so a
        // device that reports a small heap gets the tighter of the two fractions.
        let ram_texture = (ram / 10).clamp(64 * MIB, 512 * MIB);
        let heap_texture = (heap / 2).clamp(32 * MIB, 512 * MIB);
        let per_pack_texture = ram_texture.min(heap_texture);
        Self {
            max_entries: 100_000,
            max_expanded_bytes: (ram / 3).clamp(256 * MIB, 2 * 1024 * MIB),
            max_entry_bytes: (ram / 8).clamp(64 * MIB, 512 * MIB),
            max_compression_ratio: 500,
            max_texture_edge: 4096,
            max_texture_bytes: (ram / 4).clamp(128 * MIB, 1024 * MIB),
            per_pack_texture_bytes: per_pack_texture,
        }
    }
}

/// The only three outcomes a pack can get. `Reduce` is advisory: the launcher keeps the pack but
/// records that it is above the comfortable budget. `Block` is enforced.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Verdict {
    Keep,
    Reduce,
    Block,
}

impl Verdict {
    pub fn as_str(self) -> &'static str {
        match self {
            Verdict::Keep => "keep",
            Verdict::Reduce => "reduce",
            Verdict::Block => "block",
        }
    }
}

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct TextureCost {
    pub path: String,
    pub width: u32,
    pub height: u32,
    pub decoded_bytes: u64,
    pub mipmapped_bytes: u64,
}

#[derive(Clone, Debug, Serialize, Deserialize)]
pub struct Report {
    pub path: String,
    pub kind: String,
    pub verdict: Verdict,
    pub reasons: Vec<String>,
    pub entries: usize,
    pub compressed_bytes: u64,
    pub expanded_bytes: u64,
    pub texture_count: usize,
    pub texture_bytes: u64,
    pub largest_texture_bytes: u64,
    pub largest_texture_edge: u32,
    pub limits: Limits,
    pub textures: Vec<TextureCost>,
}

impl Report {
    fn new(path: &Path, kind: &str, limits: Limits) -> Self {
        Self {
            path: path.to_string_lossy().into_owned(),
            kind: kind.to_string(),
            verdict: Verdict::Keep,
            reasons: Vec::new(),
            entries: 0,
            compressed_bytes: 0,
            expanded_bytes: 0,
            texture_count: 0,
            texture_bytes: 0,
            largest_texture_bytes: 0,
            largest_texture_edge: 0,
            limits,
            textures: Vec::new(),
        }
    }

    fn add_texture(&mut self, cost: TextureCost) {
        self.texture_count += 1;
        self.texture_bytes = self.texture_bytes.saturating_add(cost.mipmapped_bytes);
        self.largest_texture_bytes = self.largest_texture_bytes.max(cost.mipmapped_bytes);
        self.largest_texture_edge = self.largest_texture_edge.max(cost.width.max(cost.height));
        // The full list is useful for a small pack and dangerous for a 30k-texture pack. Keep the
        // ten largest so a diagnostics report is bounded and still points at the real cost.
        self.textures.push(cost);
        if self.textures.len() > 10 {
            self.textures
                .sort_by_key(|a| std::cmp::Reverse(a.mipmapped_bytes));
            self.textures.truncate(10);
        }
    }

    fn finish(&mut self) {
        let mut reasons = std::mem::take(&mut self.reasons);
        let mut verdict = self.verdict;
        fn block(reasons: &mut Vec<String>, verdict: &mut Verdict, reason: String) {
            *verdict = Verdict::Block;
            reasons.push(reason);
        }
        if self.entries > self.limits.max_entries {
            block(
                &mut reasons,
                &mut verdict,
                format!(
                    "{} entries exceeds the {} entry limit",
                    self.entries, self.limits.max_entries
                ),
            );
        }
        if self.expanded_bytes > self.limits.max_expanded_bytes {
            block(
                &mut reasons,
                &mut verdict,
                format!(
                    "expands to {} MiB, above the {} MiB safety ceiling",
                    self.expanded_bytes / MIB,
                    self.limits.max_expanded_bytes / MIB
                ),
            );
        }
        if self.texture_bytes > self.limits.max_texture_bytes {
            block(
                &mut reasons,
                &mut verdict,
                format!(
                    "decoded textures need about {} MiB, above the {} MiB device budget",
                    self.texture_bytes / MIB,
                    self.limits.max_texture_bytes / MIB
                ),
            );
        }
        if self.largest_texture_edge > self.limits.max_texture_edge {
            if verdict != Verdict::Block {
                verdict = Verdict::Reduce;
            }
            reasons.push(format!(
                "a {}px texture exceeds the {}px comfortable edge",
                self.largest_texture_edge, self.limits.max_texture_edge
            ));
        }
        if self.texture_bytes > self.limits.per_pack_texture_bytes {
            if verdict != Verdict::Block {
                verdict = Verdict::Reduce;
            }
            reasons.push(format!(
                "decoded textures need about {} MiB, above the {} MiB per-pack budget",
                self.texture_bytes / MIB,
                self.limits.per_pack_texture_bytes / MIB
            ));
        }
        if self.compressed_bytes > 0 {
            let ratio = self.expanded_bytes / self.compressed_bytes.max(1);
            if ratio > self.limits.max_compression_ratio && self.expanded_bytes > 128 * MIB {
                block(
                    &mut reasons,
                    &mut verdict,
                    format!(
                        "compression ratio {ratio}:1 is suspicious for a {} MiB pack",
                        self.expanded_bytes / MIB
                    ),
                );
            }
        }
        self.verdict = verdict;
        self.reasons = reasons;
    }
}

/// Inspects a pack directory or a `.mcpack`/`.zip` archive.
pub fn inspect_path(path: &Path, budget: DeviceBudget) -> Result<Report, String> {
    let metadata = fs::metadata(path).map_err(|error| format!("{path:?}: {error}"))?;
    if metadata.is_dir() {
        inspect_directory(path, budget)
    } else {
        inspect_archive(path, budget)
    }
}

/// Inspects a ZIP archive without extracting it.
pub fn inspect_archive(path: &Path, budget: DeviceBudget) -> Result<Report, String> {
    let limits = Limits::for_budget(budget);
    let mut report = Report::new(path, "archive", limits);
    let file = File::open(path).map_err(|error| format!("{path:?}: {error}"))?;
    let mut archive = zip::ZipArchive::new(file).map_err(|error| format!("{path:?}: {error}"))?;
    report.entries = archive.len();
    let mut names: HashSet<String> = HashSet::new();
    let mut unsafe_archive = false;

    for index in 0..archive.len() {
        let mut entry = archive
            .by_index(index)
            .map_err(|error| format!("{path:?} entry {index}: {error}"))?;
        let name = entry.name().to_string();
        let normalized = name.replace('\\', "/");
        if !safe_relative_path(&normalized) {
            unsafe_archive = true;
            report
                .reasons
                .push(format!("unsafe archive path: {normalized}"));
        }
        if !names.insert(normalized.to_ascii_lowercase()) {
            unsafe_archive = true;
            report
                .reasons
                .push(format!("duplicate archive path: {normalized}"));
        }
        let size = entry.size();
        let compressed = entry.compressed_size();
        report.expanded_bytes = report.expanded_bytes.saturating_add(size);
        report.compressed_bytes = report.compressed_bytes.saturating_add(compressed);
        if size > limits.max_entry_bytes {
            unsafe_archive = true;
            report.reasons.push(format!(
                "{} expands to {} MiB in one entry",
                normalized,
                size / MIB
            ));
        }
        if !entry.is_dir() && normalized.to_ascii_lowercase().ends_with(".png") {
            let mut header = [0u8; 24];
            if entry.read_exact(&mut header).is_ok() {
                if let Some((width, height)) = png_dimensions(&header) {
                    report.add_texture(texture_cost(&normalized, width, height));
                }
            }
        }
    }

    if unsafe_archive {
        report.verdict = Verdict::Block;
    }
    report.finish();
    Ok(report)
}

/// Inspects an extracted pack directory. Symlinks are skipped rather than followed: a pack must not
/// be able to point the scan at a file outside its own tree.
pub fn inspect_directory(path: &Path, budget: DeviceBudget) -> Result<Report, String> {
    let limits = Limits::for_budget(budget);
    let mut report = Report::new(path, "directory", limits);
    let mut stack = vec![path.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let entries = match fs::read_dir(&dir) {
            Ok(entries) => entries,
            Err(error) => {
                report.reasons.push(format!("{dir:?}: {error}"));
                continue;
            }
        };
        for entry in entries.flatten() {
            let file_type = match entry.file_type() {
                Ok(file_type) => file_type,
                Err(_) => continue,
            };
            if file_type.is_symlink() {
                report
                    .reasons
                    .push(format!("skipped symlink {}", entry.path().display()));
                continue;
            }
            if file_type.is_dir() {
                stack.push(entry.path());
                continue;
            }
            let file_path = entry.path();
            let size = entry.metadata().map(|meta| meta.len()).unwrap_or(0);
            report.entries += 1;
            report.expanded_bytes = report.expanded_bytes.saturating_add(size);
            let name = file_path
                .strip_prefix(path)
                .unwrap_or(&file_path)
                .to_string_lossy()
                .replace('\\', "/");
            if !safe_relative_path(&name) {
                report.reasons.push(format!("unsafe pack path: {name}"));
            }
            if file_path
                .extension()
                .and_then(|ext| ext.to_str())
                .is_some_and(|ext| ext.eq_ignore_ascii_case("png"))
            {
                let mut header = [0u8; 24];
                if let Ok(mut file) = File::open(&file_path) {
                    if file.read_exact(&mut header).is_ok() {
                        if let Some((width, height)) = png_dimensions(&header) {
                            report.add_texture(texture_cost(&name, width, height));
                        }
                    }
                }
            }
        }
    }
    report.compressed_bytes = 0;
    report.finish();
    Ok(report)
}

fn safe_relative_path(name: &str) -> bool {
    if name.is_empty() || name.starts_with('/') || name.starts_with('\\') || name.contains('\0') {
        return false;
    }
    Path::new(name).components().all(|component| {
        !matches!(
            component,
            Component::ParentDir | Component::RootDir | Component::Prefix(_)
        )
    })
}

fn png_dimensions(header: &[u8; 24]) -> Option<(u32, u32)> {
    const SIGNATURE: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a];
    if header[..8] != SIGNATURE || &header[12..16] != b"IHDR" {
        return None;
    }
    let width = u32::from_be_bytes([header[16], header[17], header[18], header[19]]);
    let height = u32::from_be_bytes([header[20], header[21], header[22], header[23]]);
    if width == 0 || height == 0 {
        return None;
    }
    Some((width, height))
}

fn texture_cost(path: &str, width: u32, height: u32) -> TextureCost {
    // Four bytes per pixel is the conservative decoded cost for every colour type Bedrock accepts.
    // Mipmaps add a third again (1 + 1/4 + 1/16 ... = 4/3).
    let pixels = (width as u64).saturating_mul(height as u64);
    let decoded = pixels.saturating_mul(4);
    let mipmapped = decoded.saturating_mul(4) / 3;
    TextureCost {
        path: path.to_string(),
        width,
        height,
        decoded_bytes: decoded,
        mipmapped_bytes: mipmapped,
    }
}

/// Renders a report as the JSON the JNI boundary and the launcher's diagnostics use.
pub fn report_json(report: &Report) -> Result<String, String> {
    serde_json::to_string(report).map_err(|error| error.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn png(width: u32, height: u32) -> Vec<u8> {
        let mut bytes = Vec::new();
        bytes.extend_from_slice(&[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);
        bytes.extend_from_slice(&[0, 0, 0, 13]);
        bytes.extend_from_slice(b"IHDR");
        bytes.extend_from_slice(&width.to_be_bytes());
        bytes.extend_from_slice(&height.to_be_bytes());
        bytes.extend_from_slice(&[8, 6, 0, 0, 0]);
        bytes
    }

    fn budget(ram_mib: u64) -> DeviceBudget {
        DeviceBudget {
            ram_bytes: ram_mib * MIB,
            heap_bytes: 512 * MIB,
        }
    }

    #[test]
    fn png_dimensions_are_read_from_the_header() {
        let bytes = png(1024, 512);
        assert_eq!(
            png_dimensions(bytes[..24].try_into().unwrap()),
            Some((1024, 512))
        );
    }

    #[test]
    fn texture_cost_includes_mipmaps() {
        let cost = texture_cost("textures/ui/test.png", 1024, 1024);
        assert_eq!(cost.decoded_bytes, 4 * 1024 * 1024);
        assert_eq!(cost.mipmapped_bytes, 5_592_405);
    }

    #[test]
    fn a_three_gigabyte_phone_gets_a_conservative_but_usable_budget() {
        let limits = Limits::for_budget(budget(3072));
        assert_eq!(limits.per_pack_texture_bytes, 256 * MIB);
        assert_eq!(limits.max_expanded_bytes, 1024 * MIB);
        assert_eq!(limits.max_texture_bytes, 768 * MIB);
    }

    #[test]
    fn traversal_and_duplicates_are_unsafe() {
        assert!(!safe_relative_path("../escape.png"));
        assert!(!safe_relative_path("/absolute.png"));
        assert!(!safe_relative_path("a/../../b.png"));
        assert!(safe_relative_path("textures/ui/ok.png"));
    }

    #[test]
    fn a_huge_single_texture_is_reduced() {
        let mut report = Report::new(
            Path::new("pack"),
            "directory",
            Limits::for_budget(budget(3072)),
        );
        report.add_texture(texture_cost("huge.png", 8192, 8192));
        report.finish();
        assert_eq!(report.verdict, Verdict::Reduce);
        assert!(report
            .reasons
            .iter()
            .any(|reason| reason.contains("8192px")));
    }

    #[test]
    fn an_oversized_pack_is_blocked() {
        let mut report = Report::new(
            Path::new("pack"),
            "archive",
            Limits::for_budget(budget(1024)),
        );
        report.expanded_bytes = 2 * 1024 * MIB;
        report.finish();
        assert_eq!(report.verdict, Verdict::Block);
    }
}
