# SPDX-License-Identifier: GPL-3.0-or-later
"""The build version (toolkit/version.py): the release tag at a release
commit, else a development build. Plain git in a scratch repository; no
toolchain or Apple inputs needed."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from toolkit import version  # noqa: E402


@unittest.skipUnless(shutil.which("git"), "git not found")
class Version(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.git("init", "-q")
        (self.root / "src").mkdir()
        (self.root / "firmware").mkdir()
        self.commit("src/a.c", "1")

    def git(self, *args):
        return subprocess.run(["git", "-C", str(self.root), "-c", "user.name=t",
                               "-c", "user.email=t@t", "-c", "commit.gpgsign=false",
                               "-c", "tag.gpgsign=false", *args],
                              check=True, capture_output=True, text=True).stdout.strip()

    def commit(self, path, text):
        (self.root / path).write_text(text)
        self.git("add", path)
        self.git("commit", "-q", "-m", path)
        return self.git("rev-parse", "--short=7", "HEAD")

    def version(self):
        return version.git_version(self.root)

    def test_no_release_yet(self):
        head = self.git("rev-parse", "--short=7", "HEAD")
        self.git("tag", "v0.1")  # not vMAJOR.MINOR.PATCH: not a release
        self.assertEqual(self.version(), f"v0.0.1+dev-{head}")

    def test_release_tag_is_the_version(self):
        self.git("tag", "-a", "v0.2.0", "-m", "v0.2.0")
        self.assertEqual(self.version(), "v0.2.0")
        self.git("tag", "v0.1.1")  # an older tag on the same commit
        self.assertEqual(self.version(), "v0.2.0")
        # Outside the build inputs, uncommitted changes leave it a release.
        (self.root / "README.md").write_text("docs")
        self.assertEqual(self.version(), "v0.2.0")
        # So do the goldens.
        (self.root / "firmware" / "goldens.json").write_text("{}")
        self.assertEqual(self.version(), "v0.2.0")

    def test_development_builds(self):
        self.git("tag", "v0.2.0")
        head = self.commit("README.md", "docs")  # any commit after the tag
        self.assertEqual(self.version(), f"v0.2.1+dev-{head}")
        head = self.commit("src/a.c", "2")
        self.assertEqual(self.version(), f"v0.2.1+dev-{head}")
        (self.root / "src" / "a.c").write_text("3")
        self.assertEqual(self.version(), f"v0.2.1+dev-{head}-dirty")
        self.git("checkout", "-q", "--", "src/a.c")
        self.git("tag", "v0.3.0-rc1")  # not a release
        self.assertEqual(self.version(), f"v0.2.1+dev-{head}")

    def test_dirty_release_commit_is_development(self):
        head = self.git("rev-parse", "--short=7", "HEAD")
        self.git("tag", "v1.4.2")
        (self.root / "src" / "new.c").write_text("untracked input")
        self.assertEqual(self.version(), f"v1.4.3+dev-{head}-dirty")

    def test_outside_git(self):
        shutil.rmtree(self.root / ".git")
        self.assertEqual(self.version(), "unversioned")

    def test_parse(self):
        self.assertEqual(version.parse_release("v0.10.2"), (0, 10, 2))
        for text in ("v0.1", "0.2.0", "v0.2.0-dev+abc", "v0.2.0+dev-abc", "v0.2.0-rc1", "", None):
            self.assertIsNone(version.parse_release(text), text)
        self.assertEqual(version.newest_release(["v0.9.0", "v0.10.0", "v0.1", "x"]), "v0.10.0")
        self.assertIsNone(version.newest_release(["v0.1"]))

    def test_sysinfo_value(self):
        """sysinfo's Bluewheel key: version + mask [+ dev-<commit>[-dirty]]."""
        self.assertEqual(version.sysinfo_value("v0.2.0", 318), "v0.2.0+318")
        self.assertEqual(version.sysinfo_value("v0.1.2+dev-1b4e264", 318),
                         "v0.1.2+318+dev-1b4e264")
        self.assertEqual(version.sysinfo_value("v0.1.2+dev-1b4e264-dirty", 272),
                         "v0.1.2+272+dev-1b4e264-dirty")


if __name__ == "__main__":
    unittest.main()
