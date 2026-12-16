"""Check both directions of a three-vehicle encounter in the packaged S02 start."""

import argparse
import os
from pathlib import Path
import re
import shutil

from check_shared_patrol import WAGONS
from check_traffic_detours import lines, run, trace_reader


def check_queue(folder):
    startup = lines(folder / "rr2nw-startup.log")
    if not {"startup_load_slot=2", "new_movement=1", "graph_output=offscreen",
            "runtime_shutdown=clean"} <= set(startup) or not any(
            s.startswith("walk_to_centre=success ") and " project=ProjectS02 " in s
            and " landed_and_exited=" in s for s in startup):
        raise RuntimeError("expected a clean S02 run from slot 2 through landing and dismount")

    events = lines(folder / "console.log")
    # The same oncoming driver should pass the two wagons in turn. The
    # second must wait for the first to park, then negotiate its own berth.
    offer = re.compile(r"Movement route ma\.route\.tank6 early passage unit (\d+) "
                       r"yielding to unit (\d+) node ([67]) tick (\d+)")
    pairs = [tuple(map(int, m.groups())) for line in events if (m := offer.fullmatch(line))]
    if (len(pairs) != 2 or pairs[0][0] == pairs[1][0] or pairs[0][1] != pairs[1][1]
            or [p[2] for p in pairs] != [6, 7]):
        raise RuntimeError(f"expected two distinct wagons yielding to one driver, got {pairs}")
    parked = 0
    for unit, _, node, tick in pairs:
        prefix = f"Movement route ma.route.tank6 resuming node {node} after unit {unit} parked tick "
        wakes = [int(line.split()[-1]) for line in events if line.startswith(prefix)]
        if len(wakes) != 1 or not parked < tick < wakes[0]:
            raise RuntimeError(f"overlapping or unfinished parking at node {node}, got {wakes}")
        parked = wakes[0]

    # Releasing the priority driver alone can leave both wagons waiting.
    read = trace_reader(WAGONS)
    samples = [s for line in events if (s := read(line))]
    for (unit, _, _, tick), marker in zip(pairs, (5, 4)):
        before = [s for s in samples if s.unit == unit and s.tick < tick]
        after = [s for s in samples if s.unit == unit and s.tick > parked]
        if (not before or before[-1].node != marker or not after or after[-1].node <= marker
                or after[0].distance(after[-1]) < 10):
            raise RuntimeError(f"wagon {unit} did not continue through marker {marker}")
        print(f"Wagon {unit} targeting {after[-1].node}, displacement {after[0].distance(after[-1]):.2f} m")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "playtest", "logs"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    package = args.playtest.resolve()
    folder = args.logs.resolve()
    slots = folder / "slots"
    folder.mkdir(parents=True)
    slots.mkdir()
    for name in ("Slot0.rr2save", "Slot1.rr2save"):
        shutil.copyfile(package / "saves-s02" / name, slots / name)
    os.environ.update(RR2NW_PROFILE_ROUTES="1", RR2NW_ROUTE_TRACE=WAGONS,
                      RR2NW_NAV_CACHE=str(folder / "cache"))
    run(folder / "console.log", [package / "rr2nw.exe", "--new-movement", "--start-level", "Level.02N",
        "--skip-level-briefing", "--data-dir", args.retail.resolve(), "--mod-dir", package / "placement",
        "--settings-file", folder / "settings.ini", "--save-dir", slots, "--diagnostics-dir", folder,
        "--load-slot", "2", "--walk-to-centre-smoke", "Magician.Recruit.0",
        "--land-issued-rotor", "Taxi.Attr.vhl_hel"])
    check_queue(folder)


if __name__ == "__main__":
    main()
