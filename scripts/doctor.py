#!/usr/bin/env python3
"""Offline, read-only compatibility checks. Does not acquire DRM master."""
from __future__ import annotations

import argparse
import glob
import math
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import sys

PACKAGES = ("libdrm", "egl", "glesv2", "gbm", "freetype2", "libjpeg", "libpng", "zlib")
DEFAULTS = {
    "MIPAD_DRM_DEVICE": "/dev/dri/card0",
    "MIPAD_TOUCH_DEVICE": "",
    "MIPAD_FONT": "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
    "MIPAD_STATE_DIR": "/var/lib/mipad2-dash",
    "MIPAD_RUNTIME_DIR": "/run/mipad2-dash",
    "MIPAD_ENABLE_MICROPHONE": "0",
    "MIPAD_ENABLE_HARDWARE_CONTROL": "0",
    "MIPAD_ENABLE_CONTROL_FIFO": "0",
    "MIPAD_ENABLE_WEATHER": "0",
    "MIPAD_WEATHER_LATITUDE": "",
    "MIPAD_WEATHER_LONGITUDE": "",
}
PATH_KEYS = {key for key in DEFAULTS if key.endswith(("_DEVICE", "_FONT", "_DIR"))}
BOOL_KEYS = {key for key in DEFAULTS if "_ENABLE_" in key}


def read_config(path: Path | None, environ=None):
    """Restricted EnvironmentFile subset; never source or evaluate user data."""
    values = dict(DEFAULTS)
    if path is not None:
        if path.is_symlink() or not path.is_file():
            raise ValueError("config must be a regular file, not a symlink")
        info = path.stat()
        if info.st_uid not in (0, os.geteuid()) or stat.S_IMODE(info.st_mode) != 0o600:
            raise ValueError("config must be owned by root/current user and mode 0600")
        for ancestor in path.absolute().parents:
            info = ancestor.lstat()
            sticky_root = info.st_uid == 0 and bool(info.st_mode & stat.S_ISVTX)
            if (ancestor.is_symlink() or not stat.S_ISDIR(info.st_mode) or
                    info.st_uid not in (0, os.geteuid()) or (info.st_mode & 0o022 and not sticky_root)):
                raise ValueError("config has untrusted or writable ancestor directories")
        if path.stat().st_size > 16384:
            raise ValueError("config is too large")
        for number, line in enumerate(path.read_text().splitlines(), 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if "=" not in line:
                raise ValueError(f"invalid config assignment on line {number}")
            key, value = line.split("=", 1)
            if key not in DEFAULTS:
                raise ValueError(f"unsupported config key on line {number}")
            if any(c in value for c in "\r\n\x00\"'`$\\#") or any(c.isspace() for c in value):
                raise ValueError(f"unsupported config syntax on line {number}")
            values[key] = value
    env = os.environ if environ is None else environ
    for key in DEFAULTS:
        if key in env:
            values[key] = env[key]
    for key in BOOL_KEYS:
        if values[key] not in ("0", "1"):
            raise ValueError(f"{key} must be 0 or 1")
    for key in PATH_KEYS:
        value = values[key]
        if key == "MIPAD_TOUCH_DEVICE" and not value:
            continue
        components = value.split("/")[1:]
        if (not re.fullmatch(r"/[A-Za-z0-9_./:+-]+", value) or
                any(part in ("", ".", "..") for part in components)):
            raise ValueError(f"{key} must be a normalized safe absolute path")
        if len(value) > 240:
            raise ValueError(f"{key} is too long")
    if not values["MIPAD_DRM_DEVICE"].startswith("/dev/dri/"):
        raise ValueError("MIPAD_DRM_DEVICE must be under /dev/dri")
    if values["MIPAD_TOUCH_DEVICE"] and not values["MIPAD_TOUCH_DEVICE"].startswith("/dev/input/"):
        raise ValueError("MIPAD_TOUCH_DEVICE must be under /dev/input")
    for key in ("MIPAD_STATE_DIR", "MIPAD_RUNTIME_DIR"):
        if values[key].rstrip("/") in ("", "/tmp", "/var", "/run", "/var/lib", "/home", "/root", "/etc", "/usr"):
            raise ValueError(f"{key} must name a dedicated private directory")
    if values["MIPAD_STATE_DIR"].rstrip("/") == values["MIPAD_RUNTIME_DIR"].rstrip("/"):
        raise ValueError("state and runtime directories must differ")
    latitude, longitude = values["MIPAD_WEATHER_LATITUDE"], values["MIPAD_WEATHER_LONGITUDE"]
    if bool(latitude) != bool(longitude) or (values["MIPAD_ENABLE_WEATHER"] == "1" and not latitude):
        raise ValueError("weather requires both latitude and longitude")
    if latitude:
        for key, limit in (("MIPAD_WEATHER_LATITUDE", 90), ("MIPAD_WEATHER_LONGITUDE", 180)):
            value = values[key]
            if not re.fullmatch(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?", value):
                raise ValueError(f"{key} must use decimal coordinate notation")
            number = float(value)
            underflow = (number == 0 and any(c in "123456789" for c in value.lower().split("e")[0]))
            if not math.isfinite(number) or abs(number) > limit or underflow or (0 < abs(number) < sys.float_info.min):
                raise ValueError(f"{key} is out of range")
    return values


class Report:
    def __init__(self):
        self.errors = 0
        self.warnings = 0
        self.lines = []

    def add(self, level, message):
        self.errors += level == "FAIL"
        self.warnings += level == "WARN"
        self.lines.append(f"[{level}] {message}")

    def require(self, condition, message):
        self.add("PASS" if condition else "FAIL", message)

    def finish(self):
        for line in self.lines:
            print(line)
        print(f"Static checks: {self.errors} failure(s), {self.warnings} warning(s).")
        return 1 if self.errors else 0


def check_build(report):
    report.require(platform.system() == "Linux", "Linux is required for the DRM application (host-side tests are portable).")
    cc = os.environ.get("CC", "cc")
    pkg = os.environ.get("PKG_CONFIG", "pkg-config")
    report.require(shutil.which(cc) is not None, "C compiler is available (set CC to an executable, not a shell command).")
    report.require(shutil.which("make") is not None, "make is available.")
    if not shutil.which(pkg):
        report.add("FAIL", "pkg-config is required.")
        return
    for package in PACKAGES:
        try:
            result = subprocess.run([pkg, "--exists", package], stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL, timeout=10, check=False)
            report.require(result.returncode == 0, f"Build dependency: {package}.")
        except (OSError, subprocess.TimeoutExpired):
            report.add("FAIL", f"Cannot check build dependency: {package}.")


def check_runtime(report, values, root=Path("/"), system=None, machine=None):
    """root is injected by tests only; no mounted-device operations are performed."""
    def mapped(name):
        return root / name.lstrip("/")

    def readable(name):
        return mapped(name).exists() and os.access(mapped(name), os.R_OK)

    system = platform.system() if system is None else system
    machine = platform.machine() if machine is None else machine
    report.require(system == "Linux", "Runtime requires Linux; macOS and Windows cannot drive Linux DRM/KMS.")
    report.require(machine in ("x86_64", "amd64"), "Supported target profile: x86_64 Mi Pad 2 (not the ARM-based Mi Pad).")
    if system != "Linux":
        return
    dmi = mapped("/sys/class/dmi/id/product_name")
    product = dmi.read_text(errors="replace").lower() if dmi.is_file() else ""
    report.add("PASS" if any(token in product for token in ("mipad", "mi pad", "latte")) else "WARN",
               "Device model matches the experimental Mi Pad 2 profile." if any(token in product for token in ("mipad", "mi pad", "latte")) else
               "Mi Pad 2 model not confirmed; do not assume other devices are supported.")
    device = values["MIPAD_DRM_DEVICE"]
    dev = mapped(device)
    report.require(dev.exists() and stat.S_ISCHR(dev.stat().st_mode), "Configured DRM node exists and is a character device.")
    report.require(dev.exists() and os.access(dev, os.R_OK | os.W_OK), "Current user can access the DRM node (service normally runs as root).")
    card = Path(device).name
    connectors = sorted(mapped("/sys/class/drm").glob(f"{card}-*/status"))
    connected_modes = []
    for status in connectors:
        if status.read_text().strip() == "connected":
            modes = status.with_name("modes")
            connected_modes += modes.read_text().splitlines() if modes.is_file() else []
    report.require(bool(connected_modes), "A connected DRM connector advertises display modes.")
    report.require("1536x2048" in connected_modes, "Physical portrait mode 1536x2048 is advertised (fixed-layout profile).")
    report.add("WARN", "Mode order, DRM master, GBM scanout, EGL/GLES2 and actual rendering require an on-device run; this check does not claim a live graphics probe.")
    if mapped("/run/systemd/system").is_dir():
        report.add("PASS", "systemd is running (required for the supplied service).")
    else:
        report.add("WARN", "systemd is not detected; the service cannot be managed here.")
    report.require(mapped(values["MIPAD_FONT"]).is_file() and readable(values["MIPAD_FONT"]), "Configured font is a readable regular file (Debian package: fonts-wqy-zenhei).")
    touch = values["MIPAD_TOUCH_DEVICE"]
    if touch:
        node = mapped(touch)
        report.require(node.exists() and stat.S_ISCHR(node.stat().st_mode), "Configured touch node is a character device.")
        report.add("WARN", "Touch device identity, evdev ABS axes and range are validated again by the application; use a stable by-path link, not an assumed event number.")
    else:
        report.add("WARN", "Touch input is intentionally disabled; configure MIPAD_TOUCH_DEVICE after identifying the FTSC1000 touchscreen.")
    for key in ("MIPAD_STATE_DIR", "MIPAD_RUNTIME_DIR"):
        directory = mapped(values[key])
        if directory.exists() or directory.is_symlink():
            safe = (not directory.is_symlink() and directory.is_dir() and
                    directory.stat().st_uid == os.geteuid() and stat.S_IMODE(directory.stat().st_mode) == 0o700)
            report.require(safe, f"{key} is mode 0700 and owned by the current service user.")
        else:
            report.add("WARN", f"{key} is not created yet; systemd creates default private directories at service start.")
        ancestors_safe = True
        for ancestor in directory.parents:
            if not ancestor.exists() and not ancestor.is_symlink():
                continue
            info = ancestor.lstat()
            sticky_root = info.st_uid == 0 and bool(info.st_mode & stat.S_ISVTX)
            if (ancestor.is_symlink() or not stat.S_ISDIR(info.st_mode) or
                    info.st_uid not in (0, os.geteuid()) or (info.st_mode & 0o022 and not sticky_root)):
                ancestors_safe = False
                break
        report.require(ancestors_safe, f"{key} has trusted, non-symlink ancestor directories.")
    if glob.glob(str(mapped("/sys/bus/iio/devices/iio:device*"))):
        report.add("WARN", "IIO sensors exist, but sensor numbering/calibration is device-specific; verify on the target.")
    else:
        report.add("WARN", "Optional IIO sensors not detected; rotation/compass/ambient-light data may be unavailable.")
    if values["MIPAD_ENABLE_MICROPHONE"] == "1":
        report.require(shutil.which("arecord") is not None, "Opt-in microphone requires arecord (alsa-utils).")
        report.add("WARN", "Microphone capture is enabled; audio card mapping and mixer routing require manual validation. No recording is made by doctor.")
    if values["MIPAD_ENABLE_WEATHER"] == "1":
        report.require(shutil.which("curl") is not None, "Opt-in weather requires curl and CA certificates.")
        report.add("WARN", "Weather is enabled: configured coordinates will be sent to Open-Meteo when the application runs; doctor makes no request.")
    if values["MIPAD_ENABLE_HARDWARE_CONTROL"] == "1":
        report.add("WARN", "Brightness/audio writes are opted in and are device-specific; this read-only check does not validate them. Charging writes are unavailable.")
    if values["MIPAD_ENABLE_CONTROL_FIFO"] == "1":
        report.add("WARN", "Local control FIFO is opted in; it must remain private to the service user.")
    report.add("PASS", "No network requests, recordings, service changes, fbcon unbinding or hardware writes were performed.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", action="store_true", help="check compilation dependencies only")
    parser.add_argument("--runtime", action="store_true", help="check target runtime requirements (default)")
    parser.add_argument("--config", type=Path, help="read restricted KEY=VALUE config; never executed")
    args = parser.parse_args(argv)
    report = Report()
    if args.build:
        check_build(report)
    if args.runtime or not args.build:
        path = args.config
        default_config = Path("/etc/mipad2-dash/config.env")
        if path is None and default_config.exists():
            path = default_config
        try:
            values = read_config(path)
            check_runtime(report, values)
        except (OSError, ValueError) as error:
            # Values (coordinates/paths) must not be printed on config failure.
            report.add("FAIL", str(error) if isinstance(error, ValueError) else "Cannot read runtime configuration/system files.")
    return report.finish()


if __name__ == "__main__":
    sys.exit(main())
