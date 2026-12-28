import itertools
import unittest

from patrol_schedule import HZ, MAX_DELAY, Run, conflicts, occupy, plan, solve


def sample(name, visits):
    return Run(name, 1, 2, 0, [500, 1000, 1500], visits)


class PatrolSchedule(unittest.TestCase):
    def test_first_and_last_contact_after_reversal(self):
        cells = {(1, 0): [(100, 140, 2., 4.), (280, 320, 2., 4.)]}
        other = {(1, 0): [(100, 130, 3., 5.)]}
        self.assertEqual(conflicts(sample("a", cells), sample("b", other), 1), [(-30, 40), (150, 220)])
        self.assertEqual(conflicts(sample("a", cells), sample("b", {(1, 0): [(100, 130, 5., 6.)]}), 1), [])

    def test_swept_cells_include_first_and_last_pose(self):
        from collections import defaultdict
        cells = defaultdict(list)
        frame = lambda x: ([(x, 2, 0)], 4)
        occupy(cells, [frame(x / 4) for x in range(9)], 1)
        occupy(cells, [frame(2 + x / 4) for x in range(9)], 9)
        self.assertIn((-1, 0), cells)
        self.assertIn((2, 0), cells)
        self.assertEqual(cells[0, 0], [(1, 17, 2, 4)])

    def test_stationary_start_cannot_be_shifted_out_of_the_way(self):
        a = sample("a", {(0, 0): [(1, 55, 0, 4)]})
        b = sample("b", {(0, 0): [(40, 80, 0, 4)]})
        delays = plan([a, b])
        self.assertEqual(delays[0], 0)
        self.assertGreater(delays[1], HZ)
        self.assertEqual(plan([a, sample("far", {})]), {0: 0, 1: 0})

    def test_last_return_matters_more_than_shortest_start_delay(self):
        edges = {(0, 1): [(-4, 6)]}
        self.assertEqual(solve(range(2), edges, 0), {0: 5, 1: 0})
        self.assertEqual(solve(range(2), edges, 0, [200, 100]), {0: 0, 1: 7})

    def test_precedence_solution_matches_small_exhaustive_search(self):
        group = range(3)
        edges = {(0, 1): [(-3, 1), (4, 5)], (1, 2): [(-2, 3)], (0, 2): [(-1, 7)]}
        for reserve in (0, 1, 2):
            choice = solve(group, edges, reserve)
            valid = [d for d in itertools.product(range(20), repeat=3)
                     if not any(a - reserve <= d[j] - d[i] <= b + reserve
                                for (i, j), cuts in edges.items() for a, b in cuts)]
            self.assertIn(tuple(choice[i] for i in group), valid)
            self.assertEqual((max(choice.values()), sum(choice.values())), min((max(d), sum(d)) for d in valid))
        self.assertIsNone(solve(group, {(0, 1): [(-MAX_DELAY, MAX_DELAY)]}, 0))
