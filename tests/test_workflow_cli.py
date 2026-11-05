"""Synthetic CLI/helper checks; never contact the desktop or clipboard."""

import base64
import json
import os
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BINARY = Path(os.environ.get("NIRISNAP_TEST_BUILD_DIR", ROOT / "build")) / "nirisnap"


@unittest.skipUnless(BINARY.is_file(), "nirisnap not built")
class WorkflowCli(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="nirisnap-workflow-")
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        runtime = self.root / "runtime"
        runtime.mkdir(mode=0o700)
        self.env = os.environ | {
            "QT_QPA_PLATFORM": "offscreen",
            "HOME": str(self.root),
            "XDG_RUNTIME_DIR": str(runtime),
            "XDG_CONFIG_HOME": str(self.root / "config"),
            "XDG_DATA_HOME": str(self.root / "data"),
            "XDG_STATE_HOME": str(self.root / "state"),
            "PATH": str(self.root) + os.pathsep + os.environ["PATH"],
            "WORKFLOW_ROOT": str(self.root),
        }
        self.image = self.root / "capture ; $(never-run) é.png"
        self.image.write_bytes(base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jBz8AAAAASUVORK5CYII="
        ))
        self.command("notify-send", """import json, os, sys
from pathlib import Path
root = Path(os.environ['WORKFLOW_ROOT'])
(root / 'notification.json').write_text(json.dumps(sys.argv[1:]))
print(os.environ.get('WORKFLOW_ACTION', ''))
""")
        self.command("xdg-open", """import json, os, sys
from pathlib import Path
(Path(os.environ['WORKFLOW_ROOT']) / 'opened.json').write_text(json.dumps({
    'args': sys.argv[1:], 'shell': os.environ.get('QT_WAYLAND_SHELL_INTEGRATION')}))
""")
        for name in ("niri", "grim", "wl-paste", "wl-copy"):
            self.command(name, """import os, sys
from pathlib import Path
(Path(os.environ['WORKFLOW_ROOT']) / 'forbidden').touch()
sys.exit(64)
""")

    def command(self, name, body):
        path = self.root / name
        path.write_text("#!/usr/bin/env python3\n" + body)
        path.chmod(0o700)

    def cli(self, *args):
        return subprocess.run([str(BINARY), *args], env=self.env,
                              capture_output=True, text=True, timeout=10)

    def test_rejects_invalid_helper_combinations_before_side_effects(self):
        for args in (
            ("--preview=",), ("--recent=",), ("--notify-capture=",),
            ("--recent", "../other"), ("--recent", "a" * 32, "--copy"),
            ("--recent-id", "a" * 32), ("--handoff-monitor", "output"),
            ("--preview", str(self.image), "--save"),
            ("--pin", str(self.image), "--preview", str(self.image)),
            ("--notify-capture", str(self.image), "--capture-region"),
            ("--file", str(self.image), "--handoff-monitor="),
        ):
            with self.subTest(args=args):
                result = self.cli(*args)
                self.assertEqual(result.returncode, 2, result.stderr)
        self.assertFalse((self.root / "forbidden").exists())
        self.assertFalse((self.root / "notification.json").exists())

    def test_notification_open_preserves_argument_and_external_environment(self):
        self.env["WORKFLOW_ACTION"] = "open"
        self.env["QT_WAYLAND_SHELL_INTEGRATION"] = "layer-shell"
        result = self.cli("--notify-capture", str(self.image))
        self.assertEqual(result.returncode, 0, result.stderr)
        deadline = time.monotonic() + 3
        while not (self.root / "opened.json").exists() and time.monotonic() < deadline:
            time.sleep(0.01)
        opened = json.loads((self.root / "opened.json").read_text())
        self.assertEqual(opened["args"], [str(self.image)])
        self.assertIsNone(opened["shell"])
        args = json.loads((self.root / "notification.json").read_text())
        self.assertIn(str(self.image), args)
        self.assertIn("--action=open=Open", args)
        self.assertIn("--action=edit=Edit", args)
        self.assertFalse((self.root / "forbidden").exists())

    def test_notification_ignores_unrecognized_action(self):
        self.env["WORKFLOW_ACTION"] = "open; touch forbidden"
        result = self.cli("--notify-capture", str(self.image))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertFalse((self.root / "opened.json").exists())
        self.assertFalse((self.root / "forbidden").exists())

    def test_missing_recent_fails_without_capturing(self):
        result = self.cli("--recent", "a" * 32)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertFalse((self.root / "forbidden").exists())


if __name__ == "__main__":
    unittest.main()
