"""Measure gaps in registered drum contact during one S22 drive."""
import argparse
from pathlib import Path

# The client emits the initial state, every transition, extra snapshots
# during a lean, and an exclusive end tick after the last observed step.
TICK_MS = 25


def fields(line):
    row = {}
    for token in line.split():
        name, sep, value = token.partition("=")
        if sep and name in ("tick", "world_tick", "end_tick", "rear", "front"):
            if name in row:
                raise ValueError(f"duplicate {name}")
            row[name] = value
    return row


def absent(pair):
    low, high = map(int, pair.split(","))
    if low == high == 0:
        return True
    if not 0 < low <= high:
        raise ValueError(f"invalid support IDs {pair}")
    return False


def measure(lines):
    gaps = {"rear": [], "front": [], "both": []}
    open_at = {}
    last = offset = end = None
    for number, line in enumerate(lines, 1):
        final = line.startswith("S22 support ")
        if not final and not line.startswith("S22 chassis "):
            continue
        try:
            row = fields(line)
            tick = int(row["end_tick" if final else "tick"])
            world_tick = int(row["world_tick"])
            if end is not None or (last is not None and tick <= last):
                raise ValueError("multiple drives or unordered records")
            if last is None:
                if final or tick != 0 or world_tick < 0:
                    raise ValueError("expected initial support at drive tick zero")
                offset = world_tick
            if world_tick != offset + tick:
                raise ValueError("inconsistent world and drive ticks")
            last = tick
            if final:
                end = tick
            rear = not final and absent(row["rear"])
            front = not final and absent(row["front"])
        except KeyError as exc:
            raise ValueError(f"line {number}: missing {exc.args[0]}, need a transition log") from exc
        except ValueError as exc:
            raise ValueError(f"line {number}: {exc}") from exc
        for name, missing in (("rear", rear), ("front", front), ("both", rear and front)):
            if missing:
                open_at.setdefault(name, tick)
            elif name in open_at:
                gaps[name].append((open_at.pop(name), tick))
    if end is None:
        raise ValueError("missing support end tick, need a complete transition log")
    return offset, end, gaps


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    try:
        with args.log.open(encoding="utf-8-sig", errors="replace") as stream:
            offset, end, gaps = measure(stream)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(f"observed_ticks={end} world_start={offset} tick_ms={TICK_MS}")
    for name, intervals in gaps.items():
        durations = [(stop - start) * TICK_MS for start, stop in intervals]
        print(f"{name} gaps={len(intervals)} total_ms={sum(durations)} max_ms={max(durations, default=0)}")
        for start, stop in intervals:
            print(f"  drive=[{start},{stop}) world=[{offset + start},{offset + stop})")


if __name__ == "__main__":
    main()
