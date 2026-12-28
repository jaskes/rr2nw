import struct
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from patrol_schedule import HZ, checksum, read_run


class PatrolMotion(unittest.TestCase):
    def test_cycle_commands_belong_to_preceding_pose(self):
        with TemporaryDirectory() as folder:
            raw, lap = Path(folder) / "solo", Path(folder) / "lap"
            data = bytearray(struct.pack("<4sQQIIQ", b"PTR3", 9, 123, HZ, 2, 20))
            data += struct.pack("<I1sII1sII6d", 1, b"A", 0, 1, b"B", 2, 0, *range(6))
            for tick in range(7):
                if tick:
                    data += struct.pack("<15d", *range(13), tick + 1., 0.)
                if tick == 4:
                    first_target = len(data) + struct.calcsize("<13di")
                data += struct.pack("<13dii13dI", tick, *([0.] * 5), 1., 0., 0., 3., 0., 0., 0.,
                                    tick % 2, 1 - tick % 2, *range(13), 4)
                for i in range(4):
                    data += struct.pack("<4d?I?9d", 0., tick + i, 0., .5, True, 7, True, *range(9))
            raw.write_bytes(data + struct.pack("<Q", checksum(data)))
            self.assertEqual(read_run(raw, lap).laps, [2, 4, 6])
            result = lap.read_bytes()
            self.assertEqual(struct.unpack_from("<4sQQ5I", result), (b"DRV1", 9, 123, HZ, 2, 0, 1, 2))
            self.assertEqual(len(result), 48 + 2 * 140)
            self.assertEqual(checksum(result[:-8]), struct.unpack_from("<Q", result, len(result) - 8)[0])
            for i in range(2):
                pos = 40 + i * 140
                step = struct.unpack_from("<II13f2d", result, pos)
                self.assertEqual(step[:3], (i, 1 - i, i + 4.))
                self.assertEqual(step[-2:], (i + 6., 0.))
                self.assertEqual(struct.unpack_from("<I3f", result, pos + 76), (7, i + 4., 0., .5))

            # A valid checksum alone must not admit a broken route.
            struct.pack_into("<i", data, first_target, 0)
            raw.write_bytes(data + struct.pack("<Q", checksum(data)))
            with self.assertRaisesRegex(ValueError, "incomplete patrol circuit"):
                read_run(raw, lap.with_suffix(".bad"))
            self.assertFalse(lap.with_suffix(".bad").exists())
            self.assertEqual(lap.read_bytes(), result)
