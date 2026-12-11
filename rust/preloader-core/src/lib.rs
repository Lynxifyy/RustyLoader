//! `preloader-core` — the pure half of the RustyLoader rewrite.
//!
//! The C++ that runs inside `libminecraftpe.so` keeps the parts that cannot leave the process: the
//! JNI entry points, the detours, and the per-frame reads. Everything that is a *decision* — does a
//! rule match this build, which slot does the merged rule carry, did the rule's probe pass, what
//! does the offset pack actually contain — lives here instead, is unit-tested on the host, and is
//! reached through a small C ABI ([`ffi`]).
//!
//! That split is the rewrite's load-bearing rule. A decision made in Rust can be tested without a
//! device and cannot corrupt a render thread; a decision buried in a 3,000-line Android translation
//! unit cannot be either. New policy belongs here, not in the C++.
//!
//! [`rules`] ports `GameHookRuleMerge.hpp` and `RuleProbe.hpp`; [`offsets`] reads the Bedrock
//! offset-extractor pack; [`version`] ports `VersionCompare.hpp`. The C++ copies stay until the
//! bridge is exercised on a device, so this crate is additive, not a big-bang replacement.

pub mod budget;
pub mod ffi;
pub mod offsets;
pub mod rules;
pub mod version;

pub use budget::{step_budget, BudgetConfig, BudgetDecision, BudgetState};
pub use offsets::{EntitySeamOffsets, EntitySeamResolution, OffsetItem, OffsetsPack, PackCoverage};
pub use rules::{evaluate_gate, merge_rule_for_version, FeatureGate, HookFeature};
pub use version::compare_versions;
