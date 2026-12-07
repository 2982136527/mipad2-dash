#!/usr/bin/env python3
"""Install files without starting services or changing device settings."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import stat
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def safe_absolute(value, label):
    if not re.fullmatch(r"/[A-Za-z0-9_./+-]+", value) or ".." in Path(value).parts:
        raise ValueError(f"{label} must be a plain absolute path without '..'")
    return Path(value)


def layout(prefix):
    return {
        f"{prefix}/bin/mipad-gpu-dash": ("mipad-gpu-dash", 0o755),
        f"{prefix}/bin/mipad2-dash-doctor": ("scripts/doctor.py", 0o755),
        "/etc/systemd/system/mipad-gpu.service": ("etc/mipad-gpu.service.in", 0o644),
        "/etc/mipad2-dash/config.env": ("etc/mipad2-dash.env.example", 0o600),
        f"{prefix}/share/doc/mipad2-dash/README.md": ("README.md", 0o644),
        f"{prefix}/share/doc/mipad2-dash/COMPATIBILITY.md": ("docs/COMPATIBILITY.md", 0o644),
        f"{prefix}/share/doc/mipad2-dash/SECURITY.md": ("SECURITY.md", 0o644),
        f"{prefix}/share/doc/mipad2-dash/LICENSE": ("LICENSE", 0o644),
    }


def stage_path(destdir, absolute):
    return (destdir / absolute.lstrip("/")) if destdir else Path(absolute)


def verify_path(path):
    """Never follow symlinks in an installation path, including its parents."""
    for item in (path, *path.parents):
        if item.is_symlink():
            raise ValueError("symlink found in installation path; refusing to follow it")
        if item.exists() and item != path and not item.is_dir():
            raise ValueError("installation parent is not a directory")
    if path.exists() and not path.is_file():
        raise ValueError("installation target is not a regular file")


def verify_config_security(path, destdir=None):
    """EnvironmentFile is consumed by a root service, not just the C parser."""
    verify_path(path)
    parent = path.parent
    if parent.exists():
        info = parent.stat()
        if info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o700:
            raise ValueError("configuration directory must be owned by installer user and mode 0700; contents were not changed")
    if path.exists():
        info = path.stat()
        if info.st_uid != os.geteuid() or stat.S_IMODE(info.st_mode) != 0o600:
            raise ValueError("existing configuration must be owned by installer user and mode 0600; contents were not changed")
    for ancestor in parent.parents:
        if ancestor.exists():
            info = ancestor.stat()
            sticky_root = info.st_uid == 0 and bool(info.st_mode & stat.S_ISVTX)
            if (info.st_uid not in (0, os.geteuid()) or (info.st_mode & 0o022 and not sticky_root)):
                raise ValueError("configuration has untrusted writable ancestors")
        if destdir is not None and ancestor == destdir:
            break


def atomic_write(path, data, mode):
    path.parent.mkdir(parents=True, exist_ok=True)
    verify_path(path)
    fd, temporary = tempfile.mkstemp(prefix=".mipad-install-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
            os.fchmod(handle.fileno(), mode)
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def load_payload(prefix):
    payload = {}
    for target, (source, mode) in layout(prefix).items():
        path = ROOT / source
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"required release file missing: {source}; build with make first")
        data = path.read_bytes()
        if source.endswith(".service.in"):
            data = data.replace(b"@PREFIX@", str(prefix).encode())
        if source == "mipad-gpu-dash":
            if len(data) < 20 or data[:6] != b"\x7fELF\x02\x01" or int.from_bytes(data[18:20], "little") != 62:
                raise ValueError("binary is not a Linux x86_64 ELF; build on the target or Linux x86_64")
        payload[target] = (data, mode)
    return payload


def install(prefix, destdir=None, dry_run=False, replace=False):
    payload = load_payload(prefix)
    verify_config_security(stage_path(destdir, "/etc/mipad2-dash/config.env"), destdir)
    manifest_name = f"{prefix}/share/mipad2-dash/install-manifest.json"
    manifest_file = stage_path(destdir, manifest_name)
    verify_path(manifest_file)
    selected = {}
    for target, (data, mode) in payload.items():
        path = stage_path(destdir, target)
        verify_path(path)
        if target == "/etc/mipad2-dash/config.env" and path.exists():
            print("KEEP existing config.env (never overwritten)")
            continue
        if path.exists() and path.read_bytes() != data and not replace:
            raise ValueError("existing installation differs; save a backup, then use --replace explicitly")
        selected[target] = (data, mode)
    if manifest_file.exists() and not replace:
        raise ValueError("installation manifest exists; use --replace for an intentional reinstall")
    for target in selected:
        print(f"{'WOULD INSTALL' if dry_run else 'INSTALL'} {target}")
    if dry_run:
        return
    old = []
    manifest = {"format": 1, "prefix": str(prefix), "files": {}}
    try:
        # Restrict newly-created configuration directories independently of umask.
        config_dir = stage_path(destdir, "/etc/mipad2-dash")
        if not config_dir.exists():
            config_dir.mkdir(parents=True, mode=0o700)
        for target, (data, mode) in selected.items():
            path = stage_path(destdir, target)
            old.append((path, path.read_bytes() if path.exists() else None,
                        stat.S_IMODE(path.stat().st_mode) if path.exists() else None))
            atomic_write(path, data, mode)
        for target in payload:
            if target != "/etc/mipad2-dash/config.env":
                path = stage_path(destdir, target)
                manifest["files"][target] = hashlib.sha256(path.read_bytes()).hexdigest()
        old.append((manifest_file, manifest_file.read_bytes() if manifest_file.exists() else None,
                    stat.S_IMODE(manifest_file.stat().st_mode) if manifest_file.exists() else None))
        atomic_write(manifest_file, (json.dumps(manifest, indent=2) + "\n").encode(), 0o644)
    except Exception:
        for path, data, mode in reversed(old):
            if data is None:
                path.unlink(missing_ok=True)
            else:
                atomic_write(path, data, mode)
        raise
    print("Files installed. No services started/enabled/reloaded; no mixer, driver, framebuffer or charger changes made.")


def uninstall(prefix, destdir=None, dry_run=False):
    manifest_file = stage_path(destdir, f"{prefix}/share/mipad2-dash/install-manifest.json")
    verify_path(manifest_file)
    if not manifest_file.is_file() or manifest_file.stat().st_size > 65536:
        raise ValueError("valid installation manifest required for safe uninstall")
    manifest = json.loads(manifest_file.read_text())
    allowed = set(layout(prefix)) - {"/etc/mipad2-dash/config.env"}
    if manifest.get("format") != 1 or manifest.get("prefix") != str(prefix) or set(manifest.get("files", {})) != allowed:
        raise ValueError("manifest does not match the expected installation layout")
    targets = []
    for target, digest in manifest["files"].items():
        path = stage_path(destdir, target)
        verify_path(path)
        if not path.exists():
            continue
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError("an installed file was modified; back it up and resolve manually before uninstall")
        targets.append(path)
        print(f"{'WOULD REMOVE' if dry_run else 'REMOVE'} {target}")
    if not dry_run:
        for path in targets:
            path.unlink()
        manifest_file.unlink()
    print("Config, state and user data preserved. Stop/disable the service yourself before uninstall; reload systemd afterward.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", default="/usr/local")
    parser.add_argument("--destdir", default="", help="stage files under this empty root; never runs systemctl")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--replace", action="store_true", help="explicitly replace installed program/service files, never config")
    parser.add_argument("--uninstall", action="store_true")
    args = parser.parse_args(argv)
    try:
        prefix = safe_absolute(args.prefix.rstrip("/"), "prefix")
        if str(prefix) in ("/", "/etc", "/var", "/run", "/tmp", "/home", "/root"):
            raise ValueError("prefix must be a dedicated program prefix, normally /usr/local")
        destdir = safe_absolute(args.destdir.rstrip("/"), "destdir") if args.destdir else None
        if destdir and str(destdir) == "/":
            raise ValueError("destdir cannot be the live filesystem root")
        if destdir is None and not args.dry_run:
            if platform.system() != "Linux":
                raise ValueError("live install/uninstall is supported only on Linux; use --destdir for staging")
            if os.geteuid() != 0:
                raise ValueError("live install/uninstall requires root; use --dry-run or --destdir first")
        os.umask(0o077)
        if args.uninstall:
            uninstall(prefix, destdir, args.dry_run)
        else:
            install(prefix, destdir, args.dry_run, args.replace)
    except (OSError, ValueError) as error:
        print(f"install: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
