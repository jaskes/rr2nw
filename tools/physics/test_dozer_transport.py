"""Check the generator against local retail data without distributing the model."""
from itertools import combinations
import math
import os
from pathlib import Path
import unittest

from dozer_transport import transport_pose
from inventory_retail import model_vertices


class TransportPoseTests(unittest.TestCase):
    def test_unknown_model_is_rejected_before_decoding(self):
        with self.assertRaisesRegex(ValueError, "unrecognized"):
            transport_pose(b"not a retail model")

    @unittest.skipUnless(os.environ.get("RR2NW_RETAIL"), "set RR2NW_RETAIL to the directory with game.cfg")
    def test_rigid_implements_and_stationary_chassis(self):
        retail = Path(os.environ["RR2NW_RETAIL"])
        source = (retail / "Level.01D/car_buld.vbc").read_bytes()
        self.assertEqual(source, (retail / "Level.01N/car_buld.vbc").read_bytes())
        result = transport_pose(source)
        with self.assertRaisesRegex(ValueError, "unrecognized"):
            transport_pose(result)

        before, bases = model_vertices(source)
        after, count = model_vertices(result)
        self.assertEqual((len(before), len(after), bases, count), (215, 215, 1, 1))
        # Independent vertex sets from the retail face lists, including the
        # fixed points on each hinge. All coordinates are in model metres.
        blade = {29, 30, *range(33, 39), 86, 87, *range(90, 96), *range(182, 188), 211, 212}
        tooth = {*range(188, 192), *range(194, 206)}
        moved = {i for i in range(len(before)) if before[i] != after[i]}
        self.assertEqual(len(moved), 34)
        self.assertFalse(moved - blade - tooth)
        for assembly, clearance in ((blade, 3.19665), (tooth, 2.82922)):
            self.assertAlmostEqual(min(after[i][1] for i in assembly), clearance, places=5)
            for a, b in combinations(assembly, 2):
                self.assertAlmostEqual(math.dist(before[a], before[b]), math.dist(after[a], after[b]), places=10)


if __name__ == "__main__":
    unittest.main()
