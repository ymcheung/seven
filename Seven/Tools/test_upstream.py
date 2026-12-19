import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import upstream
from upstream import PIN, git


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        os.chdir(temp.name)
        git("init", "-q", "-b", "seven")
        git("config", "user.name", "Fixture")
        git("config", "user.email", "fixture@example.invalid")
        git("config", "commit.gpgsign", "false")
        git("config", "core.autocrlf", "false")
        self.enter_patch(patch.object(upstream, "REMOTE", str(Path.cwd())))
        self.enter_patch(patch.object(upstream, "published_version", side_effect=lambda tag: tag))
        Path("engine").write_text("original")
        self.common = self.snapshot()
        Path("old-only").write_text("old release fix")
        self.base = self.snapshot()
        git("tag", "-a", "2026.50.2", "-m", "release")
        PIN.parent.mkdir()
        PIN.write_text(json.dumps(dict(repository=upstream.REPOSITORY, version="2026.50.2", commit=self.base)))
        Path("engine").write_text("custom")
        self.seven = self.snapshot()

    def enter_patch(self, patcher):
        patcher.start()
        self.addCleanup(patcher.stop)

    def snapshot(self):
        git("add", ".")
        git("commit", "-qm", "fixture")
        return git("rev-parse", "HEAD")

    def release(self, base, conflict=False):
        git("switch", "--detach", base)
        Path("new-only").write_text("new")
        if conflict:
            Path("engine").write_text("incompatible")
        target = self.snapshot()
        git("tag", "-a", "2026.51.0", "-m", "release")
        git("switch", "seven")
        return target

    def test_weekly(self):
        target = self.release(self.common)
        upstream.run("update", "2026.51.0")
        self.assertFalse(Path("old-only").exists())
        self.assertEqual(Path("engine").read_text(), "custom")
        self.assertEqual(Path("new-only").read_text(), "new")
        self.assertEqual(git("rev-parse", "seven"), self.seven)
        self.assertEqual(git("rev-parse", "MERGE_HEAD"), target)
        self.assertEqual(json.loads(git("show", ":Seven/upstream.json"))["commit"], target)
        self.assertEqual(git("diff", "--cached", "--name-only", target), "Seven/upstream.json\nengine")
        git("merge", "--abort")
        self.assertEqual(git("status", "--porcelain"), "")

    def test_patch(self):
        self.release(self.base)
        upstream.run("check", "2026.51.0")
        self.assertEqual(git("branch", "--show-current"), "seven")
        upstream.run("update", "2026.51.0")
        self.assertTrue(Path("old-only").exists())
        self.assertTrue(Path("new-only").exists())
        self.assertEqual(git("branch", "--show-current"), "update/ladybird-2026.51.0")

    def test_conflict(self):
        self.release(self.common, conflict=True)
        with self.assertRaises(subprocess.CalledProcessError) as error:
            upstream.run("update", "2026.51.0")
        self.assertIn("CONFLICT", error.exception.stdout)
        self.assertEqual(git("branch", "--show-current"), "seven")
        self.assertEqual(git("status", "--porcelain"), "")

    def test_dirty(self):
        self.release(self.base)
        Path("engine").write_text("uncommitted")
        with self.assertRaisesRegex(ValueError, "tracked changes"):
            upstream.run("update", "2026.51.0")
        self.assertEqual(Path("engine").read_text(), "uncommitted")

    def test_pin(self):
        upstream.run("update", "2026.50.2")
        git("tag", "-f", "2026.50.2", self.common)
        with self.assertRaisesRegex(ValueError, "no longer matches"):
            upstream.run("update", "2026.50.2")


if __name__ == "__main__":
    unittest.main()
