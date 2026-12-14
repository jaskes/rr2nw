"""Check that a retail traffic detour survives a reload and a negotiated stop ends in a pass."""

import argparse
import math
import os
from pathlib import Path
import re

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


def check_passing(folder):
    startup = lines(folder / "rr2nw-startup.log")
    if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean"} <= set(startup):
        raise RuntimeError("expected a clean offscreen physical client")
    if not any(row.startswith("s22_encounter=success project=ProjectS22 reward=Artifact ") for row in startup):
        raise RuntimeError("S22 reward missing")
    events = lines(folder / "console.log")
    # The peer can change when another patrol clears the junction sooner.
    # Bind the wake-up and the arrival to the unit and node in this offer.
    waiting = re.compile(r"Movement route (\S+) unit (\d+) yielding to jeep_03 node (\d+) ")
    motion = re.compile(r"Movement route trace jeep_03 tick (\d+) target \d+ x ([-.\d]+) z ([-.\d]+) .* unit (\d+)$")
    position = None
    for index, row in enumerate(events):
        if match := motion.match(row):
            position = match
        if offer := waiting.match(row):
            break
    else:
        raise RuntimeError("no unit offered to yield to jeep_03")
    if not position:
        raise RuntimeError("no jeep_03 trace before the meeting")
    route, peer, node = offer.groups()
    if peer == position[4]:
        raise RuntimeError("expected two distinct participants")
    message = f"Movement route jeep_03 replanning node {node} after unit {peer} parked tick "
    wake = next((i for i in range(index + 1, len(events)) if events[i].startswith(message)), None)
    if wake is None:
        raise RuntimeError("priority driver did not reconsider the route after parking")
    if f"Movement route jeep_03 blocked at node {node} after three detours" not in events[index + 1:wake]:
        raise RuntimeError("expected a blocked driver before the parking notification")
    later = events[wake + 1:]
    if f"Movement route {route} resuming its route after yielding" not in later:
        raise RuntimeError("the yielding jeep did not resume its own route")
    if f"Movement route jeep_03 reached node {node} after obstruction by unit {peer}" not in later:
        raise RuntimeError("priority driver failed to reach the interrupted patrol marker")

    def distance(match):
        return math.hypot(float(match[2]) - float(position[2]), float(match[3]) - float(position[3]))

    moved = max((distance(m) for row in later if (m := motion.match(row)) and m[4] == position[4]), default=0)
    # At least one 32 m street tile of physical displacement in this fixture.
    if moved < 32:
        raise RuntimeError(f"priority jeep moved only {moved:.2f} m after the meeting")
    print(f"S22 reward received, {route} and jeep_03 resumed, maximum displacement from meeting {moved:.2f} m")


def run(log, command):
    with log.open("xb") as output:
        if run_game_check(command, output=output).returncode:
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
    check_passing(scene)


if __name__ == "__main__":
    main()
