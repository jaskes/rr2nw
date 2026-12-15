"""Replay a shared wagon patrol on 02N and check the 04D patrol with and without the G0 escort."""

import argparse
import os
from pathlib import Path
import re

from check_traffic_detours import lines, run, trace_reader


WAGONS = "ma.route.tank25"
WAGON_SAVE = 1220
ROUTE = "Route.car22"
read = trace_reader(ROUTE)


def tracks(events):
    by_unit = {}
    for line in events:
        if sample := read(line):
            by_unit.setdefault(sample.unit, []).append(sample)
    if len(by_unit) != 4:
        raise RuntimeError(f"expected four drivers on {ROUTE}, saw {list(by_unit)}")
    return by_unit


def check_wagons(before, after):
    # Both wagons have the same route. The lead waits for oncoming traffic
    # to park while the following wagon brakes one marker behind it.
    reader = trace_reader(WAGONS)
    offer = re.compile(r"Movement route ma\.route\.tank25 early passage unit (\d+) "
                       r"yielding to unit (\d+) node 5 tick (\d+)")
    meetings = [m.groups() for line in before if (m := offer.fullmatch(line))]
    if len(meetings) != 1:
        raise RuntimeError(f"expected one approach to marker 5, found {meetings}")
    peer, driver, tick = map(int, meetings[0])
    prefix = f"Movement route {WAGONS} resuming node 5 after unit {peer} parked tick "
    wakes = [line for line in before if line.startswith(prefix)]
    if len(wakes) != 1 or [line for line in after if line.startswith(prefix)] != wakes:
        raise RuntimeError("the waiting driver did not resume at the same tick after loading")
    parked = int(wakes[0].split()[-1])
    if not tick < WAGON_SAVE < parked:
        raise RuntimeError("checkpoint missed the parking manoeuvre")
    samples = [s for line in after if (s := reader(line)) and s.tick > parked]
    units = {s.unit for s in samples}
    if driver not in units or len(units) != 2:
        raise RuntimeError("missing the lead wagon or its follower")
    for unit in units:
        path = [s for s in samples if s.unit == unit]
        node = 5 if unit == driver else 4
        if (path[0].node != node or any(s.speed < -0.1 for s in path)
                or path[0].distance(path[-1]) < 3):
            raise RuntimeError(f"wagon {unit} did not drive forward after the road cleared")
    print(f"02N wagons {sorted(units)} moved forward after unit {peer} parked at tick {parked}")


def check_convoy(scene):
    startup = set(lines(scene / "rr2nw-startup.log"))
    if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean",
            "actek_escort=success project=ProjectG0"} <= startup:
        raise RuntimeError("G0 did not finish in the offscreen physical client")
    events = lines(scene / "console.log")
    patrol = tracks(events)
    for path, target in zip(patrol.values(), (32, 27, 25, 26)):
        if path[-1].node < target:
            raise RuntimeError(f"unit {path[-1].unit} fell behind the G0 control at target {target}")
    pattern = re.compile(r"Movement route Route\.car22 early passage unit (\d+) yielding to unit (\d+) "
                         r"node 26 tick (\d+)")
    pairs = set()
    for index, line in enumerate(events):
        offer = pattern.fullmatch(line)
        if not offer:
            continue
        peer, driver, tick = map(int, offer.groups())
        reached = f"Movement route {ROUTE} reached node 26 after obstruction by unit {peer}"
        if peer <= driver or reached not in events[index + 1:]:
            raise RuntimeError(f"no confirmed passage after {line}")
        for unit in (peer, driver):
            path = patrol.get(unit, [])
            start = next((s for s in reversed(path) if s.tick < tick), None)
            if not start or (unit == driver and start.node != 26):
                raise RuntimeError(f"missing approach by unit {unit} at {tick}")
            moved = max((s.distance(start) for s in path if s.tick > tick and s.node > start.node), default=0)
            if moved < 10:
                raise RuntimeError(f"unit {unit} displaced only {moved:.2f} m after {tick}")
        pairs.add((peer, driver))
    if len(pairs) < 2 or f"Movement route {ROUTE} blocked at node 26 after three detours" in events:
        raise RuntimeError(f"expected two completed encounters without exhausting detours at 26, got {pairs}")
    print(f"G0 passed marker 26 with {len(pairs)} different pairs")


def check_parking(before, after):
    # The first berth still obstructs the other driver's reverse. The second
    # must be in progress at save time and wake that driver after the reload.
    offer = re.compile(r"Movement route Route\.car22 unit (\d+) yielding to Route\.car22 node 17 at (.+)")
    attempts = [(i, m[1], m[2]) for i, line in enumerate(before) if (m := offer.fullmatch(line))]
    if len(attempts) != 2:
        raise RuntimeError(f"expected two parking attempts at marker 17, got {attempts}")
    (first, peer, place), (second, retry, new_place) = attempts
    if peer != retry or place == new_place or (
            f"Movement route {ROUTE} resuming its route after yielding" not in before[first + 1:second]):
        raise RuntimeError("the yielding driver did not abandon the obstructing berth and try another")
    prefix = f"Movement route {ROUTE} replanning node 17 after unit {peer} parked tick "
    wake = [line for line in before[second + 1:] if line.startswith(prefix)]
    if (len(wake) != 1 or not 6900 < int(wake[0].split()[-1]) < 7000
            or [line for line in after if line.startswith(prefix)] != wake
            or any(offer.fullmatch(line) for line in after)):
        raise RuntimeError("missing, delayed or restarted parking manoeuvre on reload")
    # Identify the waiting driver before the second offer. Another car can
    # target the same marker later and must not count as a successful exit.
    waiting = [path[-1] for path in tracks(before[:second]).values() if path[-1].node == 17]
    if len(waiting) != 1 or waiting[0].unit == int(peer):
        raise RuntimeError("ambiguous waiting driver at marker 17")
    start = waiting[0]
    tick = int(wake[0].split()[-1])
    resumed = [s for line in after if (s := read(line)) and s.unit == start.unit and s.tick > tick]
    if max((s.distance(start) for s in resumed), default=0) < 1:
        raise RuntimeError("no departure on the interrupted leg after parking")
    print(wake[0])


def check_free_patrol(before, after):
    # Spawn order is stable within the free level. The escort uses different
    # unit numbers. Compare the next assigned markers in the last sample
    # against the control run, then check actual motion in the replay.
    original = tracks(before)
    replay = tracks(after)
    for (unit, path), target in zip(original.items(), (23, 18, 17, 19)):
        samples = [s for s in path if s.tick >= 10160]
        if ([s.tick for s in samples] != list(range(10160, 10260, 20))
                or samples != replay.get(unit) or samples[-1].node < target):
            raise RuntimeError(f"unit {unit} did not reproduce a moving patrol through target {target}")
        moved = max(s.distance(samples[0]) for s in samples)
        if moved < 1:
            raise RuntimeError(f"unit {unit} remained stationary after load")
        print(f"04D unit {unit} targeting {samples[-1].node}, displacement {moved:.2f} m")


def replay_patrol(folder, lab, mod, tick, check):
    folder.mkdir()
    branch = folder / "decision.branch"
    run(folder / "write.log", [*lab, f"--movement-archive-write={branch}", *mod, "--at-tick", str(tick)])
    original = branch.read_bytes()
    run(folder / "read.log", [*lab, f"--movement-archive-read={branch}", *mod])
    before, after = lines(folder / "write.log"), lines(folder / "read.log")
    if original != branch.read_bytes() or f"movement branch recorded through tick {tick + 100}" not in before:
        raise RuntimeError(f"missing or modified reference at {tick}")
    if not any(row.startswith(f"retail movement branch PASS tick={tick + 100} ") for row in after):
        raise RuntimeError(f"incomplete 100-tick checkpoint replay at {tick}")
    check(before, after)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "game", "logs"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    folder = args.logs.resolve()
    folder.mkdir(parents=True)
    lab = [args.lab.resolve(), args.retail.resolve() / "Level.04D"]
    mod = ["--mod-dir", args.pack.resolve()]
    os.environ.update(RR2NW_PROFILE_ROUTES="1", RR2NW_ROUTE_TRACE=WAGONS)
    replay_patrol(folder / "wagons", [args.lab.resolve(), args.retail.resolve() / "Level.02N"],
                  mod, WAGON_SAVE, check_wagons)
    os.environ["RR2NW_ROUTE_TRACE"] = ROUTE
    replay_patrol(folder / "park-replay", lab, mod, 6900, check_parking)
    replay_patrol(folder / "pass-archive", lab, mod, 10160, check_free_patrol)
    scene = folder / "g0"
    scene.mkdir()
    os.environ["RR2NW_NAV_CACHE"] = str(scene / "cache")
    run(scene / "console.log", [args.game.resolve(), "--new-movement", "--start-level", "Level.04D",
        "--skip-level-briefing", "--data-dir", args.retail.resolve(), *mod, "--settings-file", scene / "settings.ini",
        "--save-dir", scene / "slots", "--diagnostics-dir", scene, "--actek-escort-smoke"])
    check_convoy(scene)


if __name__ == "__main__":
    main()
