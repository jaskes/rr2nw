"""Check a pending detour, wheeled patrol reversals and a negotiated pass in retail traffic."""

import argparse
from itertools import groupby
import math
import os
from pathlib import Path
import re
from typing import NamedTuple

from check_point_orders import CASES
from run_game_check import run_game_check


def lines(path):
    return path.read_text(encoding="utf-8", errors="replace").splitlines()


def check_reload(folder, tick):
    before = lines(folder / f"04D-{tick}-write.log")
    after = lines(folder / f"04D-{tick}-read.log")
    # Only the first length-prefixed continuation is restored. Later reference
    # frames can contain their own pending jobs. The lab decodes the archive
    # and checks each replay tick independently of this fixture check.
    with (folder / f"04D-{tick}.branch").open("rb") as branch:
        size = int.from_bytes(branch.read(4), "little")
        if b"BAK3" not in branch.read(size):
            raise RuntimeError("no traffic snapshot at the selected save tick")
    # Fewer ticks than tiles remain. A restart from tile zero cannot reproduce this.
    tile = re.compile(r"Movement traffic tiles Route\.man24 tick (\d+) total (\d+) ")

    def completion(log):
        for row in log:
            match = tile.match(row)
            if match and int(match[1]) >= tick:
                return int(match[1]), int(match[2])
        return None

    result = completion(before)
    if not result or not 0 < result[0] - tick < result[1] or completion(after) != result:
        raise RuntimeError("expected a partially completed Route.man24 job in both branches")
    if not any(row.startswith(f"retail movement branch PASS tick={tick + 100} ") for row in after):
        raise RuntimeError("retail movement replay did not complete")
    print(f"04D replayed 100 ticks, finished {result[1]} tiles at tick {result[0]}")


def check_sortie(folder):
    startup = lines(folder / "rr2nw-startup.log")
    if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean"} <= set(startup):
        raise RuntimeError("expected a clean offscreen physical client")
    if not any(row.startswith("s22_encounter=success project=ProjectS22 reward=Artifact ") for row in startup):
        raise RuntimeError("S22 reward missing")
    print("S22 reward received")
    check_patrol(lines(folder / "console.log"))


class Sample(NamedTuple):
    tick: int
    x: float
    z: float
    speed: float
    node: int
    unit: int

    def distance(self, other):
        return math.hypot(self.x - other.x, self.z - other.z)


def trace_reader(name):
    pattern = re.compile(r"Movement route trace " + re.escape(name) + r" tick (\d+) target \d+ x ([-.\d]+) z ([-.\d]+) "
                         r"yaw [-.\d]+ speed ([-.\d]+) .* node (-?\d+) unit (\d+)$")

    def read(line):
        if match := pattern.match(line):
            tick, x, z, speed, node, unit = match.groups()
            return Sample(int(tick), float(x), float(z), float(speed), int(node), int(unit))
        return None

    return read


def check_patrol(events):
    read = trace_reader("jeep_03")
    rows = [sample for line in events if (sample := read(line))]
    if len({row.unit for row in rows}) != 1:
        raise RuntimeError("expected a single jeep_03 trace")
    legs = [(node, list(group)) for node, group in groupby(rows, key=lambda row: row.node)]
    if [node for node, _ in legs[:7]] != [1, 2, 3, 4, 0, 1, 2]:
        raise RuntimeError("jeep_03 did not leave both ends of its patrol loop")

    # The first return crosses unsuitable terrain with no traffic ahead.
    # Include time spent in the shared queue and up to one sample period.
    start = legs[4][1][0].tick
    end = legs[5][1][0].tick
    stalls = [int(m[1]) for line in events if (m := re.fullmatch(
        r"Movement route jeep_03 stalled at .* blocker 0 surface 0 tick (\d+)", line)) and start <= int(m[1]) < end]
    jobs = [(int(m[1]), int(m[2])) for line in events if (m := re.fullmatch(
        r"Movement route jeep_03 queued node 0 tick (\d+) tiles (\d+)", line)) and start <= int(m[1]) < end]
    if len(stalls) != 1 or len(jobs) != 1:
        raise RuntimeError(f"S22 expected one terrain detour on the first return, saw {stalls=} {jobs=}")
    queued, tiles = jobs[0]
    resumed = next((s.tick for s in legs[4][1] if s.tick > queued and s.speed > 0), end)
    if queued != stalls[0] + 1 or not 0 < tiles < 58 or resumed == end or resumed - stalls[0] > 80:
        raise RuntimeError(f"S22 slow terrain detour at {stalls[0]}, {queued=} {tiles=} {resumed=}")
    print(f"S22 first return {tiles} tiles, forward motion sampled after {resumed - stalls[0]} ticks")

    # Sampled every 20 ticks while driving. Replanning and holds leave gaps.
    # A short reversing arc can cross a marker. Keep measuring across legs.
    reverse = longest = 0.
    for a, b in zip(rows, rows[1:]):
        if b.tick - a.tick == 20 and a.speed < 0 and b.speed < 0:
            reverse += b.distance(a)
            longest = max(longest, reverse)
        else:
            reverse = 0.

    def forward(leg):
        return sum(b.distance(a) for a, b in zip(leg, leg[1:])
                   if b.tick - a.tick == 20 and a.speed > 0 and b.speed > 0)

    # One 32 m street tile allows shunting but excludes reversing down a whole street.
    first, second = (forward(samples) for _, samples in legs[4:6])
    if longest > 32 or min(first, second) < 32:
        raise RuntimeError(f"S22 longest reverse {longest:.2f} m, forward exits {first:.2f}, {second:.2f} m")
    print(f"S22 jeep_03 longest reverse {longest:.2f} m, forward exits {first:.2f}, {second:.2f} m")


def check_passing(events):
    # Both participants can share a route name. Use the offer to select the
    # other unit headed to that marker, and keep that identity after the stop.
    waiting = re.compile(r"Movement route (\S+) unit (\d+) yielding to def\.rb47 node (\d+) ")
    read = trace_reader("def.rb47")
    positions = {}
    for index, row in enumerate(events):
        if sample := read(row):
            positions[sample.unit] = sample
        if offer := waiting.match(row):
            break
    else:
        raise RuntimeError("no unit offered to yield to def.rb47")
    route, peer, node = offer.groups()
    candidates = [p for unit, p in positions.items() if unit != int(peer) and p.node == int(node)]
    if len(candidates) != 1:
        raise RuntimeError("ambiguous or missing priority driver at the meeting")
    position = candidates[0]
    message = f"Movement route def.rb47 replanning node {node} after unit {peer} parked tick "
    wake = next((i for i in range(index + 1, len(events)) if events[i].startswith(message)), None)
    if wake is None:
        raise RuntimeError("priority driver did not reconsider the route after parking")
    if f"Movement route def.rb47 blocked at node {node} after three detours" not in events[index + 1:wake]:
        raise RuntimeError("expected a blocked driver before the parking notification")
    later = events[wake + 1:]
    if f"Movement route {route} resuming its route after yielding" not in later:
        raise RuntimeError("the yielding driver did not resume its own route")
    if f"Movement route def.rb47 reached node {node} after obstruction by unit {peer}" not in later:
        raise RuntimeError("priority driver failed to reach the interrupted patrol marker")

    # Both units must leave the meeting and continue their own routes.
    # Measure from the last samples before the offer, not the parking spot.
    if int(peer) not in positions:
        raise RuntimeError("missing trace of the yielding driver")
    for start in (position, positions[int(peer)]):
        moved = max((sample.distance(start) for line in later if (sample := read(line))
                     and sample.unit == start.unit and sample.node != start.node), default=0)
        if moved < 32:
            raise RuntimeError(f"unit {start.unit} moved only {moved:.2f} m beyond the interrupted leg")
        print(f"S25 unit {start.unit} resumed, maximum displacement from meeting {moved:.2f} m")


def run(log, command, point=None):
    with log.open("xb") as output:
        if run_game_check(command, output=output, point=point).returncode:
            raise RuntimeError(f"traffic check failed, see {log}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "game", "logs"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    folder = args.logs.resolve()
    folder.mkdir(parents=True)
    os.environ["RR2NW_PROFILE_ROUTES"] = "1"
    tick = 1138
    lab = [args.lab.resolve(), args.retail.resolve() / "Level.04D"]
    mod = ["--mod-dir", args.pack.resolve()]
    branch = folder / f"04D-{tick}.branch"
    run(folder / f"04D-{tick}-write.log",
        [*lab, f"--movement-archive-write={branch}", *mod, "--at-tick", str(tick)])
    run(folder / f"04D-{tick}-read.log", [*lab, f"--movement-archive-read={branch}", *mod])
    check_reload(folder, tick)
    scene = folder / "s22"
    scene.mkdir()
    os.environ["RR2NW_ROUTE_TRACE"] = "jeep_03"
    run(scene / "console.log", [args.game.resolve(), "--new-movement", "--start-level", "Level.03N",
        "--skip-level-briefing", "--data-dir", args.retail.resolve(), *mod, "--settings-file", scene / "settings.ini",
        "--save-dir", scene / "slots", "--diagnostics-dir", scene, "--s22-encounter-smoke", "sortie"])
    check_sortie(scene)

    os.environ["RR2NW_ROUTE_TRACE"] = "def.rb47"
    log = folder / "s25.log"
    actor, point = next((a, p) for case, a, p in CASES if case == "03N-jeep-arena-traffic")
    run(log, [args.lab.resolve(), args.retail.resolve() / "Level.03N", "--runtime-point-order=" + actor, *mod], point)
    events = lines(log)
    if not any(row.startswith("point-order PASS actor=" + actor.split(":")[1] + " ") for row in events):
        raise RuntimeError("S25 arena order did not complete")
    check_passing(events)


if __name__ == "__main__":
    main()
