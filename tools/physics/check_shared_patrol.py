"""Replay a shared wagon patrol on 02N and check the 04D patrol with and without the G0 escort."""

import argparse
from itertools import combinations
import os
from pathlib import Path
import re

from check_traffic_detours import lines, run, trace_reader


WAGONS = "ma.route.tank25"
WAGON_SAVE = 1220
MERGE_SAVE = 3140
MERGE_WAIT = re.compile(r"Movement route ma\.route\.tank25 waiting before turn node 6 unit (\d+) tick (\d+)")
DETOUR_SAVE = 6116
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


def merge_queue(events):
    held = [(int(m[1]), int(m[2])) for row in events if (m := MERGE_WAIT.fullmatch(row))]
    if len(held) < 2:
        raise RuntimeError("missing the queue before the 02N merge")
    follower, start = held[0]
    end = held[-1][1]
    if held != [(follower, tick) for tick in range(start, end + 1)]:
        raise RuntimeError("the waiting wagon restarted before the turn was clear")
    return follower, start, end


def check_merge_client(scene):
    startup = lines(scene / "rr2nw-startup.log")
    if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean",
            "patrol_audit=observed ticks=8400"} <= set(startup):
        raise RuntimeError("incomplete 02N patrol audit")
    events = lines(scene / "console.log")
    follower, start, end = merge_queue(events)
    # In the game the driver builds another path while occupying the turn.
    fit = re.compile(r"Movement route ma\.route\.tank25 fitting detour tick (\d+) unit (\d+)")
    if not any(start < int(m[1]) < end and int(m[2]) != follower
               for row in events if (m := fit.fullmatch(row))):
        raise RuntimeError("missing the leader's replan during the merge hold")
    read_wagon = trace_reader(WAGONS)
    passed = {s.unit for row in events if (s := read_wagon(row)) and s.tick > end and s.node >= 8}
    if len(passed) != 2 or follower not in passed:
        raise RuntimeError("both wagons must clear the turn and the following climb")
    print(f"02N client held wagon {follower} through the replan, ticks {start} to {end}")


def check_shared_exits(scene):
    # Separate route names share a turn at the loop boundary. Count actual
    # transitions so a wrapped marker number cannot look like a failure.
    rows = [dict(field.split("=", 1) for field in line.split()[1:])
            for line in lines(scene / "patrol-audit.log") if line.startswith("route-audit actor=")]
    problems = []
    # WP.09 enters marker 42 and exits to 0. WP.10 enters 41 and exits
    # to 42. Both must have completed the loop, not merely reached the bend.
    for actor, minimum in (("WP.09", 43), ("WP.10", 43), ("WP.32", 6), ("WP.32a", 6)):
        found = [r for r in rows if r["actor"] == actor]
        if len(found) != 1:
            raise RuntimeError(f"missing or duplicate patrol {actor}")
        r, = found
        if (r["state"] != "active" or int(r["last_seen"]) != 8400
                or int(r["marker_changes"]) < minimum or float(r["sampled_min_up"]) <= 0):
            problems.append(f"{actor} {r['state']} after {r['marker_changes']} transitions")
    if problems:
        raise RuntimeError("02N crossing incomplete: " + ", ".join(problems))
    print("02N both wagons cleared the bridge and both patrols left the shared turn")


def check_merge(before, after):
    # One wagon is reversing after marker 6. The second waits outside
    # the turn and starts forward again within the recorded branch.
    read_wagon = trace_reader(WAGONS)
    _, start, end = merge_queue(before)
    if not start < MERGE_SAVE < end:
        raise RuntimeError("the checkpoint must fall inside the merge hold")

    def samples(events):
        held = [(int(m[1]), int(m[2])) for row in events if (m := MERGE_WAIT.fullmatch(row)) and int(m[2]) >= MERGE_SAVE]
        moving = [s for row in events if (s := read_wagon(row)) and s.tick >= MERGE_SAVE]
        return held, moving

    held, moving = samples(before)
    if not held or held[0][1] != MERGE_SAVE or samples(after) != (held, moving):
        raise RuntimeError("expected the same merge hold and release across the reload")
    follower = held[0][0]
    rear = [s for s in moving if s.unit == follower]
    front = [s for s in moving if s.unit != follower]
    ticks = list(range(MERGE_SAVE, MERGE_SAVE + 100, 20))
    if (len({s.unit for s in front}) != 1 or [s.tick for s in front] != ticks
            or any(s.node != 7 for s in front) or not any(s.speed < -0.1 for s in front)):
        raise RuntimeError("missing the leading wagon's reversing turn")
    # Holds are traced every tick. Driving samples arrive every 20 ticks.
    if ([s.tick for s in rear] != [tick for tick in ticks if tick > end] or len(rear) < 2
            or any(s.node != 6 or s.speed <= 0 for s in rear) or rear[0].distance(rear[-1]) < 3):
        raise RuntimeError("the second wagon did not leave the queue and drive forward")
    print(f"02N wagon {follower} resumed after the merge hold at tick {rear[0].tick}")


def check_convoy(scene, *, legacy_encounters=False):
    startup = set(lines(scene / "rr2nw-startup.log"))
    if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean",
            "actek_escort=success project=ProjectG0"} <= startup:
        raise RuntimeError("G0 did not finish in the offscreen physical client")
    events = lines(scene / "console.log")
    patrol = tracks(events)
    for path, target in zip(patrol.values(), (32, 27, 25, 26)):
        if path[-1].node < target:
            raise RuntimeError(f"unit {path[-1].unit} fell behind the G0 control at target {target}")
    if not legacy_encounters:
        check_turn_exit(events)
        previous = 0
        for unit, path in patrol.items():
            approach = next((s for s in path if s.node == 26), None)
            exit_sample = next((s for s in path if s.node == 27), None)
            if not approach or not exit_sample or not previous < approach.tick < exit_sample.tick:
                raise RuntimeError(f"unit {unit} missed its turn through marker 26")
            previous = exit_sample.tick
            if max((s.distance(approach) for s in path if s.tick >= previous), default=0) < 10:
                raise RuntimeError(f"unit {unit} did not leave the marker 26 approach")
        if any(row.startswith(f"Movement route {ROUTE} ") and
               ("blocked at node" in row or "yielding to " in row) for row in events):
            raise RuntimeError("G0 patrol required a parking manoeuvre or exhausted detours")
        print("G0 cleared marker 26 in convoy order with no parking manoeuvres")
        return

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


def check_turn_queue(before, after):
    # The bypass returns to marker 16 across its own exit. The lead and
    # the second car should already be clear at the old parking checkpoint.
    units = list(tracks(before))
    wait = re.compile(r"Movement route Route\.car22 waiting before turn node 16 unit (\d+) tick (\d+)")

    def waiting(events, start):
        return [(int(m[1]), int(m[2])) for row in events if (m := wait.fullmatch(row)) and int(m[2]) >= start]

    if {u for u, _ in waiting(before, 0)} != set(units[1:]):
        raise RuntimeError("expected all three followers to queue before the reversing turn")
    if any("yielding to Route.car22 node 17 " in row for row in before):
        raise RuntimeError("patrol entered the reversing lane and had to park at marker 17")
    expected = [(units[-1], tick) for tick in range(6900, 7000)]
    if waiting(before, 6900) != expected or waiting(after, 0) != expected:
        raise RuntimeError("last driver did not keep the queue through the reload")
    replay = [s for row in after if (s := read(row))]
    if replay != [s for row in before if (s := read(row)) and s.tick >= 6900]:
        raise RuntimeError("turn traffic changed after reloading the queue")
    for unit, target in zip(units, (19, 17, 16)):
        path = [s for s in replay if s.unit == unit]
        # A reversing car may cross its position at reload. Require a metre
        # between two actual poses, never a sum of small oscillations.
        if ([s.tick for s in path] != list(range(6900, 7000, 20)) or path[-1].node < target
                or not any(a.distance(b) >= 1 for a, b in combinations(path, 2))):
            raise RuntimeError(f"unit {unit} did not continue through the queued turn toward {target}")
    if any(s.unit == units[-1] for s in replay):
        raise RuntimeError("last driver tried to move through the queue")
    print(f"04D unit {units[-1]} waited at marker 16 while the three leaders continued")


def check_turn_exit(before):
    # Follow actual unit identities to the next two markers. A turn wait
    # without a release, an overtake, or one moving car cannot pass.
    previous = (0, 0)
    for unit, path in tracks(before).items():
        times = tuple(next((s.tick for s in path if s.node == target), 0) for target in (17, 18))
        if not (previous[0] < times[0] < times[1] and previous[1] < times[1] < 10160):
            raise RuntimeError(f"unit {unit} failed to clear the turn in convoy order at {times}")
        previous = times
        print(f"04D unit {unit} headed for markers 17 and 18 at ticks {times}")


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


def check_detour(before, after):
    # Save after a completed sector could not reach the marker and while
    # the driver is still examining ways to enter it. No wall clock gates.
    prefix = "Movement route Route.car2 "
    wait = re.compile(re.escape(prefix) + r"fitting detour tick (\d+) unit (\d+)")
    queued = re.compile(re.escape(prefix) + r"queued node 52 tick (\d+) tiles (\d+)")

    def events(log, pattern):
        return [(int(m[1]), int(m[2])) for row in log if (m := pattern.fullmatch(row))]

    pauses = events(before, wait)
    resumed = events(after, wait)
    if (not resumed or resumed[0][0] != DETOUR_SAVE
            or (DETOUR_SAVE - 1, resumed[0][1]) not in pauses
            or resumed != [event for event in pauses if event[0] >= DETOUR_SAVE]):
        raise RuntimeError("the checkpoint missed the detour or changed its remaining trials")
    grids = events(before, queued)
    later = events(after, queued)
    if (len(grids) != 2 or later != grids[1:] or not grids[0][0] < DETOUR_SAVE
            or later[0][0] <= resumed[-1][0] or later[0][1] <= grids[0][1]):
        raise RuntimeError("expected the same wider sector after the entry search")
    print(f"04D loaded unit {resumed[0][1]} fitting an entry, requested {later[0][1]} tiles at {later[0][0]}")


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


def run_client(args, scene, level, mod, *checks):
    scene.mkdir()
    os.environ["RR2NW_NAV_CACHE"] = str(scene / "cache")
    run(scene / "console.log", [args.game.resolve(), "--new-movement", "--start-level", level,
        "--skip-level-briefing", "--data-dir", args.retail.resolve(), *mod, "--settings-file", scene / "settings.ini",
        "--save-dir", scene / "slots", "--diagnostics-dir", scene, *checks])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "game", "logs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--legacy-encounters", action="store_true",
                        help="check the two parking scenarios in a pre-queue control build")
    parser.add_argument("--merge-client", action="store_true",
                        help="also check the queue across the 02N game client's path rebuild")
    parser.add_argument("--merge-replay", action="store_true",
                        help="also reload the 02N queue as a wagon reverses to leave a shared turn")
    parser.add_argument("--detour-replay", action="store_true",
                        help="also reload the 04D driver while fitting a turn against a completed sector")
    args = parser.parse_args()
    folder = args.logs.resolve()
    folder.mkdir(parents=True)
    lab = [args.lab.resolve(), args.retail.resolve() / "Level.04D"]
    mod = ["--mod-dir", args.pack.resolve()]
    os.environ.update(RR2NW_PROFILE_ROUTES="1", RR2NW_ROUTE_TRACE=WAGONS)
    replay_patrol(folder / "wagons", [args.lab.resolve(), args.retail.resolve() / "Level.02N"],
                  mod, WAGON_SAVE, check_wagons)
    if args.merge_replay:
        replay_patrol(folder / "merge", [args.lab.resolve(), args.retail.resolve() / "Level.02N"],
                      mod, MERGE_SAVE, check_merge)
    if args.detour_replay:
        os.environ["RR2NW_ROUTE_TRACE"] = "Route.car2"
        replay_patrol(folder / "detour", lab, mod, DETOUR_SAVE, check_detour)
    os.environ["RR2NW_ROUTE_TRACE"] = ROUTE
    replay_patrol(folder / "park-replay", lab, mod, 6900,
                  check_parking if args.legacy_encounters else check_turn_queue)
    replay_patrol(folder / "pass-archive", lab, mod, 10160, check_free_patrol)
    scene = folder / "g0"
    run_client(args, scene, "Level.04D", mod, "--actek-escort-smoke")
    if not args.legacy_encounters:
        check_turn_exit(lines(folder / "pass-archive" / "write.log"))
    check_convoy(scene, legacy_encounters=args.legacy_encounters)
    if args.merge_client:
        os.environ["RR2NW_ROUTE_TRACE"] = WAGONS
        scene = folder / "merge-client"
        run_client(args, scene, "Level.02N", mod, "--audit-patrols", "8400")
        check_merge_client(scene)
        check_shared_exits(scene)


if __name__ == "__main__":
    main()
