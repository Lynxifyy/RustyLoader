#!/usr/bin/env python3
"""Verify every Itanium RTTI literal carries the correct length prefix.

The Itanium ABI stores a type name as its decimal length followed by the name, so the class
ClientNetworkHandler is reached as "20ClientNetworkHandler". A digit that does not match does not
fail loudly: resolveVtableFunction() searches .rodata for the literal byte for byte, finds nothing
and returns 0, so the seam fails closed at runtime while the host suite stays green.

PacketSeam carried "19ClientNetworkHandler" in front of a 20-character name, so the packet
recorder could not install on any build. This check is the one that notices that class of mistake.

Scanned: src/, include/ and tests/. A literal counts as a type name when it is two digits followed
by an uppercase letter and at least four more characters, one of them lowercase, which keeps
"16MB" and "0x1f" out. Comment-only lines are skipped: prose quotes the wrong spelling on purpose.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import sys

TYPE_NAME = re.compile(r'"(\d{2})([A-Z][A-Za-z0-9_]{4,})"')
COMMENT_ONLY = re.compile(r"^\s*(//|/\*|\*|#)")
SCANNED_DIRS = ("src", "include", "tests")
SOURCE_SUFFIXES = {".cpp", ".hpp", ".h", ".cc", ".c"}


def is_type_name(body: str) -> bool:
    """A CamelCase word: a digit-prefixed all-caps abbreviation is a size, not a class."""
    return any(character.islower() for character in body)


def scan_file(path: pathlib.Path) -> list[str]:
    problems = []
    text = path.read_text(encoding="utf-8", errors="replace")
    for number, line in enumerate(text.splitlines(), 1):
        if COMMENT_ONLY.match(line):
            continue
        for digits, body in TYPE_NAME.findall(line):
            if not is_type_name(body):
                continue
            if int(digits) != len(body):
                problems.append(f'{path}:{number}: "{digits}{body}" says {int(digits)}, '
                                f"the name is {len(body)} characters")
    return problems


def check(root: pathlib.Path) -> list[str]:
    root = pathlib.Path(root)
    problems: list[str] = []
    for name in SCANNED_DIRS:
        base = root / name
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if path.is_file() and path.suffix in SOURCE_SUFFIXES:
                problems.extend(scan_file(path))
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", nargs="?", default=pathlib.Path(__file__).resolve().parent.parent)
    args = parser.parse_args()
    problems = check(pathlib.Path(args.root))
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        print(f"{len(problems)} RTTI literal(s) carry a wrong length prefix", file=sys.stderr)
        return 1
    print("RTTI name prefixes agree with their names.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
