"""Prepare a fixed guideway with the native movement lab, then replay the course."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys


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


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lab", type=Path, required=True)
    parser.add_argument("--level", type=Path, required=True)
    parser.add_argument("--cache", type=Path, required=True, help="writable navigation cache for this bake")
    parser.add_argument("--mod-dir", type=Path)
    parser.add_argument("--from-pose", type=Path, help="optional previous physical arrival for a partial course")
    try:
        cook(parser.parse_args())
    except (ValueError, OSError, RuntimeError) as error:
        sys.exit(str(error))
