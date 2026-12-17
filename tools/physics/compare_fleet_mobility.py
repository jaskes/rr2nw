"""Compare per-vehicle outcomes on matching courses, with or without pathfinding."""
import argparse
from collections import Counter
import math
from pathlib import Path
import re

COURSE_LOG = re.compile(r"\d\d[DN]-(?:reference(?:-(\d+))?|survey-(\d+))\.log")
ROUTE_LOG = re.compile(r"\d\d[DN]-routes-(\d+)\.log")
SKIPPED = ("unpowered", "outside-steering-envelope")
BENDS = ("reference-left", "reference-right")
# Numeric SpawnStatus values in RetailFleetMobility.cpp. Zero is Created.
REFUSALS = {"1": "Invalid", "2": "DuplicateUnit", "3": "OutOfBounds",
            "4": "NoSupport", "5": "Occupied", "6": "Capacity"}


def fields(line, path):
    row = {}
    for item in line.split():
        key, sep, value = item.partition("=")
        if not sep:
            continue
        if key in row:
            raise ValueError(f"{path}: duplicate field {key}")
        row[key] = value
    return row


def validate_course(row, path):
    for key in ("start", "end"):
        values = row[key].split(",")
        if len(values) != 3 or not all(math.isfinite(float(v)) for v in values):
            raise ValueError(f"{path}: invalid course {key}")
    if not math.isfinite(float(row["grade"])):
        raise ValueError(f"{path}: invalid course grade")


def read_report(path):
    """Return the original per-drive outcomes for callers comparing whole runs."""
    courses, runs, _ = _read_report(path)
    return courses, runs


def _read_report(path):
    route = ROUTE_LOG.fullmatch(path.name)
    radius, seed = (None, route[1]) if route else COURSE_LOG.fullmatch(path.name).groups()
    prefix = "route-" if route else "fleet-"
    inputs = ("planned",) if route else ("direct", "follower")
    selection = ("seed", seed) if seed else ("radius_m", radius or "32")
    data = path.read_bytes()
    encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
    lines = data.decode(encoding, errors="replace").splitlines()
    courses = {}
    runs = {}
    refusals = {}
    unmapped = []
    summary = None
    missed = set()
    for line in lines:
        if not line.startswith((prefix, "fleet-unmapped ")):
            continue
        row = fields(line, path)
        if summary is not None:
            raise ValueError(f"{path}: extra record after summary")
        if line.startswith((prefix + "course ", prefix + "summary ")) and selection not in row.items():
            raise ValueError(f"{path}: wrong survey seed or reference radius")
        if line.startswith("fleet-unmapped "):
            unmapped.append(line)
        elif line.startswith(prefix + "course "):
            kind = row["kind"]
            if not kind or kind in courses or not {"start", "end", "grade"} <= row.keys():
                raise ValueError(f"{path}: duplicate or incomplete course {kind}")
            validate_course(row, path)
            courses[kind] = row
        elif line.startswith(prefix + "run "):
            key = tuple(row[k] for k in ("course", "family", "model", "attribute", "input"))
            if (not all(key) or not row["result"] or key in runs or key[0] not in courses
                    or key[-1] not in inputs):
                raise ValueError(f"{path}: invalid or duplicate run {key}")
            for field in ("advance_m", "lateral_m", "min_up", "miss_m", "speed_mps", "height_error_m"):
                if field in row and not math.isfinite(float(row[field])):
                    raise ValueError(f"{path}: invalid {field} for {key}")
            if row["result"] == "start-refused":
                status = row.get("spawn_status")
                if status not in REFUSALS:
                    raise ValueError(f"{path}: missing or invalid spawn_status for {key}")
                refusals[key] = REFUSALS[status]
            elif "spawn_status" in row:
                raise ValueError(f"{path}: unexpected spawn_status for {key}")
            runs[key] = row["result"]
            if row.get("same_start_direct_arrived") == "1":
                missed.add(key)
        elif line.startswith(prefix + "summary "):
            summary = row
    # A surveyed stretch of water can have no eligible vehicles on this map.
    if not summary or not runs:
        raise ValueError(f"{path}: missing fleet results or summary")
    # On bends the direct command starts tangent to the fixed-axle arc.
    # Only a straight course gives both controllers the same initial pose.
    expected = {key for key, result in runs.items()
                if key[-1] == "follower" and result != "pass"
                and key[0] not in BENDS
                and runs.get((*key[:-1], "direct")) == "pass"}
    if expected != missed:
        raise ValueError(f"{path}: inconsistent comparison against direct drive")
    counts = Counter(runs.values())
    tested = len(runs) - sum(counts[k] for k in SKIPPED)
    totals = dict(courses=len(courses), tested=tested, failed=tested - counts["pass"],
                  unpowered=counts["unpowered"])
    if route:
        totals["stopped_outside_lane"] = counts["left-lane"]
    else:
        totals.update(outside_steering_envelope=counts["outside-steering-envelope"],
                      missed_after_direct_arrival=len(missed))
    for field, value in totals.items():
        if int(summary[field]) != value:
            raise ValueError(f"{path}: inconsistent {field}")
    for key, reason in refusals.items():
        if route or key[0] in BENDS:
            continue
        other = (*key[:-1], "follower" if key[-1] == "direct" else "direct")
        if other in runs and refusals.get(other) != reason:
            raise ValueError(f"{path}: inconsistent placement at the same start for {key[:-1]}")
    return (courses, sorted(unmapped)), runs, refusals


def compare(before, after, *, planned=False):
    pattern = ROUTE_LOG if planned else COURSE_LOG

    def catalog(folder):
        return {p.name: p for p in folder.glob("*.log") if pattern.fullmatch(p.name)}

    old, new = catalog(before), catalog(after)
    if not old or old.keys() != new.keys():
        raise ValueError(f"empty or different course lists {sorted(old.keys() ^ new.keys())}")
    counts = Counter()
    refused_runs = Counter()
    refused_poses = Counter()
    gained = lost = changed = 0
    for filename in sorted(old):
        a, left, before_reasons = _read_report(old[filename])
        b, right, after_reasons = _read_report(new[filename])
        if a != b or left.keys() != right.keys():
            raise ValueError(f"{filename}: course, profile or control inputs changed")
        counts.update(right.values())
        refused_runs.update(after_reasons.values())
        # Count a shared straight start once per report, course and profile.
        poses = {key if key[0] in BENDS else key[:-1]: reason for key, reason in after_reasons.items()}
        refused_poses.update(poses.values())
        for key in sorted(left):
            prior = before_reasons.get(key, left[key])
            current = after_reasons.get(key, right[key])
            if prior != current:
                changed += 1
                gained += current == "pass"
                lost += prior == "pass"
                print(filename, *key, f"{prior} -> {current}")
    print(f"reports={len(old)} rows={sum(counts.values())} changed={changed} gained={gained} lost={lost}")
    print("outcomes", dict(sorted(counts.items())))
    print(f"refused_runs={sum(refused_runs.values())}", dict(sorted(refused_runs.items())))
    print(f"refused_poses={sum(refused_poses.values())}", dict(sorted(refused_poses.items())))
    return int(lost > 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("--planned", action="store_true", help="compare only the --fleet-routes logs")
    args = parser.parse_args()
    try:
        raise SystemExit(compare(args.before, args.after, planned=args.planned))
    except (KeyError, OSError, ValueError) as exc:
        parser.error(str(exc))
