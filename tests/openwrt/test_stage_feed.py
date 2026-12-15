# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Publication checks with synthetic files. The SDK job exercises real signatures."""

import hashlib
import importlib.util
from pathlib import Path
import tempfile
import unittest


script = Path(__file__).resolve().parents[2] / "tools/openwrt/stage-feed.py"
spec = importlib.util.spec_from_file_location("stage_feed", script)
feed = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feed)
PUBLIC = b"fixture public key"
feed.KEY_SHA256 = hashlib.sha256(PUBLIC).hexdigest()
SOURCE = "1" * 40
APP = "luci-app-prplmesh-1.0.0-r1.apk"
LANG = "luci-i18n-prplmesh-fr-1.0.0-r1.apk"


def hashes(root):
    return {p.relative_to(root): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob("*") if p.is_file()}


def manifest(root):
    lines = [f"{value}  {path}\n" for path, value in hashes(root).items() if path.name != "SHA256SUMS"]
    (root / "SHA256SUMS").write_text("".join(sorted(lines)))


def fixture(root, revision=7, version="1.0.0-r1"):
    for arch in feed.ARCHES:
        folder = root / feed.RELEASE / arch
        folder.mkdir(parents=True)
        for name in ("prplmesh", "prplmesh-agent", "prplmesh-controller", "prplmesh-cli"):
            path = folder / f"{name}-6.2.0-r{revision}.apk"
            path.write_text(arch + path.name)
        if version:
            for name in ("luci-app-prplmesh", "luci-i18n-prplmesh-fr"):
                (folder / f"{name}-{version}.apk").write_text(name + version)
        (folder / "packages.adb").write_text(f"{arch} {revision} {version}")
    (root / "prplmesh.pem").write_bytes(PUBLIC)
    manifest(root)
    return root


class StageTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.repo = fixture(self.root / "published", version="")
        self.release = fixture(self.root / "candidate")
        self.notes = self.repo / "NOTICES.txt"
        self.notes.write_text(f"""prplMesh 6.2.0-r7 for OpenWrt {feed.RELEASE}
Sources and build
-----------------

prplMesh fork snapshot
{feed.URL}{'a' * 40}

OpenWrt package recipe
{feed.URL}{'b' * 40}/tools/openwrt

Attribution
-----------
Existing license notices
""")

    def test_initial_publication_and_retry_preserve_native_bytes_and_provenance(self):
        original = self.notes.read_text()
        active = {p: digest for p, digest in hashes(self.repo).items() if p.suffix == ".apk"}
        history = self.repo / feed.RELEASE / feed.ARCHES[0] / "prplmesh-6.2.0-r6.apk"
        history.write_bytes(b"old")
        feed.stage(self.release, self.repo, SOURCE)
        after = hashes(self.repo)
        self.assertEqual(len(active), 8)
        self.assertTrue(active.items() <= after.items())
        self.assertEqual(history.read_bytes(), b"old")
        self.assertEqual(len((self.repo / "SHA256SUMS").read_text().splitlines()), 15)
        self.assertIn(original.split("Attribution")[0], self.notes.read_text())
        self.assertIn(f"{feed.URL}{SOURCE}/applications/luci-app-prplmesh\n", self.notes.read_text())
        # New signatures on identical indexes must not create another commit.
        (self.release / feed.RELEASE / feed.ARCHES[0] / "packages.adb").write_bytes(b"resigned")
        manifest(self.release)
        feed.stage(self.release, self.repo, "2" * 40)
        self.assertEqual(hashes(self.repo), after)

    def test_independent_upgrades_and_rollbacks(self):
        feed.stage(self.release, self.repo, SOURCE)
        native = fixture(self.root / "native", revision=8)
        feed.stage(native, self.repo, "2" * 40)
        self.assertIn(f"{SOURCE}/applications/luci-app-prplmesh", self.notes.read_text())
        self.assertIn(f"{'2' * 40}/tools/openwrt", self.notes.read_text())
        ui = fixture(self.root / "ui", revision=8, version="1.0.0-r10")
        feed.stage(ui, self.repo, "3" * 40)
        self.assertIn(f"{'3' * 40}/applications/luci-app-prplmesh", self.notes.read_text())
        self.assertIn(f"{'2' * 40}/tools/openwrt", self.notes.read_text())
        self.assertEqual(self.notes.read_text().count("/applications/luci-app-prplmesh"), 1)
        self.assertEqual(feed.verify(self.repo)[:2], (8, "1.0.0-r10"))
        for old in (native, fixture(self.root / "stale", revision=7, version="1.0.1-r1")):
            with self.assertRaisesRegex(SystemExit, "downgrade"):
                feed.stage(old, self.repo, SOURCE)

    def test_partial_pairs_and_unexpected_files(self):
        folder = self.release / feed.RELEASE / feed.ARCHES[0]
        (folder / LANG).unlink()
        manifest(self.release)
        with self.assertRaises(SystemExit):
            feed.stage(self.release, self.repo, SOURCE)
        (folder / LANG).write_bytes(b"different")
        manifest(self.release)
        with self.assertRaisesRegex(SystemExit, "Mismatched noarch"):
            feed.stage(self.release, self.repo, SOURCE)
        (folder / "extra").write_bytes(b"extra")
        with self.assertRaisesRegex(SystemExit, "Unexpected files"):
            feed.stage(self.release, self.repo, SOURCE)

    def test_substituted_published_bytes(self):
        feed.stage(self.release, self.repo, SOURCE)
        before = hashes(self.repo)
        for arch in feed.ARCHES:
            (self.release / feed.RELEASE / arch / APP).write_bytes(b"substitution")
        with self.assertRaisesRegex(SystemExit, "Checksum"):
            feed.stage(self.release, self.repo, SOURCE)
        manifest(self.release)
        with self.assertRaisesRegex(SystemExit, "Refusing to replace"):
            feed.stage(self.release, self.repo, SOURCE)
        self.assertEqual(hashes(self.repo), before)


if __name__ == "__main__":
    unittest.main()
