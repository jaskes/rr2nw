import io
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

from compare_fleet_mobility import compare


class FleetComparison(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.before = Path(temp.name) / "before"
        self.after = Path(temp.name) / "after"
        self.before.mkdir()
        self.after.mkdir()
        self.name = "03N-survey-2711.log"
        self.log = (
            "fleet-course seed=2711 kind=incline start=0,0,0 end=0,2,10 grade=.2\n"
            "fleet-run course=incline family=wheeled model=van attribute=A input=direct result=timeout\n"
            "fleet-run course=incline family=wheeled model=van attribute=A input=follower result=pass\n"
            "fleet-course seed=2711 kind=open-water start=4,3,0 end=4,3,10 grade=0\n"
            "fleet-summary seed=2711 courses=2 tested=2 failed=1 unpowered=0 "
            "outside_steering_envelope=0 missed_after_direct_arrival=0\n"
        )
        (self.before / self.name).write_text(self.log, encoding="utf-8")

    def run_comparison(self, text, *, planned=False):
        (self.after / self.name).write_text(text, encoding="utf-16")
        with redirect_stdout(io.StringIO()) as report:
            code = compare(self.before, self.after, planned=planned)
        return code, report.getvalue()

    def planned_log(self):
        self.name = "03N-routes-2711.log"
        log = (
            "route-course seed=2711 kind=incline start=0,0,0 end=0,2,10 grade=.2\n"
            "route-run course=incline family=wheeled model=van attribute=A input=planned result=left-lane\n"
            "route-run course=incline family=wheeled model=van attribute=B input=planned result=pass\n"
            "route-summary seed=2711 courses=1 tested=2 failed=1 unpowered=0 stopped_outside_lane=1\n"
        )
        (self.before / self.name).write_text(log, encoding="utf-8")
        return log

    def test_planned_routes_are_compared_separately_by_attribute(self):
        log = self.planned_log()
        swapped = log.replace("attribute=A", "attribute=X").replace(
            "attribute=B", "attribute=A").replace("attribute=X", "attribute=B")
        code, report = self.run_comparison(swapped, planned=True)
        self.assertEqual(code, 1)
        self.assertIn("reports=1 rows=2 changed=2 gained=1 lost=1", report)
        code, report = self.run_comparison(log.replace("left-lane", "pass").replace(
            "failed=1", "failed=0").replace("stopped_outside_lane=1", "stopped_outside_lane=0"), planned=True)
        self.assertEqual(code, 0)
        self.assertIn("left-lane -> pass", report)

    def test_planned_routes_require_matching_inputs_and_complete_results(self):
        log = self.planned_log()
        for a, b in (("seed=2711", "seed=7439"), ("planned", "direct"),
                     ("stopped_outside_lane=1", "stopped_outside_lane=0"),
                     ("end=0,2,10", "end=0,2,11"), ("result=pass", "height_error_m=nan result=pass"),
                     ("route-summary ", "missing-summary ")):
            with self.subTest(change=a), self.assertRaises(ValueError):
                self.run_comparison(log.replace(a, b), planned=True)

    def test_one_gain_does_not_cancel_a_loss(self):
        text = self.log.replace("direct result=timeout", "direct result=pass").replace(
            "follower result=pass", "follower same_start_direct_arrived=1 result=timeout"
        ).replace("missed_after_direct_arrival=0", "missed_after_direct_arrival=1")
        code, report = self.run_comparison(text)
        self.assertEqual(code, 1)
        self.assertIn("gained=1 lost=1", report)
        self.assertIn("follower pass -> timeout", report)

    def test_reclassified_vehicle_cannot_silently_disappear(self):
        text = self.log.replace("result=pass", "result=outside-steering-envelope").replace(
            "tested=2", "tested=1"
        ).replace("outside_steering_envelope=0", "outside_steering_envelope=1")
        self.assertEqual(self.run_comparison(text)[0], 1)

    def test_missing_direct_arrival_annotation_is_detected_even_with_matching_totals(self):
        text = self.log.replace("direct result=timeout", "direct result=pass").replace(
            "follower result=pass", "follower result=timeout"
        )
        with self.assertRaisesRegex(ValueError, "direct drive"):
            self.run_comparison(text)

    def test_turning_orders_start_with_different_headings(self):
        self.name = "03N-reference.log"
        turn = self.log.replace("seed=2711", "reference radius_m=32").replace("incline", "reference-left")
        (self.before / self.name).write_text(turn, encoding="utf-8")
        (self.after / "03N-survey-2711.log").write_text(self.log, encoding="utf-8")
        swapped = turn.replace("direct result=timeout", "direct result=pass").replace(
            "follower result=pass", "follower result=timeout"
        )
        self.assertEqual(self.run_comparison(swapped)[0], 1)

    def refused(self, reason):
        failure = f"spawn_status={reason} result=start-refused"
        return self.log.replace("result=timeout", failure).replace("result=pass", failure).replace(
            "failed=1", "failed=2")

    def test_reason_change_preserves_run_totals_and_counts_a_straight_start_once(self):
        (self.before / self.name).write_text(self.refused(4), encoding="utf-8")
        code, report = self.run_comparison(self.refused(5))
        self.assertEqual(code, 0)
        self.assertIn("changed=2 gained=0 lost=0", report)
        self.assertEqual(report.count("NoSupport -> Occupied"), 2)
        self.assertIn("'start-refused': 2", report)
        self.assertIn("refused_runs=2 {'Occupied': 2}", report)
        self.assertIn("refused_poses=1 {'Occupied': 1}", report)

    def test_bend_starts_can_fail_for_different_reasons(self):
        self.name = "03N-reference.log"
        turn = self.refused(4).replace("seed=2711", "reference radius_m=32").replace("incline", "reference-left")
        turn = turn.replace("spawn_status=4", "spawn_status=5", 1)
        (self.before / self.name).write_text(turn, encoding="utf-8")
        (self.after / "03N-survey-2711.log").write_text(self.log, encoding="utf-8")
        code, report = self.run_comparison(turn)
        self.assertEqual(code, 0)
        self.assertIn("refused_poses=2 {'NoSupport': 1, 'Occupied': 1}", report)

    def test_same_pose_must_agree_on_placement(self):
        for change in ("spawn_status=5 result=start-refused", "result=timeout"):
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, "same start"):
                self.run_comparison(self.refused(4).replace("spawn_status=4 result=start-refused", change, 1))

    def test_invalid_spawn_status_cannot_hide_in_matching_outcomes(self):
        for text in (self.refused(0), self.refused(7), self.refused(4).replace("spawn_status=4 ", ""),
                     self.log.replace("result=pass", "spawn_status=5 result=pass")):
            with self.subTest(text=text), self.assertRaisesRegex(ValueError, "spawn_status"):
                self.run_comparison(text)

    def test_comparison_is_about_outcomes(self):
        code, report = self.run_comparison(self.log.replace("result=pass", "miss_m=0.2 result=pass"))
        self.assertEqual(code, 0)
        self.assertIn("changed=0", report)
        self.assertIn("'timeout': 1", report)

    def test_identical_damage_cannot_pass_comparison(self):
        for before, after in (("result=pass", "result=timeout result=pass"),
                              ("result=pass", "speed_mps=nan result=pass"),
                              ("result=pass", "miss_m=-inf result=pass"),
                              ("start=0,0,0", "start=0,0"),
                              ("end=0,2,10", "end=0,inf,10"),
                              ("grade=.2", "grade=nan")):
            damaged = self.log.replace(before, after)
            with self.subTest(after=after), self.assertRaises(ValueError):
                (self.before / self.name).write_text(damaged, encoding="utf-8")
                self.run_comparison(damaged)

    def test_rejects_incomplete_or_different_runs(self):
        for text in (self.log.split("fleet-summary")[0], self.log * 2,
                     self.log.replace("seed=2711", "seed=7439"), self.log.replace("failed=1", "failed=0"),
                     self.log.replace("result=timeout", "result="),
                     self.log.replace("0,2,10", "0,1,10"), self.log.replace("model=van", "model=bus"),
                     self.log.replace("input=follower", "input=direct")):
            with self.subTest(text=text), self.assertRaises(ValueError):
                self.run_comparison(text)
        (self.after / "03N-reference.log").write_text(self.log)
        with self.assertRaises(ValueError):
            compare(self.before, self.after)
