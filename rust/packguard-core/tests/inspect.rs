use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};

use packguard_core::{inspect_archive, inspect_directory, DeviceBudget, Verdict, MIB};
use zip::write::SimpleFileOptions;

fn temp_dir(name: &str) -> PathBuf {
    let mut path = std::env::temp_dir();
    path.push(format!("packguard-{name}-{}", std::process::id()));
    let _ = fs::remove_dir_all(&path);
    fs::create_dir_all(&path).unwrap();
    path
}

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

fn budget() -> DeviceBudget {
    DeviceBudget {
        ram_bytes: 3 * 1024 * MIB,
        heap_bytes: 512 * MIB,
    }
}

fn write_zip(path: &Path, entries: &[(&str, &[u8])]) {
    let file = fs::File::create(path).unwrap();
    let mut zip = zip::ZipWriter::new(file);
    let options = SimpleFileOptions::default();
    for (name, bytes) in entries {
        zip.start_file(*name, options).unwrap();
        zip.write_all(bytes).unwrap();
    }
    zip.finish().unwrap();
}

#[test]
fn a_directory_pack_reports_real_texture_cost() {
    let root = temp_dir("dir");
    fs::create_dir_all(root.join("textures/ui")).unwrap();
    fs::write(root.join("textures/ui/one.png"), png(1024, 1024)).unwrap();
    let report = inspect_directory(&root, budget()).unwrap();
    assert_eq!(report.texture_count, 1);
    assert_eq!(report.largest_texture_edge, 1024);
    assert_eq!(report.verdict, Verdict::Keep);
    assert!(report.texture_bytes > 5 * MIB);
    let _ = fs::remove_dir_all(root);
}

#[test]
fn a_zip_pack_is_read_without_extracting_it() {
    let root = temp_dir("zip");
    let path = root.join("pack.mcpack");
    write_zip(
        &path,
        &[
            ("manifest.json", br#"{"format_version":2}"#),
            ("textures/ui/one.png", &png(2048, 2048)),
        ],
    );
    let report = inspect_archive(&path, budget()).unwrap();
    assert_eq!(report.kind, "archive");
    assert_eq!(report.entries, 2);
    assert_eq!(report.texture_count, 1);
    assert_eq!(report.largest_texture_edge, 2048);
    let _ = fs::remove_dir_all(root);
}

#[test]
fn a_zip_with_a_parent_path_is_blocked() {
    let root = temp_dir("traversal");
    let path = root.join("evil.mcpack");
    write_zip(&path, &[("../outside.png", &png(8, 8))]);
    let report = inspect_archive(&path, budget()).unwrap();
    assert_eq!(report.verdict, Verdict::Block);
    assert!(report
        .reasons
        .iter()
        .any(|reason| reason.contains("unsafe archive path")));
    let _ = fs::remove_dir_all(root);
}

#[test]
fn an_8k_texture_is_reduced_not_blocked() {
    let root = temp_dir("edge");
    let path = root.join("big.mcpack");
    write_zip(&path, &[("textures/ui/big.png", &png(8192, 8192))]);
    let report = inspect_archive(&path, budget()).unwrap();
    assert_eq!(report.verdict, Verdict::Reduce);
    assert!(report
        .reasons
        .iter()
        .any(|reason| reason.contains("8192px")));
    let _ = fs::remove_dir_all(root);
}
