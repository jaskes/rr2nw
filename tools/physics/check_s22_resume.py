"""Replay a pending player button repeat and finish S22 from a real save slot."""

import argparse
import os
from pathlib import Path
import re

from check_traffic_detours import lines, run


def check_branch(lab, retail, pack, folder, mode, tick):
    # Save one tick after pressing the button. The lab checks that the
    # event exists before writing and compares the next 100 ticks on read.
    folder = folder / mode
    folder.mkdir()
    branch = folder / "held.branch"
    before, after = folder / "write.log", folder / "read.log"
    run(before, [lab, retail / "Level.03N", f"--movement-s22-{mode}-archive-write={branch}",
                 "--mod-dir", pack, "--at-tick", str(tick)])
    original = branch.read_bytes()
    if f"movement branch recorded through tick {tick + 100}" not in lines(before):
        raise RuntimeError("S22 did not record the requested interval")
    run(after, [lab, retail / "Level.03N", f"--movement-archive-read={branch}", "--mod-dir", pack])
    if original != branch.read_bytes() or not any(
            row.startswith(f"retail movement branch PASS tick={tick + 100} ") for row in lines(after)):
        raise RuntimeError("held-button replay did not reproduce the 100 reference ticks")
    print(f"S22 {mode} replayed through tick {tick + 100}", flush=True)


def check_restored_input(log):
    # A nonzero counter on the first frame alone does not prove that a
    # second input was accepted. Read only post-load samples.
    shots = [int(m[1]) for row in log if (m := re.match(r"S22 tick=.* shots=(\d+) hits=", row))]
    if not shots or shots[-1] <= shots[0]:
        raise RuntimeError("no new player actions after restoring S22")


def check_client(game, retail, pack, folder):
    slots = folder / "slots"
    slot = slots / "Slot0.rr2save"
    for mode in ("save", "load"):
        path = folder / mode
        path.mkdir()
        os.environ.pop("RR2NW_S22_SAVE_TICK", None)
        if mode == "save":
            os.environ["RR2NW_S22_SAVE_TICK"] = "4060"
        run(path / "console.log", [
            game, "--new-movement", "--start-level", "Level.03N", "--skip-level-briefing",
            "--data-dir", retail, "--mod-dir", pack, "--settings-file", path / "settings.ini",
            "--save-dir", slots, "--diagnostics-dir", path, "--s22-encounter-smoke", "sortie",
            f"--{mode}-slot", "1"])
        startup = lines(path / "rr2nw-startup.log")
        log = lines(path / "s22-encounter.log")
        if not {"graph_output=offscreen", "new_movement=1", "runtime_shutdown=clean"} <= set(startup):
            raise RuntimeError(f"expected a clean offscreen client in {mode}")
        if "S22 four robot objectives complete" not in log or not any(
                row.startswith("S22 reward received return_ticks=") for row in log):
            raise RuntimeError(f"incomplete S22 sortie in {mode}")
        if mode == "save":
            if "S22 saved world_tick=4061 pending_repeats=1" not in log:
                raise RuntimeError("missed the in-progress button repeat")
            original = slot.read_bytes()
            if not original:
                raise RuntimeError("empty S22 save")
        else:
            if original != slot.read_bytes() or not any(row.startswith("S22 restored unit=") for row in log):
                raise RuntimeError("expected the original occupied vehicle slot")
            if "s22_encounter=success project=ProjectS22 restored=1 reward=Artifact" not in startup:
                raise RuntimeError("no reward after restoring S22")
            check_restored_input(log)
        print(f"S22 {mode} completed with reward", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "game", "logs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--lab-only", action="store_true")
    args = parser.parse_args()
    folder = args.logs.resolve()
    folder.mkdir(parents=True)
    retail, pack = args.retail.resolve(), args.pack.resolve()
    check_branch(args.lab.resolve(), retail, pack, folder, "foot", 90)
    check_branch(args.lab.resolve(), retail, pack, folder, "input", 180)
    if not args.lab_only:
        check_client(args.game.resolve(), retail, pack, folder)


if __name__ == "__main__":
    main()
