"""Deploy/rollback against a fake temporary game folder (no real MGSV install)."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import deploy  # noqa: E402


class FakeRepo:
    def __init__(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name) / "repo"
        self.game = Path(self._tmp.name) / "game"
        self.root.mkdir()
        self.game.mkdir()
        (self.root / "dist").mkdir()
        (self.game / "mgsvtpp.exe").write_bytes(b"fake-exe")

    def close(self) -> None:
        self._tmp.cleanup()

    def write_payload(self, rel: str, content: str) -> Path:
        path = self.root / "dist" / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def run(self, *argv: str) -> int:
        args = ["--repo-root", str(self.root), "--game-dir", str(self.game), *argv]
        return deploy.main(list(args))


class DeployTests(unittest.TestCase):
    def setUp(self) -> None:
        self.fx = FakeRepo()

    def tearDown(self) -> None:
        self.fx.close()

    def test_missing_exe_refuses(self) -> None:
        (self.fx.game / "mgsvtpp.exe").unlink()
        self.fx.write_payload("hello.txt", "hi")
        with self.assertRaises(deploy.DeployError):
            deploy.plan_deploy(self.fx.root / "dist", self.fx.game)

    def test_add_then_rollback_removes_file(self) -> None:
        self.fx.write_payload("mgsvcs_phase0_test.txt", "hello")
        self.assertEqual(self.fx.run(), 0)
        added = self.fx.game / "mgsvcs_phase0_test.txt"
        self.assertTrue(added.is_file())
        self.assertTrue((self.fx.game / "_mgsvcs_backup" / "manifest.json").is_file())
        self.assertEqual(self.fx.run("--rollback"), 0)
        self.assertFalse(added.exists())
        self.assertFalse((self.fx.game / "_mgsvcs_backup").exists())
        self.assertTrue((self.fx.game / "mgsvtpp.exe").is_file())

    def test_replace_then_rollback_restores_original(self) -> None:
        target = self.fx.game / "already.txt"
        target.write_text("original", encoding="utf-8")
        self.fx.write_payload("already.txt", "from-mod")
        self.assertEqual(self.fx.run(), 0)
        self.assertEqual(target.read_text(encoding="utf-8"), "from-mod")
        backup = self.fx.game / "_mgsvcs_backup" / "files" / "already.txt"
        self.assertEqual(backup.read_text(encoding="utf-8"), "original")
        self.assertEqual(self.fx.run("--rollback"), 0)
        self.assertEqual(target.read_text(encoding="utf-8"), "original")
        self.assertFalse((self.fx.game / "_mgsvcs_backup").exists())

    def test_dry_run_does_not_write(self) -> None:
        self.fx.write_payload("ghost.txt", "nope")
        self.assertEqual(self.fx.run("--dry-run"), 0)
        self.assertFalse((self.fx.game / "ghost.txt").exists())
        self.assertFalse((self.fx.game / "_mgsvcs_backup").exists())

    def test_refuses_exe_payload(self) -> None:
        self.fx.write_payload("mgsvtpp.exe", "not-the-real-exe")
        with self.assertRaises(deploy.DeployError):
            deploy.plan_deploy(self.fx.root / "dist", self.fx.game)

    def test_refuses_master_archive_payload(self) -> None:
        self.fx.write_payload("master/0/00.dat", "nope")
        with self.assertRaises(deploy.DeployError):
            deploy.plan_deploy(self.fx.root / "dist", self.fx.game)

    def test_second_deploy_keeps_original_backup(self) -> None:
        target = self.fx.game / "already.txt"
        target.write_text("original", encoding="utf-8")
        self.fx.write_payload("already.txt", "first")
        self.assertEqual(self.fx.run(), 0)
        self.fx.write_payload("already.txt", "second")
        self.assertEqual(self.fx.run(), 0)
        backup = self.fx.game / "_mgsvcs_backup" / "files" / "already.txt"
        self.assertEqual(backup.read_text(encoding="utf-8"), "original")
        self.assertEqual(target.read_text(encoding="utf-8"), "second")
        self.assertEqual(self.fx.run("--rollback"), 0)
        self.assertEqual(target.read_text(encoding="utf-8"), "original")

    def test_prepare_test_and_init_config(self) -> None:
        self.assertEqual(self.fx.run("--prepare-test"), 0)
        test_file = self.fx.root / "dist" / "mgsvcs_phase0_test.txt"
        self.assertTrue(test_file.is_file())
        self.assertFalse((self.fx.game / "mgsvcs_phase0_test.txt").exists())
        self.assertEqual(self.fx.run("--init-config"), 0)
        cfg = json.loads((self.fx.root / "config.local.json").read_text(encoding="utf-8"))
        self.assertEqual(Path(cfg["game_dir"]).resolve(), self.fx.game.resolve())

    def test_rollback_without_manifest_fails(self) -> None:
        self.assertEqual(self.fx.run("--rollback"), 1)


if __name__ == "__main__":
    unittest.main()
