#!/usr/bin/env python3
"""Conservative release allowlist/secret checks. Reports locations, never values.

This is a regression guard, not proof that a repository contains no secrets.
--git scans staged blobs rather than possibly different working files.
"""
from __future__ import annotations

import argparse
import ipaddress
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
TOP_FILES = {".gitignore", "Makefile", "README.md", "LICENSE", "SECURITY.md", "CONTRIBUTING.md", "THIRD_PARTY.md", "CMakeLists.txt"}
ALLOWED_NAMES = {"CMakeLists.txt", "foot.ini", "config", "config.ini", "preflight", ".gitignore"}
IMAGE_SUFFIXES = {".png", ".jpg", ".jpeg", ".webp", ".svg"}
DIRECTORIES = {"src", "tests", "scripts", "docs", "etc", ".github", "desktop"}
SUFFIXES = {".c", ".h", ".py", ".md", ".yml", ".yaml", ".example", ".in", ".qml", ".cpp", ".hpp", ".ini", ".conf", ".css", ".theme", ".timer", ".service"}
IGNORED = {".git", ".build", "__pycache__"}
BLOCKED_PARTS = {"screenshots", "drivers", "keys", "local", "perf-results", ".env", "config.env"}
PATTERNS = [
    ("private key", re.compile(r"-----BEGIN (?:RSA |EC |OPENSSH )?PRIVATE" + r" KEY-----")),
    ("GitHub credential", re.compile(r"(?:gh[pousr]_" + r"[A-Za-z0-9]{20,}|github_pat_" + r"[A-Za-z0-9_]{30,})")),
    ("cloud credential", re.compile(r"AKIA" + r"[A-Z0-9]{16}")),
    ("credential assignment", re.compile(r"(?i)(?:password|passwd|access_token|api_key|secret_key)\s*[:=]\s*['\"][^'\"\s]{8,}['\"]")),
    ("personal home path", re.compile(r"/(?:Users|home)/[A-Za-z0-9_.-]+/")),
    ("email address", re.compile(r"[A-Za-z0-9_.+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}")),
    ("MAC address", re.compile(r"(?i)\b(?:[0-9a-f]{2}:){5}[0-9a-f]{2}\b")),
]
IPV4 = re.compile(r"(?<![\w.])(?:\d{1,3}\.){3}\d{1,3}(?![\w.])")


def findings(name, data):
    problems = []
    path = Path(name)
    if (path.parts[0] not in DIRECTORIES and name not in TOP_FILES) or any(part in BLOCKED_PARTS for part in path.parts):
        problems.append((name, 0, "not in release path allowlist"))
    is_asset = path.suffix.lower() in IMAGE_SUFFIXES and path.parts[:2] == ("desktop", "assets")
    if path.suffix.lower() in IMAGE_SUFFIXES and not is_asset:
        problems.append((name, 0, "image outside desktop/assets"))
    if not is_asset and name not in TOP_FILES and path.name not in ALLOWED_NAMES and path.suffix not in SUFFIXES and "." in path.name:
        problems.append((name, 0, "not an allowed source/document type"))
    if is_asset:
        return problems
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        return problems + [(name, 0, "non-text file excluded from first release")]
    if b"\x00" in data or len(data) > 1024 * 1024:
        problems.append((name, 0, "binary or oversized release file"))
    for number, line in enumerate(text.splitlines(), 1):
        for label, pattern in PATTERNS:
            if pattern.search(line):
                problems.append((name, number, label))
        for match in IPV4.finditer(line):
            try:
                address = ipaddress.ip_address(match.group())
            except ValueError:
                continue
            docs = any(address in ipaddress.ip_network(network) for network in ("192.0.2.0/24", "198.51.100.0/24", "203.0.113.0/24"))
            if not (address.is_loopback or address.is_unspecified or docs):
                problems.append((name, number, "non-documentation IP address"))
    return problems


def read_files(staged=False):
    if staged:
        result = subprocess.run(["git", "ls-files", "-z", "--stage"], cwd=ROOT, check=True, stdout=subprocess.PIPE)
        for entry in result.stdout.split(b"\x00"):
            if not entry:
                continue
            metadata, name = entry.split(b"\t", 1)
            mode, blob, stage = metadata.split()
            name = name.decode("utf-8")
            if mode not in (b"100644", b"100755") or stage != b"0":
                raise ValueError("release index contains symlink, submodule or unresolved file")
            data = subprocess.run(["git", "cat-file", "blob", blob.decode()], cwd=ROOT, check=True, stdout=subprocess.PIPE).stdout
            yield name, data
    else:
        for path in sorted(ROOT.rglob("*")):
            relative = path.relative_to(ROOT)
            if any(part in IGNORED for part in relative.parts) or relative.as_posix() == "mipad-gpu-dash":
                continue
            if path.is_symlink():
                raise ValueError("release tree contains a symlink")
            if path.is_file():
                yield relative.as_posix(), path.read_bytes()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--git", action="store_true", help="scan staged Git blobs, not working files")
    args = parser.parse_args(argv)
    try:
        files = list(read_files(args.git))
        if not files:
            raise ValueError("no release files found")
        problems = [problem for name, data in files for problem in findings(name, data)]
    except (OSError, ValueError, subprocess.SubprocessError):
        print("FAIL: cannot enumerate a plain-text release tree safely.")
        return 1
    for name, line, reason in problems:
        print(f"FAIL {name}:{line}: {reason} (value suppressed)")
    if problems:
        print(f"Release guard failed: {len(problems)} finding(s).")
        return 1
    print(f"Release guard passed: {len(files)} text files; no original history, screenshots, driver, local config or key files selected.")
    print("Automated pattern checks supplement, but do not replace, manual review of code and Git metadata.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
