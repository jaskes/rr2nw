import unittest

from build_fleet_route_pack import delayed_script


class PatrolDeparture(unittest.TestCase):
    def setUp(self):
        self.call = b'\tCreatePatrol ( ct,"Tank", "Route/tank.rt","path","Unit.01","Team",2.5 );'
        self.args = ("Route/tank.rt", "Unit.01", "17")

    def test_only_requested_departure_changes(self):
        other = self.call.replace(b"Unit.01", b"UnitX01")
        prefix = b"// \xff" + self.call + b"\r\n" + other + b"\r\n"
        script = prefix + self.call + b" // \xe0\r\n"
        expected = b'\tCreatePatrolEx ( ct,"Tank", "Route/tank.rt","path","Unit.01","Team",2.5 ,0,-1,17);'
        self.assertEqual(delayed_script(script, *self.args), prefix + expected + b" // \xe0\r\n")

    def test_refuse_missing_ambiguous_or_invalid_delay(self):
        for script in (self.call.replace(b"tank.rt", b"other.rt"), b"//" + self.call,
                       self.call + b"\n" + self.call, self.call.replace(b"Patrol", b"PatrolEx")):
            with self.subTest(script=script), self.assertRaises(ValueError):
                delayed_script(script, *self.args)
        for delay in ("0", "-1", "1);"):
            with self.subTest(delay=delay), self.assertRaises(ValueError):
                delayed_script(self.call, *self.args[:2], delay)


if __name__ == "__main__":
    unittest.main()
