import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from build_03n_placement_pack import write_pack


class PlacementPack(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.target = self.root / "placement"

    def publish(self):
        write_pack(self.target, {"schema": 1}, {"maps/test.rt": b"route"})

    @unittest.skipUnless(sys.platform == "win32", "Windows directory sharing")
    def test_open_file_released_after_first_rename(self):
        rename = Path.rename
        failures = []

        def hold_once(stage, destination):
            if failures:
                return rename(stage, destination)
            with (stage / "mod.json").open("rb"):
                try:
                    return rename(stage, destination)
                except PermissionError as error:
                    failures.append(error.winerror)
                    raise

        with patch.object(Path, "rename", hold_once):
            self.publish()
        self.assertEqual(failures, [5])
        self.assertEqual((self.target / "maps/test.rt").read_bytes(), b"route")
        self.assertTrue((self.target / "mod.json").is_file())

    def test_persistent_lock_fails_and_cleans_stage(self):
        locked = PermissionError("locked")
        locked.winerror = 32
        with patch.object(Path, "rename", side_effect=locked) as rename, patch("time.sleep"):
            with self.assertRaisesRegex(PermissionError, "locked"):
                self.publish()
        self.assertEqual(rename.call_count, 5)
        self.assertEqual(list(self.root.iterdir()), [])

    def test_destination_created_by_another_writer_survives(self):
        def competing_writer(stage, destination):
            destination.mkdir()
            (destination / "mod.json").write_bytes(b"other")
            error = PermissionError("already claimed")
            error.winerror = 5
            raise error

        with patch.object(Path, "rename", competing_writer), patch("time.sleep") as sleep:
            with self.assertRaisesRegex(PermissionError, "already claimed"):
                self.publish()
        sleep.assert_not_called()
        self.assertEqual((self.target / "mod.json").read_bytes(), b"other")
        self.assertFalse((self.target / "maps").exists())

    def test_other_permission_errors_are_not_retried(self):
        with patch.object(Path, "rename", side_effect=PermissionError("denied")), patch("time.sleep") as sleep:
            with self.assertRaisesRegex(PermissionError, "denied"):
                self.publish()
        sleep.assert_not_called()
