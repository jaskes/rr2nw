import unittest

from drum_support import measure


def sample(tick, rear="1,1", front="4,9"):
    return (f"S22 chassis tick={tick} world_tick={tick + 50} rear={rear} front={front}"
            " surface=4 surface=9")


END = "S22 support end_tick=20 world_tick=70"


class DrumSupportTests(unittest.TestCase):
    def test_overlapping_gaps_and_repeated_lean_samples(self):
        log = [sample(0), sample(6, "0,0"), sample(7, "0,0"), "S22 tick=7",
               sample(8, "0,0", "0,0"), sample(11, "1,2", "0,0"), sample(12), END]
        self.assertEqual(measure(log), (50, 20, {
            "rear": [(6, 11)], "front": [(8, 12)], "both": [(8, 11)]}))

    def test_open_at_first_and_last_observations(self):
        log = [sample(0, "0,0"), sample(1), sample(19, "0,0"), END]
        self.assertEqual(measure(log)[2]["rear"], [(0, 1), (19, 20)])

    def test_continuous_support(self):
        self.assertEqual(measure([sample(0), END])[2], {"rear": [], "front": [], "both": []})

    def test_reject_legacy_incomplete_and_mixed_drives(self):
        for log in ([], ["S22 chassis tick=10 rear=0,0 front=2,2"],
                    [sample(0)], [sample(1), END], [END], [sample(0), END, sample(0)],
                    [sample(0), sample(8), sample(8), END], [sample(0), sample(20), END],
                    [sample(0), END.replace("70", "71")], [sample(0) + " rear=0,0", END]):
            with self.subTest(log=log), self.assertRaises(ValueError):
                measure(log)

    def test_reject_inconsistent_surface_ids(self):
        for ids in ("1", "1,2,3", "0,1", "-1,0", "1,0", "2,1"):
            with self.subTest(ids=ids), self.assertRaises(ValueError):
                measure([sample(0, front=ids), END])


if __name__ == "__main__":
    unittest.main()
