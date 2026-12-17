"""Run off-route orders on populated retail maps and reload active orders in fresh processes."""
import argparse
from pathlib import Path
from run_game_check import run_game_check


# Native world coordinates. The selector identifies the actor, never the path.
CASES = (
    ("01D-falcon", "FP_Falcon.11", "2058 94 -1042 .4"),
    ("01D-track-deck-bend", "HiwayRace.01", "3863.5 214.25 -2745.2 .75 record-moving"),
    ("01D-quarry-climb", "Buldoser.03", "3260 40 -2360 1 record-moving"),
    ("01D-walker-deck-joint", "Rbt_Patrol.01", "3610 157 -3700 2 hold"),
    ("01N-falcon", "FP_Falcon.21", "3205 313 -1940 .4"),
    ("01N-fast-track-deck-bend", "HiwayRace.02", "3756 181.25 -3434.35 .75"),
    ("01N-quarry-climb", "Buldoser.05", "3760 41.25 -3040 1"),
    ("01N-walker-deck-joint", "Rbt_Patrol.01", "3650 157 -3700 2 record-moving"),
    # Cross the foot of the spaceport ramp. Y is measured on the road at the far patrol marker.
    ("01N-walker-ramp-edge", "Rbt_Patrol.06", "3635.997 34.49964 -4371.502 3 hold"),
    ("02D-dragon", "k.unit.mdef.ap00", "2860 147 -3335 .4"),
    ("02N-dragon", "k.unit.mdef.ap00", "2890 148 -3337 .4"),
    ("02D-knight-descent", "KP.134", "1824 67.5 -2700.75 .6 record-moving"),
    ("02N-knight-diagonal", "KP.134", "1825.5 67.5 -2697.25 .7"),
    ("02D-knight-front", "KP.134", "1810 67.5 -2689 .65 record-moving"),
    ("02N-knight-rear", "KP.134", "1810 67.5 -2713 .65 record-moving"),
    ("02D-knight-around", "KP.134", "1803.8 67.5 -2706.6 .65 record-moving"),
    ("02D-knight-return", "KP.134", "1804.5 67.5 -2693.5 .65"),
    ("02D-knight-isolated", "KP.134", "1800 67.5 -2701 .65 isolated-placement"),
    ("02N-knight-hillside", "KP.02", "2403.501 62.5 -2458.8 1"),
    ("02N-knight-paving-edge", "KP.09", "1961.55 68.75 -3531.57 .35 record-moving"),
    ("02N-paving-junction", "PP.95", "2265.71 65.15822 -2140.57 .35 record-moving"),
    ("02N-walk-off-paving", "PP.10", "1275 82.5 -3043 .6"),
    ("02N-walk-onto-paving", "PP.10", "1289 82.65822 -3047 .6"),
    ("03N-walker", "r.unit.rb00", "2492 60.25 -2438 .85"),
    ("03N-pedestrian-traffic", "s25:i.unit.ms25.mn00", "2783 61.25 -2670 .85"),
    ("03N-roller", "s22:i.unit.ms22.rl00", "2196 61.25 -2583 .8"),
    ("03N-jeep", "s25:m.unit.ms25.jp00", "2762 61.25 -2651 .85"),
    ("03N-jeep-arena-ramp", "s25:m.unit.ms25.jp00", "2888.8 75 -2683.2 1"),
    ("03N-jeep-arena-traffic", "s25:m.unit.ms25.jp00", "3193.58 75 -2590.23 6"),
    ("03N-jeep-wall", "s25:m.unit.ms25.jp00", "2759 61.25 -2642 .10 blocked-placement"),
    ("03N-jeep-wall-approach", "s25:m.unit.ms25.jp00", "2759 61.25 -2642 8 hold"),
    ("03N-jeep-wall-moving", "s25:m.unit.ms25.jp00", "2759 61.25 -2642 10 record-moving"),
    ("03N-jeep-divided", "s25:m.unit.ms25.jp00", "2771 61.25 -2707 8 record-moving"),
    ("03N-jeep-pocket", "s25:m.unit.ms25.jp00", "2762 61.25 -2640 .85 isolated-placement"),
    ("04D-pedestrian-post", "Patrol.Peop.37", "4128 42.5 -2991 2"),
    ("04D-dock", "Patrol.Peop.37", "4235 42.5 -3093 .35"),
    ("04D-enemy-tank", "g0:C.Unit.m0g2", "1454 128.75 -3581 .85"),
    ("04D-follow", "Patrol.Peop.37", "4235 42.5 -3093 .35 follow"),
    ("04D-duties", "Patrol.Peop.37", "4235 42.5 -3093 .35 duties"),
    ("04D-across-port", "Patrol.Peop.37", "4430 42.5 -3393 .45"),
    ("04D-port-hill", "Patrol.Peop.37", "3793.35 73.75 -3708.01 1 record-moving"),
    ("04D-lorry", "route:Route.car18", "4250 45 -3465 .75"),
    ("04D-boat", "Patrol.Boat.01", "2655 39.375 -2135 .45"),
    ("05D-road", "route:Route.car0", "3671 73.09 -3856 .65"),
    # A point order takes the supporting road height. The patrol file gives the robot's height.
    ("06N-walker-stop", "E.Unit.01G.robt0", "2688 150.25 -2156 1 hold"),
    ("06N-flyer", "E.Unit.05G.fly4", "1258 210 -4160 .30"),
    ("06N-torpedo", "E.Unit.1G.msl38", "949.386 0 -3536.638 1 hold"),
)


def run(command, log, marker, point=None):
    with log.open("wb") as output:
        result = run_game_check(command, output=output, point=point)
    with log.open(encoding="utf-8", errors="replace") as output:
        passed = next((line.strip() for line in output if line.startswith(marker)), None)
    if result.returncode or passed is None:
        print(f"FAIL {log.name} (exit {result.returncode})", flush=True)
        return False
    print(f"{log.stem}: {passed}", flush=True)
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "logs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--case", action="append", choices=[name for name, _, _ in CASES],
                        help="run the selected case with its reload check when available (repeatable)")
    args = parser.parse_args()
    args.logs.mkdir(parents=True, exist_ok=True)
    passed = True
    for case, actor, point in CASES:
        if args.case and case not in args.case:
            continue
        level = args.retail.resolve() / ("Level." + case.split("-")[0])
        pack = ["--mod-dir", str(args.pack.resolve())]
        command = [args.lab.resolve(), level, "--runtime-point-order=" + actor, *pack]
        checkpoint = point.endswith(" record-moving") or case in (
            "04D-dock", "04D-follow", "04D-duties", "04D-across-port", "06N-flyer"
        )
        branch = args.logs.resolve() / (case + ".branch")
        if checkpoint:
            command += ["--record", branch]
        marker = "unit-routines PASS " if case == "04D-duties" else "point-order PASS "
        if case == "04D-follow":
            marker = "follow-unit PASS "
        success = run(command, args.logs / (case + ".log"), marker, point)
        passed = passed and success
        if checkpoint and success:
            success = run([args.lab.resolve(), level, "--movement-archive-read=" + str(branch), *pack],
                          args.logs / (case + "-reload.log"), "retail movement branch PASS ")
            passed = passed and success
    return int(not passed)


if __name__ == "__main__":
    raise SystemExit(main())
