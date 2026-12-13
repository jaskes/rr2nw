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
    with path.open(encoding="utf-8-sig", newline="") as stream:
        keys = ("level",) if path.name == "world-patrols.csv" else ("level", "center", "project")
        return index(csv.DictReader(stream), keys, path)


def patrols(folder, entry):
    path = folder / entry["log"]
    # Windows PowerShell can redirect a standalone audit as UTF-16.
    data = path.read_bytes()
    encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
    lines = data.decode(encoding, errors="replace").splitlines()
    rows = (dict(token.split("=", 1) for token in line.split()[1:])
            for line in lines if line.startswith("route-audit actor="))
    units = index(rows, ("unit", "actor", "route"), path)
    totals = [line for line in lines if line.startswith("route-audit observed=")]
    pattern = rf"route-audit observed={len(units)} ticks=([1-9]\d*) sample_ticks=[1-9]\d*"
    header = re.fullmatch(pattern, totals[0]) if len(totals) == 1 else None
    if not header:
        raise ValueError(f"{path}: incomplete patrol log")
    ticks = int(header[1])
    counts = Counter(row["state"] for row in units.values())
    states = ("active", "blocked", "yielding", "released", "finished")
    if counts.keys() - set(states):
        raise ValueError(f"{path}: unknown patrol state")
    if "observed" in entry:
        if len(units) != int(entry["observed"]) or any(
            counts[state] != int(entry[state]) for state in states
        ):
            raise ValueError(f"{path}: world totals do not match the report")
    completed = {}
    for unit, row in units.items():
        # The vertical component of a rotated unit vector can be negative
        # in a flight loop. Allow small quaternion rounding errors.
        if "sampled_min_up" in row and not abs(float(row["sampled_min_up"])) <= 1.00001:
            raise ValueError(f"{path}: invalid vertical component for {unit}")
        # The first possible observation is tick one. Only released actors
        # may be missing at the last sample, even without a gap report.
        seen = int(row["last_seen"])
        gap = int(row["since_marker_ticks"])
        changes = int(row["marker_changes"])
        if (not 0 < seen <= ticks or (seen < ticks) != (row["state"] == "released")
                or not 0 <= gap < seen or not 0 <= int(row["stationary_ticks"]) < seen
                or changes < 0):
            raise ValueError(f"{path}: invalid patrol timing for {unit}")
        # Older reports only measure the unfinished leg at the final sample.
        if "longest_completed_ticks" in row:
            duration = int(row.pop("longest_completed_ticks"))
            if not 0 <= duration < seen - gap or (duration > 0) != (changes > 0):
                raise ValueError(f"{path}: invalid completed interval for {unit}")
            completed[unit] = duration
    if completed and completed.keys() != units.keys():
        raise ValueError(f"{path}: incomplete interval report")
    return totals[0], units, completed


def position(row, field="last_center"):
    x, y, z = map(float, row[field].split(","))
    if not all(map(math.isfinite, (x, y, z))):
        raise ValueError(f"invalid {field} for {row['actor']}")
    return x, y, z


def marker_gap(row, threshold):
    return row["state"] in ("active", "yielding") and int(row["since_marker_ticks"]) >= threshold


def membership(before, after):
    if before and after:
        return "both"
    if before or after:
        return "before" if before else "after"
    return None


def compare(before, after, marker_gap_ticks=None):
    if marker_gap_ticks is not None and marker_gap_ticks <= 0:
        raise ValueError("marker gap threshold must be positive")
    if not (before.suffix == after.suffix == ".log" or
            before.name == after.name in ("world-patrols.csv", "summary.csv")):
        raise ValueError("expected a pair of .log, world-patrols.csv or summary.csv files")
    previous, current = catalog(before), catalog(after)
    if not previous or previous.keys() != current.keys():
        raise ValueError(f"different or empty catalogs: {previous.keys() ^ current.keys()}")
    states = Counter()
    changed_fields = Counter()
    gaps = Counter()
    blocked_or_gap = Counter()
    markers_before = markers_after = more = fewer = 0
    entered_blocked = left_blocked = 0
    largest, furthest = 0.0, ()
    starts_changed, max_start, start_unit = 0, 0.0, ()
    changed = outcomes = runs = 0
    for scenario, old in previous.items():
        new = current[scenario]
        if old["result"] != new["result"] or old.get("required_missions") != new.get("required_missions"):
            raise ValueError(f"{scenario}: different availability or mission result")
        if new["result"] == "locked":
            continue
        if new["result"] != "ran":
            raise ValueError(f"{scenario}: incomplete run")
        header, left, old_legs = patrols(before.parent, old)
        other, right, new_legs = patrols(after.parent, new)
        if header != other or left.keys() != right.keys():
            raise ValueError(f"{scenario}: different duration, sampling or population")
        runs += 1
        for unit, a in left.items():
            b = right[unit]
            states[b["state"]] += 1
            # A higher total can hide a newly blocked patrol on another route.
            old_count, new_count = int(a["marker_changes"]), int(b["marker_changes"])
            markers_before += old_count
            markers_after += new_count
            more += new_count > old_count
            fewer += new_count < old_count
            entered_blocked += a["state"] != "blocked" and b["state"] == "blocked"
            left_blocked += a["state"] == "blocked" and b["state"] != "blocked"
            if a.keys() != b.keys():
                raise ValueError(f"{scenario} {unit}: different observation fields")
            if "first_center" in a:
                offset = math.dist(position(a, "first_center"), position(b, "first_center"))
                starts_changed += offset > 0
                if offset > max_start:
                    max_start, start_unit = offset, scenario + unit
            interval_changed = (unit in old_legs and unit in new_legs
                                and old_legs[unit] != new_legs[unit])
            if a != b or interval_changed:
                changed += 1
                changed_fields.update(k for k in a if a[k] != b[k])
                if interval_changed:
                    changed_fields["longest_completed_ticks"] += 1
            distance = math.dist(position(a), position(b))
            if distance > largest:
                largest, furthest = distance, scenario + unit
            fields = ("state", "previous", "next", "marker_changes", "blocker", "surface", "last_seen")
            delta = [f"{k}={a[k]}->{b[k]}" for k in fields if a[k] != b[k]]
            if delta:
                outcomes += 1
                print(*scenario, *unit, *delta)
            if marker_gap_ticks is not None:
                if max(old_legs.get(unit, 0), new_legs.get(unit, 0)) >= marker_gap_ticks:
                    print("completed-gap", *scenario, *unit,
                          f"longest_completed_ticks={old_legs.get(unit, '?')}->{new_legs.get(unit, '?')}")
                was = marker_gap(a, marker_gap_ticks)
                now = marker_gap(b, marker_gap_ticks)
                # A blocked driver can start another attempt without reaching a
                # marker. Keep the state counts and also compare the union.
                combined = membership(was or a["state"] == "blocked", now or b["state"] == "blocked")
                if combined:
                    blocked_or_gap[combined] += 1
                trend = membership(was, now)
                if trend:
                    gaps[trend] += 1
                    print("marker-gap", trend, *scenario, *unit,
                          f"state={a['state']}->{b['state']}",
                          f"since_marker_ticks={a['since_marker_ticks']}->{b['since_marker_ticks']}",
                          f"stationary_ticks={a['stationary_ticks']}->{b['stationary_ticks']}")
    if not runs:
        raise ValueError("no runs to compare")
    print(f"marker_changes={markers_before}->{markers_after} more={more} fewer={fewer} "
          f"entered_blocked={entered_blocked} left_blocked={left_blocked}")
    print(f"runs={runs}/{len(current)} units={sum(states.values())} states={dict(states)}")
    print(f"changed_records={changed} changed_outcomes={outcomes} max_final_offset_m={largest:.4f}", *furthest)
    if starts_changed:
        print(f"changed_starts={starts_changed} max_start_offset_m={max_start:.4f}", *start_unit)
    if changed_fields:
        print("changed_fields", dict(changed_fields))
    if marker_gap_ticks is not None:
        print(f"marker_gap_ticks={marker_gap_ticks} before_only={gaps['before']} "
              f"after_only={gaps['after']} both={gaps['both']}")
        print(f"blocked_or_gap before_only={blocked_or_gap['before']} "
              f"after_only={blocked_or_gap['after']} both={blocked_or_gap['both']}")
    return int(outcomes != 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path, help="baseline world-patrols.csv or summary.csv")
    parser.add_argument("after", type=Path, help="corresponding report from the new build")
    parser.add_argument("--marker-gap-ticks", type=int,
                        help="report completed marker intervals and active or yielding waits of at least this many ticks")
    args = parser.parse_args()
    try:
        raise SystemExit(compare(args.before, args.after, args.marker_gap_ticks))
    except (KeyError, OSError, TypeError, ValueError) as exc:
        parser.error(str(exc))
