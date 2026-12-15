"""Check three walkers at a shared turnaround on 03N and during both branches of S22."""

import argparse
from collections import defaultdict
from itertools import groupby
import os
from pathlib import Path
import re

from check_s22_resume import check_client
from check_shared_patrol import replay_patrol
from check_traffic_detours import lines, trace_reader


ROUTE = "def.rb39"
SAVE_TICK = 6040
read = trace_reader(ROUTE)
hold = re.compile(r"Movement route def\.rb39 waiting before spur node 15 unit (\d+) tick (\d+)")


def samples(events, start=0):
    for line in events:
        if sample := read(line):
            if sample.tick >= start:
                yield sample.tick, sample.unit, sample
        elif match := hold.fullmatch(line):
            if int(match[2]) >= start:
                yield int(match[2]), int(match[1]), None


def check_patrol(events):
    for line in events:
        if line.startswith((f"Movement route {ROUTE} blocked", f"Movement route {ROUTE} stalled")):
            raise RuntimeError(line)
    paths, waits = defaultdict(list), defaultdict(list)
    for tick, unit, sample in samples(events):
        if sample is None:
            waits[unit].append(tick)
        else:
            paths[unit].append(sample)
    if len(paths) != 3 or len(waits) != 2 or not waits.keys() <= paths.keys():
        raise RuntimeError(f"expected three walkers and two waiting, got {list(paths)} and {list(waits)}")
    visits = []
    for unit, path in paths.items():
        # Retain each authored target through the repeat boundary. A unit
        # stopped near the end of the lane has not cleared the junction.
        legs = [next(group) for _, group in groupby(path, key=lambda s: s.node)]
        start = next((i for i, s in enumerate(legs) if s.node == 15), len(legs))
        turn = legs[start:start + 6]
        if [s.node for s in turn] != [15, 16, 0, 1, 2, 3]:
            raise RuntimeError(f"walker {unit} did not complete the return via the original markers")
        entered, left = turn[1].tick, turn[-1].tick
        if unit in waits and max(waits[unit]) >= entered:
            raise RuntimeError(f"walker {unit} held inside the lane")
        if max((s.distance(turn[-1]) for s in path if s.tick > left), default=0) < 1:
            raise RuntimeError(f"walker {unit} failed to leave the exit")
        visits.append((entered, left, unit))
    visits.sort()
    for (_, clear, _), (entered, _, unit) in zip(visits, visits[1:]):
        if entered < clear or not any(t < clear for t in waits.get(unit, [])):
            raise RuntimeError(f"walker {unit} did not wait for the preceding walker")
    print("S22 entrance and departure ticks", visits)


def check_resume(before, after):
    check_patrol(before)
    check_patrol(after)
    # The S22 input checkpoint is at 4061. The two clients can finish
    # the player journey at different times. Compare the common interval.
    original, restored = (list(samples(log, 4080)) for log in (before, after))
    last = min(original[-1][0], restored[-1][0])
    common = [s for s in original if s[0] <= last]
    if common != [s for s in restored if s[0] <= last]:
        raise RuntimeError("walker positions, speeds, targets or holds changed on S22 reload")
    for tick, group in groupby(common, key=lambda s: s[0]):
        if len({u for _, u, _ in group}) != 3:
            raise RuntimeError(f"incomplete walker sample at {tick}")
    if len(common) != 3 * len(range(4080, last + 1, 20)):
        raise RuntimeError("gaps in the S22 patrol trace")
    print(f"S22 matched {len(common)} samples through tick {last}")


def check_queue(before, after):
    replay = list(samples(after, SAVE_TICK))
    if list(samples(before, SAVE_TICK)) != replay:
        raise RuntimeError("patrol or queue changed after load")
    waiting = {u for t, u, s in replay if t == SAVE_TICK and s is None}
    lead = [s for t, u, s in replay if t == SAVE_TICK and s and s.node == 2]
    if len(waiting) != 2 or len(lead) != 1:
        raise RuntimeError("expected two waiting on load and one returning")
    clear = next((t for t, u, s in replay if u == lead[0].unit and s and s.node == 3), None)
    if not clear or any(s and t < clear and u in waiting for t, u, s in replay):
        raise RuntimeError("queue moved before the returning walker cleared the lane")
    # The last walker can close up after the front walker starts. Only
    # the front walker may leave the queue at the instant of release.
    held = {u for t, u, s in replay if t == clear and s is None}
    if len(held) != 1 or not held <= waiting:
        raise RuntimeError("expected one walker to remain stopped at release")
    driver = (waiting - held).pop()
    released = [s for t, u, s in replay if u == driver and s]
    if not released or released[0].tick != clear or not any(s.distance(released[0]) > .1 for s in released[1:]):
        raise RuntimeError("the front walker did not resume after loading")
    if any(s and u in held and s.node != 15 for t, u, s in replay):
        raise RuntimeError("the last walker entered the lane with the front walker")
    print(f"03N loaded two queued walkers and released unit {driver} at {clear}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "game", "logs"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    folder = args.logs.resolve()
    folder.mkdir(parents=True)
    retail, pack = args.retail.resolve(), args.pack.resolve()
    os.environ.update(RR2NW_PROFILE_ROUTES="1", RR2NW_ROUTE_TRACE=ROUTE)
    lab = [args.lab.resolve(), retail / "Level.03N"]
    replay_patrol(folder / "queue", lab, ["--mod-dir", pack], SAVE_TICK, check_queue)
    os.environ["RR2NW_NAV_CACHE"] = str(folder / "cache")
    check_client(args.game.resolve(), retail, pack, folder)
    check_resume(lines(folder / "save/console.log"), lines(folder / "load/console.log"))


if __name__ == "__main__":
    main()
