"""Compare two campaign route reports or two individual route-audit logs."""

import argparse
import csv
import math
import re
from collections import Counter
from pathlib import Path


def index(rows, fields, source):
    result = {}
    for row in rows:
        key = tuple(row[field] for field in fields)
        if key in result:
            raise ValueError(f"{source}: duplicate {key}")
        result[key] = row
    return result


def catalog(path):
    if path.suffix == ".log":
        return {("route-audit",): {"result": "ran", "log": path.name}}
    with path.open(encoding="utf-8", newline="") as stream:
        keys = ("level",) if path.name == "world-patrols.csv" else ("level", "center", "project")
        return index(csv.DictReader(stream), keys, path)


def patrols(folder, entry):
    path = folder / entry["log"]
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    rows = (dict(token.split("=", 1) for token in line.split()[1:])
            for line in lines if line.startswith("route-audit actor="))
    units = index(rows, ("unit", "actor", "route"), path)
    totals = [line for line in lines if line.startswith("route-audit observed=")]
    pattern = rf"route-audit observed={len(units)} ticks=[1-9]\d* sample_ticks=[1-9]\d*"
    if len(totals) != 1 or not re.fullmatch(pattern, totals[0]):
        raise ValueError(f"{path}: incomplete patrol log")
    counts = Counter(row["state"] for row in units.values())
    states = ("active", "blocked", "yielding", "released", "finished")
    if counts.keys() - set(states):
        raise ValueError(f"{path}: unknown patrol state")
    if "observed" in entry:
        if len(units) != int(entry["observed"]) or any(
            counts[state] != int(entry[state]) for state in states
        ):
            raise ValueError(f"{path}: world totals do not match the report")
    return totals[0], units


def position(row):
    x, y, z = map(float, row["last_center"].split(","))
    if not all(map(math.isfinite, (x, y, z))):
        raise ValueError(f"invalid position for {row['actor']}")
    return x, y, z


def compare(before, after):
    if not (before.suffix == after.suffix == ".log" or
            before.name == after.name in ("world-patrols.csv", "summary.csv")):
        raise ValueError("expected a pair of .log, world-patrols.csv or summary.csv files")
    previous, current = catalog(before), catalog(after)
    if not previous or previous.keys() != current.keys():
        raise ValueError(f"different or empty catalogs: {previous.keys() ^ current.keys()}")
    states = Counter()
    changed_fields = Counter()
    largest, furthest = 0.0, ()
    changed = outcomes = runs = 0
    for scenario, old in previous.items():
        new = current[scenario]
        if old["result"] != new["result"] or old.get("required_missions") != new.get("required_missions"):
            raise ValueError(f"{scenario}: different availability or mission result")
        if new["result"] == "locked":
            continue
        if new["result"] != "ran":
            raise ValueError(f"{scenario}: incomplete run")
        header, left = patrols(before.parent, old)
        other, right = patrols(after.parent, new)
        if header != other or left.keys() != right.keys():
            raise ValueError(f"{scenario}: different duration, sampling or population")
        runs += 1
        for unit, a in left.items():
            b = right[unit]
            states[b["state"]] += 1
            if a.keys() != b.keys():
                raise ValueError(f"{scenario} {unit}: different observation fields")
            if a != b:
                changed += 1
                changed_fields.update(k for k in a if a[k] != b[k])
            distance = math.dist(position(a), position(b))
            if distance > largest:
                largest, furthest = distance, scenario + unit
            fields = ("state", "previous", "next", "marker_changes", "blocker", "surface", "last_seen")
            delta = [f"{k}={a[k]}->{b[k]}" for k in fields if a[k] != b[k]]
            if delta:
                outcomes += 1
                print(*scenario, *unit, *delta)
    if not runs:
        raise ValueError("no runs to compare")
    print(f"runs={runs}/{len(current)} units={sum(states.values())} states={dict(states)}")
    print(f"changed_records={changed} changed_outcomes={outcomes} max_final_offset_m={largest:.4f}", *furthest)
    if changed_fields:
        print("changed_fields", dict(changed_fields))
    return int(outcomes != 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="baseline world-patrols.csv or summary.csv")
    parser.add_argument("after", type=Path, help="corresponding report from the new build")
    args = parser.parse_args()
    try:
        raise SystemExit(compare(args.before, args.after))
    except (KeyError, OSError, TypeError, ValueError) as exc:
        parser.error(str(exc))
