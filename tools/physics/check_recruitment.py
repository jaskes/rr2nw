"""Check physical recruitment and an explicitly silent briefing in the 01N retail client."""
import argparse
from collections import defaultdict
import os
from pathlib import Path
import re

from run_game_check import run_game_check


def run(args, case, *options):
    folder = args.logs.resolve() / case
    folder.mkdir(parents=True)
    command = [args.game.resolve(), "--new-movement", "--start-level", "Level.01N",
               "--skip-level-briefing", "--data-dir", args.retail.resolve(), "--mod-dir", args.pack.resolve(),
               "--diagnostics-dir", folder, "--save-dir", folder / "saves",
               "--settings-file", folder / "settings.ini", *options]
    with (folder / "console.log").open("wb") as output:
        result = run_game_check(command, output=output)
    if result.returncode:
        raise RuntimeError(f"{case} exited with {result.returncode}, see {folder}")
    lines = (folder / "rr2nw-startup.log").read_text(encoding="utf-8", errors="replace").splitlines()
    fields = dict(line.split("=", 1) for line in lines if "=" in line)
    if any(fields.get(k) != v for k, v in (("graph_output", "offscreen"), ("new_movement", "1"),
                                            ("runtime_shutdown", "clean"))):
        raise RuntimeError(f"{case} did not complete in the offscreen movement client")
    return fields


def check_visits(fields, visits):
    # The engine also tests the admission API before play. Count only changes since startup.
    def counters(phase):
        return list(map(int, fields["recruit_center_admission_" + phase].split("/")))

    before, after = counters("initial"), counters("final")
    delta = [end - start for start, end in zip(before, after)]
    if len(before) != 8 or len(after) != 8 or delta != [0, visits, visits, 1, visits - 1, 0, visits, 0]:
        raise RuntimeError(f"unexpected recruitment counters {before} -> {after}")
    if "mission_map_probe" in fields or not fields["recruit_center_last_mission"].startswith(
            "Recruit.Outsider/Mission/1/73/"):
        raise RuntimeError("expected the live 01N mission and its 73 objects")
    if int(fields["presentation_trace_count"]) != visits + 1 or any(
            fields[f"presentation_trace_{i}"] != f"{i + 1}|center-admission|no-video|omitted|"
            for i in range(1, visits + 1)):
        raise RuntimeError("expected one silent presentation decision per physical visit")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "game", "logs"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    walk = run(args, "walk", "--walk-to-centre-smoke", "Recruit.Outsider")
    check_visits(walk, 2)
    if not re.fullmatch(r"success centre=Recruit\.Outsider project=Mission walk_ticks=[1-9]\d* "
                        r"assigned_at_start=1 revisit=1", walk["walk_to_centre"]):
        raise RuntimeError("the first entry must assign the mission before the walk back")
    print(walk["walk_to_centre"], flush=True)

    # No return to the centre here. A direct order must still leave the authored patrol running.
    os.environ.update(RR2NW_PROFILE_ROUTES="1", RR2NW_ROUTE_TRACE="ngt_r_12")
    order = run(args, "order", "--check-unit-order", "Rbt_Patrol.01 3650 157 -3700 2")
    check_visits(order, 1)
    log = (args.logs / "order" / "console.log").read_text(encoding="utf-8", errors="replace")
    nodes = defaultdict(set)
    for node, unit in re.findall(r"^Movement route trace ngt_r_12 tick \d+ .* node (\d+) unit (\d+)", log, re.M):
        nodes[unit].add(node)
    if order["unit_order"] != "success arrived=Rbt_Patrol.01" or not any(
            {"0", "1"} <= visited for visited in nodes.values()):
        raise RuntimeError("expected walker arrival and a night patrol moving between nodes")
    print(order["unit_order"], "ngt_r_12 crossed between nodes 0 and 1")


if __name__ == "__main__":
    main()
