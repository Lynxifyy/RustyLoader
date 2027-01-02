#!/usr/bin/env python3
"""Host tests for scripts/check_rtti_names.py.

The checker exists because a wrong length prefix fails closed and silently: the resolver searches
.rodata for the literal, finds nothing and returns 0, so the seam disappears at runtime while the
host suite still passes. A checker that misses that, or that flags prose and unrelated strings, is
worse than none.
"""
from __future__ import annotations

import importlib.util
import pathlib
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent


def load():
    spec = importlib.util.spec_from_file_location(
        "check_rtti_names", ROOT / "scripts" / "check_rtti_names.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_tree(tmp, files):
    tree = pathlib.Path(tmp)
    for name, body in files.items():
        path = tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body, encoding="utf-8")
    return tree


def test_a_correct_literal_passes():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"src/pl/Seam.cpp": 'auto k = "20ClientNetworkHandler";\n'})
        assert load().check(tree) == []


def test_a_short_prefix_is_reported():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"src/pl/Seam.cpp": 'auto k = "19ClientNetworkHandler";\n'})
        problems = load().check(tree)
        assert len(problems) == 1, problems
        assert "19ClientNetworkHandler" in problems[0]
        assert "the name is 20 characters" in problems[0]


def test_a_long_prefix_is_reported():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"include/pl/Seam.hpp": 'auto k = "21ClientNetworkHandler";\n'})
        assert len(load().check(tree)) == 1


def test_tests_directory_is_scanned():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"tests/cosmetics/SeamTest.cpp": 'expect(t == "19ClientNetworkHandler");\n'})
        assert len(load().check(tree)) == 1


def test_comment_only_lines_are_skipped():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"src/pl/Seam.cpp":
                               '// "19ClientNetworkHandler" is absent from the binary.\n'
                               'auto k = "20ClientNetworkHandler";\n'})
        assert load().check(tree) == []


def test_unrelated_strings_are_not_type_names():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"src/pl/Log.cpp":
                               'log("16MB");\nlog("0x1f");\nlog("20AB");\n'})
        assert load().check(tree) == []


def test_non_source_suffixes_are_ignored():
    with tempfile.TemporaryDirectory() as tmp:
        tree = make_tree(tmp, {"src/pl/notes.md": '"19ClientNetworkHandler"\n'})
        assert load().check(tree) == []


def test_the_checked_in_tree_passes():
    assert load().check(ROOT) == [], "the checked-in tree must satisfy its own checker"


def main() -> int:
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    failed = 0
    for test in tests:
        try:
            test()
            print(f"PASS {test.__name__}")
        except Exception as exc:  # noqa: BLE001 - a test harness reports, it does not raise
            failed += 1
            print(f"FAIL {test.__name__}: {exc}")
    print(f"{len(tests) - failed}/{len(tests)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
