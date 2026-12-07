"""Pure, offline tests; no real devices, network, services or host installs."""
import contextlib
import importlib.util
import io
import os
from pathlib import Path
import stat
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent


def load(name, relative):
    spec = importlib.util.spec_from_file_location(name, ROOT / relative)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


doctor = load("doctor", "scripts/doctor.py")
installer = load("installer", "scripts/install.py")
guard = load("guard", "scripts/check-public.py")


class DoctorTests(unittest.TestCase):
    def test_safe_defaults(self):
        values = doctor.read_config(None, {})
        self.assertTrue(all(values[key] == "0" for key in doctor.BOOL_KEYS))
        self.assertEqual(values["MIPAD_TOUCH_DEVICE"], "")
        self.assertEqual(values["MIPAD_WEATHER_LATITUDE"], "")

    def test_bad_booleans_paths_coordinates(self):
        invalid = [
            {"MIPAD_ENABLE_MICROPHONE": "yes"},
            {"MIPAD_FONT": "relative.ttf"},
            {"MIPAD_STATE_DIR": "/tmp"},
            {"MIPAD_RUNTIME_DIR": "/etc/../run/private"},
            {"MIPAD_RUNTIME_DIR": "/run//private"},
            {"MIPAD_FONT": "/tmp/./font"},
            {"MIPAD_FONT": "/tmp/font/"},
            {"MIPAD_DRM_DEVICE": "/tmp/card0"},
            {"MIPAD_TOUCH_DEVICE": "/tmp/input0"},
            {"MIPAD_FONT": "/tmp/font;id"},
            {"MIPAD_ENABLE_WEATHER": "1"},
            {"MIPAD_WEATHER_LATITUDE": "0"},
            {"MIPAD_WEATHER_LATITUDE": "91", "MIPAD_WEATHER_LONGITUDE": "0"},
            {"MIPAD_WEATHER_LATITUDE": " 1", "MIPAD_WEATHER_LONGITUDE": "0"},
            {"MIPAD_WEATHER_LATITUDE": "1e-9999", "MIPAD_WEATHER_LONGITUDE": "0"},
            {"MIPAD_ENABLE_WEATHER": "1", "MIPAD_WEATHER_LATITUDE": "nan", "MIPAD_WEATHER_LONGITUDE": "0"},
            {"MIPAD_ENABLE_WEATHER": "1", "MIPAD_WEATHER_LATITUDE": "91", "MIPAD_WEATHER_LONGITUDE": "0"},
        ]
        for env in invalid:
            with self.subTest(keys=list(env)), self.assertRaises(ValueError):
                doctor.read_config(None, env)

    def test_config_is_data_never_shell(self):
        with tempfile.TemporaryDirectory() as directory:
            config = Path(directory).resolve() / "config.env"
            marker = config.parent / "executed"
            config.write_text("MIPAD_FONT=$(touch " + str(marker) + ")\n")
            config.chmod(0o600)
            with self.assertRaises(ValueError):
                doctor.read_config(config, {})
            self.assertFalse(marker.exists())
            config.write_text("MIPAD_ENABLE_MICROPHONE=0\nMIPAD_TOUCH_DEVICE=\n")
            self.assertEqual(doctor.read_config(config, {})["MIPAD_ENABLE_MICROPHONE"], "0")

    def test_insecure_config_permissions_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            config = root / "config.env"
            config.write_text("MIPAD_ENABLE_MICROPHONE=0\n")
            config.chmod(0o666)
            with self.assertRaises(ValueError):
                doctor.read_config(config, {})
            config.chmod(0o600)
            root.chmod(0o777)
            try:
                with self.assertRaises(ValueError):
                    doctor.read_config(config, {})
            finally:
                root.chmod(0o700)

    def test_directory_is_not_a_font(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            (root / "font.ttf").mkdir()
            values = doctor.read_config(None, {"MIPAD_FONT": "/font.ttf"})
            report = doctor.Report()
            doctor.check_runtime(report, values, root, system="Linux", machine="x86_64")
            self.assertTrue(any(line.startswith("[FAIL]") and "font" in line for line in report.lines))

    def test_headless_failure_no_external_commands(self):
        with tempfile.TemporaryDirectory() as directory, mock.patch.object(doctor.subprocess, "run", side_effect=AssertionError("no subprocess")):
            report = doctor.Report()
            doctor.check_runtime(report, doctor.read_config(None, {}), Path(directory), system="Linux", machine="x86_64")
            self.assertGreater(report.errors, 0)
            self.assertTrue(any("No network requests" in line for line in report.lines))

    def test_unsupported_os_and_arch(self):
        report = doctor.Report()
        doctor.check_runtime(report, doctor.read_config(None, {}), system="Darwin", machine="arm64")
        self.assertEqual(report.errors, 2)


class InstallerTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name).resolve()
        self.source = self.root / "source"
        self.source.mkdir()
        self.stage = self.root / "stage"
        self.prefix = Path("/usr/local")
        for _, (source, _) in installer.layout(self.prefix).items():
            path = self.source / source
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("fixture " + source + " @PREFIX@\n")
        binary = bytearray(64)
        binary[:6] = b"\x7fELF\x02\x01"
        binary[18:20] = (62).to_bytes(2, "little")
        (self.source / "mipad-gpu-dash").write_bytes(binary)
        self.patch = mock.patch.object(installer, "ROOT", self.source)
        self.patch.start()
        self.output = contextlib.redirect_stdout(io.StringIO())
        self.output.__enter__()

    def tearDown(self):
        self.output.__exit__(None, None, None)
        self.patch.stop()
        self.directory.cleanup()

    def test_dry_run_creates_nothing(self):
        installer.install(self.prefix, self.stage, dry_run=True)
        self.assertFalse(self.stage.exists())

    def test_install_replace_preserve_config_uninstall(self):
        with mock.patch.object(doctor.subprocess, "run", side_effect=AssertionError("no external action")):
            installer.install(self.prefix, self.stage)
            config = self.stage / "etc/mipad2-dash/config.env"
            self.assertEqual(stat.S_IMODE(config.stat().st_mode), 0o600)
            config.write_text("MIPAD_ENABLE_MICROPHONE=0\n# private user config\n")
            original = config.read_bytes()
            installer.install(self.prefix, self.stage, replace=True)
            self.assertEqual(config.read_bytes(), original)
            installer.uninstall(self.prefix, self.stage)
            self.assertEqual(config.read_bytes(), original)
            self.assertFalse((self.stage / "usr/local/bin/mipad-gpu-dash").exists())

    def test_insecure_existing_config_or_directory_refused(self):
        installer.install(self.prefix, self.stage)
        config = self.stage / "etc/mipad2-dash/config.env"
        original = config.read_bytes()
        config.chmod(0o666)
        with self.assertRaises(ValueError):
            installer.install(self.prefix, self.stage, replace=True)
        self.assertEqual(config.read_bytes(), original)
        self.assertEqual(stat.S_IMODE(config.stat().st_mode), 0o666)
        config.chmod(0o600)
        config.parent.chmod(0o777)
        try:
            with self.assertRaises(ValueError):
                installer.install(self.prefix, self.stage, replace=True)
        finally:
            config.parent.chmod(0o700)

    def test_changed_files_require_explicit_replace(self):
        installer.install(self.prefix, self.stage)
        target = self.stage / "usr/local/bin/mipad-gpu-dash"
        target.write_bytes(b"modified")
        with self.assertRaises(ValueError):
            installer.install(self.prefix, self.stage)
        with self.assertRaises(ValueError):
            installer.uninstall(self.prefix, self.stage)
        self.assertEqual(target.read_bytes(), b"modified")

    def test_symlink_escape_refused(self):
        self.stage.mkdir()
        outside = self.root / "outside"
        outside.mkdir()
        (self.stage / "usr").symlink_to(outside, target_is_directory=True)
        with self.assertRaises(ValueError):
            installer.install(self.prefix, self.stage)
        self.assertEqual(list(outside.iterdir()), [])

    def test_invalid_binary_refused(self):
        (self.source / "mipad-gpu-dash").write_bytes(b"not an ELF")
        with self.assertRaises(ValueError):
            installer.install(self.prefix, self.stage)
        self.assertFalse(self.stage.exists())

    def test_failure_rolls_back_written_files(self):
        real = installer.atomic_write
        calls = [0]

        def fail_once(path, data, mode):
            calls[0] += 1
            if calls[0] == 3:
                raise OSError("simulated write failure")
            return real(path, data, mode)

        with mock.patch.object(installer, "atomic_write", side_effect=fail_once):
            with self.assertRaises(OSError):
                installer.install(self.prefix, self.stage)
        self.assertFalse((self.stage / "usr/local/bin/mipad-gpu-dash").exists())
        self.assertFalse((self.stage / "usr/local/bin/mipad2-dash-doctor").exists())
        self.assertFalse((self.stage / "etc/systemd/system/mipad-gpu.service").exists())


class ReleaseGuardTests(unittest.TestCase):
    def test_no_charger_or_legacy_account_execution_in_source(self):
        text = (ROOT / "src/mipad-gpu-dash.c").read_text()
        for forbidden in ("input_current_limit", "charge_limit_update", "SESSDATA", "wget ", "ffmpeg ", "ssh -", "wpa_passphrase"):
            self.assertNotIn(forbidden, text)

    def test_documentation_ip_allowed_private_ip_blocked(self):
        self.assertFalse(guard.findings("docs/test.md", b"203.0.113.10"))
        private = ".".join(("192", "168", "50", "10")).encode()
        self.assertTrue(guard.findings("src/test.c", private))

    def test_secret_is_reported_without_echo(self):
        value = ("gh" + "p_" + "A" * 36).encode()
        results = guard.findings("src/test.c", value)
        self.assertTrue(results)
        self.assertNotIn(value.decode(), repr(results))

    def test_binary_and_private_paths_blocked(self):
        self.assertTrue(guard.findings("screenshots/sample.png", b"\x89PNG\x00"))
        self.assertTrue(guard.findings("keys/private.key", b"example"))
        self.assertTrue(guard.findings(".env", b"example"))


if __name__ == "__main__":
    unittest.main()
