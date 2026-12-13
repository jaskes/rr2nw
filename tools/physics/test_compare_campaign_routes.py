import io
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

from compare_campaign_routes import compare


class MarkerGapReport(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.before = Path(folder.name) / "before.log"
        self.after = Path(folder.name) / "after.log"

    @staticmethod
    def write(path, rows):
        lines = [
            f"route-audit actor=driver{i} unit={i} route=loop state={state} "
            f"previous=1 next=2 marker_changes=1 since_marker_ticks={gap} "
            f"stationary_ticks={still} last_seen={110 if state == 'released' else 120} "
            "blocker=0 surface=0 last_center=0,0,0"
            for i, (state, gap, still) in enumerate(rows, start=1)
        ]
        lines.append(f"route-audit observed={len(lines)} ticks=120 sample_ticks=10")
        path.write_text("\n".join(lines), encoding="utf-8")

    def test_reports_motion_without_marker_changes_separately_from_outcomes(self):
        self.write(self.before, [("active", 20, 0), ("yielding", 60, 50), ("active", 110, 90)])
        self.write(self.after, [("active", 60, 0), ("yielding", 50, 50), ("active", 110, 90)])
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 0)
        self.assertIn("marker-gap after route-audit 1 driver1", output.getvalue())
        self.assertIn("since_marker_ticks=20->60 stationary_ticks=0->0", output.getvalue())
        self.assertIn("before_only=1 after_only=1 both=1", output.getvalue())

    def test_windows_log_and_utf8_give_the_same_observations(self):
        self.write(self.before, [("active", 10, 0)])
        log = self.before.read_text()
        for encoding in ("utf-16", "utf-8-sig"):
            with self.subTest(encoding=encoding), redirect_stdout(io.StringIO()) as output:
                self.after.write_text(log, encoding=encoding)
                self.assertEqual(compare(self.before, self.after), 0)
                self.assertIn("changed_records=0", output.getvalue())

    def test_invalid_pose_cannot_pass_by_matching_itself(self):
        self.write(self.before, [("active", 10, 0)])
        log = self.before.read_text()
        for extra in ("first_center=1,nan,3", "first_center=1,2,inf",
                      "sampled_min_up=nan", "sampled_min_up=1.5", "sampled_min_up=-2"):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                self.before.write_text(log.replace("last_center=", extra + " last_center="))
                compare(self.before, self.before)

    def test_starting_offset_is_visible_when_the_endpoints_match(self):
        self.write(self.before, [("active", 10, 0)])
        log = self.before.read_text().replace("last_center=", "first_center=1,2,3 sampled_min_up=-1 last_center=")
        self.before.write_text(log)
        self.after.write_text(log.replace("first_center=1,2,3", "first_center=4,6,3"))
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after), 0)
        self.assertIn("start_offset_m=5.0000 route-audit 1 driver1 loop", output.getvalue())
        self.assertIn("max_final_offset_m=0.0000", output.getvalue())

    def test_state_change_is_still_an_outcome(self):
        self.write(self.before, [("blocked", 100, 70), ("released", 100, 0)])
        self.write(self.after, [("active", 100, 10), ("finished", 100, 0)])
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 1)
        self.assertIn("before_only=0 after_only=1 both=0", output.getvalue())

    def test_blocked_and_retrying_on_same_leg_still_reports_state_change(self):
        self.write(self.before, [("active", 60, 5), ("blocked", 90, 20)])
        self.write(self.after, [("blocked", 60, 10), ("yielding", 90, 0)])
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 1)
        self.assertIn("entered_blocked=1 left_blocked=1", output.getvalue())
        self.assertIn("marker_gap_ticks=60 before_only=1 after_only=1 both=0", output.getvalue())
        self.assertIn("blocked_or_gap before_only=0 after_only=0 both=2", output.getvalue())

    def test_short_blocks_count_but_completed_and_released_routes_drop_out(self):
        self.write(self.before, [("blocked", 20, 0), ("active", 100, 20), ("active", 59, 0)])
        self.write(self.after, [("finished", 100, 0), ("released", 100, 0), ("blocked", 30, 0)])
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 1)
        self.assertIn("blocked_or_gap before_only=2 after_only=1 both=0", output.getvalue())
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after), 1)
        self.assertNotIn("blocked_or_gap", output.getvalue())

    def test_equal_totals_do_not_hide_a_different_blocked_driver(self):
        self.write(self.before, [("blocked", 50, 20), ("active", 10, 0), ("blocked", 30, 20)])
        self.write(self.after, [("active", 10, 0), ("blocked", 50, 20), ("blocked", 30, 20)])
        for path, driver in [(self.before, 2), (self.after, 1)]:
            rows = path.read_text().splitlines()
            rows[driver - 1] = rows[driver - 1].replace("marker_changes=1", "marker_changes=3")
            path.write_text("\n".join(rows))
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after), 1)
        self.assertIn("marker_changes=5->5 more=1 fewer=1 entered_blocked=1 left_blocked=1",
                      output.getvalue())

    def test_completed_delay_is_visible_even_after_a_recent_arrival(self):
        self.write(self.before, [("active", 10, 0)])
        text = self.before.read_text()
        self.after.write_text(text.replace("last_seen=", "longest_completed_ticks=105 last_seen="))
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 0)
        self.assertIn("completed-gap route-audit 1 driver1 loop longest_completed_ticks=?->105", output.getvalue())
        self.assertIn("changed_records=0", output.getvalue())
        for invalid in (0, -1, 110, 111):
            self.after.write_text(text.replace("last_seen=", f"longest_completed_ticks={invalid} last_seen="))
            with self.assertRaises(ValueError):
                compare(self.before, self.after, 60)

    def test_completed_intervals_must_cover_the_population(self):
        self.write(self.before, [("active", 1, 0), ("yielding", 45, 5)])
        text = self.before.read_text()
        self.after.write_text(text.replace("last_seen=", "longest_completed_ticks=60 last_seen=", 1))
        with self.assertRaisesRegex(ValueError, "incomplete interval report"):
            compare(self.before, self.after, 60)
        self.before.write_text(text.replace("last_seen=", "longest_completed_ticks=60 last_seen="))
        self.after.write_text(text.replace("last_seen=", "longest_completed_ticks=45 last_seen="))
        with redirect_stdout(io.StringIO()) as output:
            self.assertEqual(compare(self.before, self.after, 60), 0)
        self.assertEqual(output.getvalue().count("longest_completed_ticks=60->45"), 2)
        self.assertIn("changed_records=2 changed_outcomes=0", output.getvalue())
        self.assertIn("'longest_completed_ticks': 2", output.getvalue())

    def test_rejects_invalid_intervals(self):
        self.write(self.before, [("active", 10, 0)])
        for gap, still in [(-1, 0), (0, -1), (121, 0), (0, 121)]:
            with self.subTest(gap=gap, still=still):
                self.write(self.after, [("active", gap, still)])
                with self.assertRaises(ValueError):
                    compare(self.before, self.after, 60)
        with self.assertRaises(ValueError):
            compare(self.before, self.after, 0)

    def test_timing_is_checked_without_gap_report_even_if_both_logs_agree(self):
        self.write(self.before, [("active", 10, 0)])
        valid = self.before.read_text()
        for old, new in (("last_seen=120", "last_seen=110"), ("last_seen=120", "last_seen=121"),
                         ("state=active", "state=released"), ("since_marker_ticks=10", "since_marker_ticks=120"),
                         ("stationary_ticks=0", "stationary_ticks=-1"), ("marker_changes=1", "marker_changes=-1")):
            with self.subTest(new=new), self.assertRaisesRegex(ValueError, "invalid patrol timing"):
                self.before.write_text(valid.replace(old, new))
                compare(self.before, self.before)


if __name__ == "__main__":
    unittest.main()
