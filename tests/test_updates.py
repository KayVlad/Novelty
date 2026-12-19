import fcntl
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import release
import update


class Updates(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.root = self.base / "install with spaces"
        self.root.mkdir()
        self.data = self.root / "bin/data"
        self.data.mkdir(parents=True)
        (self.data / "settings.json").write_text('{"schema":1,"gamesRoot":"untouched"}')
        self.key = self.base / "testing.pem"
        subprocess.run(["openssl", "genpkey", "-algorithm", "Ed25519", "-out", self.key], check=True)
        public = subprocess.check_output(["openssl", "pkey", "-in", self.key, "-pubout"])
        # Sign fixture packages only with an ephemeral test key.
        helper = Path(update.__file__).read_text().replace(update.PUBLIC_KEY.decode(), public.decode())
        self.helper = self.base / "update.py"
        self.helper.write_text(helper)
        key_patch = patch.object(update, "PUBLIC_KEY", public)
        key_patch.start()
        self.addCleanup(key_patch.stop)
        self.build = self.base / "build"
        self.build.mkdir()
        (self.build / "novelty-text-companion.exe").write_bytes(b"fixture")
        self.fixture("0.2.0")
        old = self.base / "old"
        release.package(self.build, old, self.key)
        update.unpack(old / update.ASSET, self.base / "initial")
        (self.base / "initial/share/novelty/update.py").write_text(helper)
        update.install(self.root, self.base / "initial", "v0.2.0")
        self.state = self.root / ".updates"
        self.launcher = self.root / "bin/novelty"
        self.new = self.base / "new"

    def fixture(self, version, fail=False):
        program = self.build / "novelty"
        program.write_text(f"""#!/bin/sh
case "$1" in
--version) echo "Novelty {version}"; exit 0 ;;
--root) test -n "$NOVELTY_TEST_APP_DATA_DIR"; exit $? ;;
esac
if [ "$NOVELTY_UPDATE_TRIAL" = 1 ]; then
    {'exit 5' if fail else 'rm "$PWD/.updates/trial"'}
fi
echo {version}
""")
        program.chmod(0o755)

    def prepare(self, fail=False):
        self.fixture("0.10.0", fail)
        release.package(self.build, self.new, self.key)

    def fetch(self, url, limit):
        if url == update.LATEST:
            return json.dumps({"tag_name": "v0.10.0", "assets": [
                {"name": file.name, "state": "uploaded"} for file in self.new.iterdir()]}).encode()
        return (self.new / url.rsplit("/", 1)[1]).read_bytes()

    def stage(self, **kwargs):
        with patch.object(update, "fetch", self.fetch):
            return update.check(self.root, **kwargs)

    def run_app(self, *args):
        return subprocess.check_output([self.launcher, *args], cwd=self.root, text=True, timeout=10).strip()

    def test_idle_only_and_data_preserved(self):
        self.prepare()
        self.assertEqual(self.stage(), {"ready": "v0.10.0"})
        self.assertEqual(self.run_app("--version"), "Novelty 0.2.0")
        with (self.root / ".use.lock").open() as busy:
            fcntl.flock(busy, fcntl.LOCK_SH)
            self.assertEqual(self.run_app(), "0.2.0")
        self.assertEqual(self.run_app(), "0.10.0")
        self.assertEqual((self.root / "current").resolve().name, "v0.10.0")
        self.assertEqual((self.data / "settings.json").read_text(), '{"schema":1,"gamesRoot":"untouched"}')
        self.assertFalse((self.state / "pending").exists())

    def test_failed_launch_rolls_back(self):
        self.prepare(fail=True)
        self.stage()
        self.assertEqual(self.run_app(), "0.2.0")
        self.assertEqual((self.state / "failed").read_text(), "v0.10.0")
        self.assertFalse(self.stage(now=10**10))

    def test_tampering_and_bad_archive(self):
        self.prepare()
        signature = self.new / (update.MANIFEST + ".sig")
        original = signature.read_bytes()
        signature.write_bytes(bytes(64))
        with self.assertRaisesRegex(ValueError, "signature"):
            self.stage()
        signature.write_bytes(original)
        self.stage(manual=True)
        (self.state / update.ASSET).write_bytes(b"corrupt")
        self.assertEqual(self.run_app(), "0.2.0")
        archive = self.base / "path.tar.gz"
        with tarfile.open(archive, "w:gz") as tar:
            tar.addfile(tarfile.TarInfo("Novelty/bin/data/settings.json"), io.BytesIO())
        with self.assertRaises(ValueError):
            update.unpack(archive, self.base / "bad")

    def test_reject_prerelease_and_downgrade(self):
        for tag, prerelease in (("v0.1.0", False), ("v0.2.0", False), ("v0.3.0", True)):
            data = json.dumps({"tag_name": tag, "prerelease": prerelease}).encode()
            with patch.object(update, "fetch", return_value=data) as fetch:
                self.assertEqual(update.check(self.root, manual=True), {"current": "v0.2.0"})
                self.assertEqual(fetch.call_count, 1)
        self.assertFalse((self.state / "pending").exists())

    def test_interrupted_switch_recovers_before_launch(self):
        self.prepare()
        self.stage()
        candidate = self.root / "releases/v0.10.0"
        update.unpack(self.new / update.ASSET, candidate)
        (self.state / "trial").write_text(json.dumps({"tag": "v0.10.0", "previous": "v0.2.0"}))
        update.switch(self.root, "v0.10.0")
        self.assertEqual(self.run_app(), "0.2.0")
        self.assertFalse((self.state / "trial").exists())

    def test_throttle_and_opt_out(self):
        self.prepare()
        (self.data / "settings.json").write_text('{"autoAppUpdates":false}')
        with patch.object(update, "fetch", side_effect=AssertionError("unexpected network request")):
            self.assertFalse(update.check(self.root))
            (self.data / "settings.json").write_text("{}")
            (self.state / "checked").touch()
            self.assertFalse(update.check(self.root))
        (self.data / "settings.json").write_text('{"autoAppUpdates":false}')
        self.assertTrue(self.stage(manual=True))
        self.assertEqual(self.run_app(), "0.10.0")
