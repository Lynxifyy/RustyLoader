//! `libcaramel_packguard.so` - the JNI shell around the pure `packguard-core` policy.
//!
//! The core owns every decision; this crate only marshals a path and two budget numbers and catches
//! a panic so a malformed archive can never unwind into the launcher's Java frames. A failed
//! inspection is returned as `{"error": "..."}` rather than an exception: the caller treats an
//! unreadable pack as "keep, report the failure" and never blocks a launch on the inspector itself.

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::Path;

use jni::objects::{JClass, JString};
use jni::sys::{jlong, jstring};
use jni::JNIEnv;
use packguard_core::{inspect_path, report_json, DeviceBudget};

#[cfg(target_os = "android")]
const LOG_TAG: &str = "PackGuard";

fn read_string(env: &mut JNIEnv, value: &JString) -> String {
    if value.is_null() {
        return String::new();
    }
    env.get_string(value).map(String::from).unwrap_or_default()
}

fn error_json(message: &str) -> String {
    format!(
        "{{\"error\":{}}}",
        serde_json::to_string(message).unwrap_or_else(|_| "\"inspection failed\"".to_string())
    )
}

fn inspect(path: &str, ram_bytes: i64, heap_bytes: i64) -> String {
    if path.trim().is_empty() {
        return error_json("empty pack path");
    }
    let budget = DeviceBudget {
        ram_bytes: ram_bytes.max(0) as u64,
        heap_bytes: heap_bytes.max(0) as u64,
    };
    match inspect_path(Path::new(path), budget).and_then(|report| report_json(&report)) {
        Ok(json) => json,
        Err(error) => {
            #[cfg(target_os = "android")]
            log::warn!("{LOG_TAG}: {error}");
            error_json(&error)
        }
    }
}

fn to_java(env: &mut JNIEnv, text: String) -> jstring {
    match env.new_string(text) {
        Ok(value) => value.into_raw(),
        Err(_) => std::ptr::null_mut(),
    }
}

#[no_mangle]
pub extern "system" fn Java_org_chimeramc_client_core_packguard_PackGuardNative_nativeInspectPath(
    mut env: JNIEnv,
    _class: JClass,
    path: JString,
    ram_bytes: jlong,
    heap_bytes: jlong,
) -> jstring {
    let path = read_string(&mut env, &path);
    let result = catch_unwind(AssertUnwindSafe(|| inspect(&path, ram_bytes, heap_bytes)))
        .unwrap_or_else(|_| error_json("PackGuard inspection panicked"));
    to_java(&mut env, result)
}

#[no_mangle]
pub extern "system" fn Java_org_chimeramc_client_core_packguard_PackGuardNative_nativeVersion(
    mut env: JNIEnv,
    _class: JClass,
) -> jstring {
    to_java(&mut env, env!("CARGO_PKG_VERSION").to_string())
}

#[no_mangle]
pub extern "system" fn JNI_OnLoad(
    _vm: *mut jni::sys::JavaVM,
    _reserved: *mut std::ffi::c_void,
) -> jni::sys::jint {
    #[cfg(target_os = "android")]
    android_logger::init_once(
        android_logger::Config::default()
            .with_max_level(log::LevelFilter::Warn)
            .with_tag(LOG_TAG),
    );
    jni::sys::JNI_VERSION_1_6
}
