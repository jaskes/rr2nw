"""Prepare a fixed guideway with the native movement lab, then replay the course."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


# Preserve the exact precision printed by the native solver when resuming.
POSE = re.compile(r"^guideway (start )?node=(\d+)(?: tick=\d+)? body (\S+) rotation (\S+) velocity ")
STOP = re.compile(r"^guideway stopped node=(\d+) ")


def run(lab, level, pack, cache, mode, anchor):
    args = [str(lab), str(level), "--guideway-" + mode]
    if pack:
        args.extend(["--mod-dir", str(pack)])
    env = dict(os.environ, RR2NW_NAV_CACHE=str(cache))
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace", env=env) as child:
        try:
            if anchor:
                child.stdin.write(anchor + "\n")
            child.stdin.close()
            departure = anchor
            previous = None
            stopped = None
            passed = False
            for line in child.stdout:
                print(line, end="", flush=True)
                pose = POSE.match(line)
                if pose:
                    start, node, position, rotation = pose.groups()
                    next_node = int(node) + (0 if start else 1)
                    if not start:
                        previous = departure
                    departure = " ".join([str(next_node), *position.split(","), *rotation.split(",")])
                stop = STOP.match(line)
                if stop:
                    stopped = int(stop[1])
                if line.startswith("guideway-" + mode + " PASS "):
                    passed = True
            return child.wait() == 0 and passed, stopped, departure, previous
        except BaseException:
            child.kill()
            raise


def cook(args):
    if not args.cache:
        raise ValueError("cooking requires a writable --cache")
    cache = args.cache.resolve()
    cache.mkdir(parents=True, exist_ok=True)
    lab, level = args.lab.resolve(strict=True), args.level.resolve(strict=True)
    pack = args.mod_dir.resolve(strict=True) if args.mod_dir else None
    initial = args.from_pose.read_text(encoding="utf-8-sig").strip() if args.from_pose else None
    if initial is not None and len(initial.split()) != 8:
        raise ValueError("expected next_node com_x com_y com_z qx qy qz qw in the start file")
    anchor = initial
    last_cooked = 0
    while True:
        mode = "course-from" if anchor else "course"
        passed, stopped, departure, previous = run(lab, level, pack, cache, mode, anchor)
        if passed:
            if anchor != initial:
                # A restart at a marker loses the incoming velocity. Prove the
                # entire ordered course from the user's original departure.
                passed = run(lab, level, pack, cache,
                             "course-from" if initial else "course", initial)[0]
            if not passed:
                raise RuntimeError("continuous replay from the original departure failed")
            return
        if not departure or not stopped or int(departure.split()[0]) != stopped:
            raise RuntimeError("course stopped without a matching departure and blocked marker")
        if stopped <= last_cooked:
            raise RuntimeError(f"physical playback still blocked at marker {stopped}")
        print(f"Cooking marker {stopped} from the previous verified arrival", flush=True)
        trial = departure + ("\n" + previous if previous else "")
        if not run(lab, level, pack, cache, "plan-leg", trial)[0]:
            raise RuntimeError(f"could not drive a recording for marker {stopped}")
        last_cooked, anchor = stopped, departure


def verify_pack(args):
    if not args.mod_dir or args.from_pose:
        raise ValueError("pack verification requires --mod-dir and verifies every recorded approach")
    lab, level = args.lab.resolve(strict=True), args.level.resolve(strict=True)
    pack = args.mod_dir.resolve(strict=True)
    tracks = sorted((pack / "maps" / level.name.removeprefix("Level.") / "Navigation").glob("guideway-v2-*.poses"))
    if not tracks:
        raise ValueError("package contains no fixed guideway recordings for this level")
    route = (level / "Route/Pwr_Def/train_01.rt").read_text(encoding="ascii").splitlines()
    nodes = [line.strip()[1:-1].split(",") for line in route[2:] if line.strip().startswith("[")]
    if len(nodes) != int(route[1]):
        raise ValueError("retail route node count mismatch")
    by_position = {}
    for index, (x, _, z) in enumerate(nodes):
        by_position.setdefault((round(1000*float(x)), round(1000*float(z))), []).append(index)
    with tempfile.TemporaryDirectory(prefix="rr2nw-guideway-") as cache:
        env = dict(os.environ, RR2NW_NAV_CACHE=cache)
        for track in tracks:
            key = re.fullmatch(r"guideway-v2-(-?\d+)-(-?\d+)-(-?\d+)-(\d+)\.poses", track.name)
            if not key:
                raise ValueError(f"invalid recording name {track.name}")
            candidates = by_position.get((int(key[1]), int(key[3])), [])
            pose = track.read_text(encoding="ascii").splitlines()[1]
            for node in candidates:
                result = subprocess.run([lab, level, "--guideway-leg", "--mod-dir", pack],
                                        input=f"{node} {pose}\n", capture_output=True, text=True,
                                        errors="replace", env=env)
                lines = result.stdout.splitlines()
                candidates_read = {line.removeprefix("guideway packaged candidate ") for line in lines
                                   if line.startswith("guideway packaged candidate ")}
                if (result.returncode == 0 and "guideway-leg PASS legs=1 baked=0 loaded=1" in lines
                        and candidates_read == {track.name}):
                    print(f"marker={node} sector={key[4]} PASS", flush=True)
                    break
            else:
                raise RuntimeError(f"physical playback failed for {track.name}")
    print(f"{len(tracks)} verified recordings")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lab", type=Path, required=True)
    parser.add_argument("--level", type=Path, required=True)
    parser.add_argument("--cache", type=Path, help="writable navigation cache for this bake")
    parser.add_argument("--mod-dir", type=Path)
    parser.add_argument("--from-pose", type=Path, help="optional previous physical arrival for a partial course")
    parser.add_argument("--verify-pack", action="store_true", help="replay each packaged approach with a clean cache")
    try:
        args = parser.parse_args()
        if args.verify_pack:
            verify_pack(args)
        else:
            cook(args)
    except (ValueError, OSError, RuntimeError) as error:
        sys.exit(str(error))
