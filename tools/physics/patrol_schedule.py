"""Derive patrol departures from offline 40 Hz solo runs. No sampling of wall time."""
from collections import defaultdict
from dataclasses import dataclass
from itertools import combinations
from math import floor
from pathlib import Path
import struct

HZ = 40
DISPATCH_TOLERANCE = HZ // 4
MAX_DELAY = HZ * 60
INF = 1 << 50
# Each cell holds *visits*. Reversing out and entering again must not discard
# the last tail exit or turn the complete intervening lap into an occupancy.
Visit = tuple[int, int, float, float]
Cells = dict[tuple[int, int], list[Visit]]


@dataclass
class Run:
    name: str
    geometry: int
    key: int
    start: int
    laps: list[int]
    cells: Cells


def checksum(data: bytes) -> int:
    value = 14695981039346656037
    for octet in data:
        value = ((value ^ octet) * 1099511628211) & 0xffffffffffffffff
    return value


def occupy(cells: Cells, frames: list, start: int) -> None:
    # Enclose both ends of every 25 ms step, including rotating corners.
    # Group at most eight steps, with a metre of clearance on each side.
    x, y, z = zip(*(point for base, _ in frames for point in base))
    low, high = min(y), max(top for _, top in frames)
    end = start + len(frames) - 1
    for i in range(floor((min(x) - 1) / 2), floor((max(x) + 1) / 2) + 1):
        for j in range(floor((min(z) - 1) / 2), floor((max(z) + 1) / 2) + 1):
            visits = cells[i, j]
            if visits and visits[-1][1] == start:
                a, _, bottom, top = visits.pop()
                visits.append((a, end, min(low, bottom), max(high, top)))
            else:
                visits.append((start, end, low, high))


def read_run(path: Path, recording: Path | None = None) -> Run:
    if path.stat().st_size > 64 * 1024 * 1024:
        raise ValueError(f"oversized track {path}")
    data = path.read_bytes()
    end = len(data) - 8
    pos = 0

    def read(fmt):
        nonlocal pos
        fields = struct.unpack_from("<" + fmt, data, pos)
        pos += struct.calcsize("<" + fmt)
        return fields

    def text():
        return read(f"{read('I')[0]}s")[0].decode("cp1251")

    if end <= 0 or checksum(data[:end]) != struct.unpack_from("<Q", data, end)[0]:
        raise ValueError(f"damaged track {path}")
    magic, geometry, key, hz, kind, activation = read("IQQIIQ")
    if magic != 0x33525450 or hz != HZ or kind != 2 or activation == 0:
        raise ValueError(f"expected a PTR3 wheeled track at {HZ} Hz")
    name, occurrence = text(), read("I")[0]
    text()  # route label, never used as identity
    count, repeat = read("II")
    if not 2 <= count <= 65536 or repeat >= count - 1:
        raise ValueError(f"invalid course in {path}")
    pos += 24 * count
    cells, frames, laps = defaultdict(list), [], []
    previous, tick = None, 0
    cycle = bytearray()
    while pos < end:
        if tick:
            mid = read("15d")
            if recording is not None and len(laps) == 2:
                # The midpoint contains the input for the preceding boundary.
                # Encode only the third circuit, without retaining three runs.
                if len(contacts) != 4:
                    raise ValueError("recorded driving requires four wheels")
                cycle.extend(struct.pack("<II13f2d", marker, target, *state, *mid[-2:]))
                for wheel in contacts:
                    cycle.extend(struct.pack("<I3f", *wheel))
                if len(cycle) > 8 * 1024 * 1024 - 48:
                    raise ValueError("oversized patrol recording")
        state = read("13d")
        marker, target = read("ii")
        if not tick:
            initial = (marker, target)
        if not (0 <= marker < count and 0 <= target < count):
            raise ValueError(f"invalid patrol leg in {path}")
        if recording is not None:
            following = marker + 1 if marker + 1 < count else repeat
            if target != following or (tick and marker not in (previous, prior_target)):
                raise ValueError(f"incomplete patrol circuit in {path}")
            prior_target = target
        if previous == count - 1 and marker == repeat:
            laps.append(tick)
        previous = marker
        frames.append(([read("3d") for _ in range(4)], read("d")[0]))
        contacts = []
        for _ in range(read("I")[0]):
            _, omega, steer, height, contact, layer, loaded = read("4d?I?")
            if recording is not None:
                contacts.append((layer if contact and loaded else 0, omega, steer, height))
            if contact:
                pos += 9 * 8
        if len(frames) == 9 or pos == end:
            occupy(cells, frames, activation + tick - len(frames) + 1)
            frames = frames[-1:]
        tick += 1
    if pos != end or len(laps) != 3 or laps[-1] != tick - 1:
        raise ValueError(f"incomplete track {path}")
    if recording is not None:
        header = struct.pack("<4sQQ5I", b"DRV1", geometry, key, HZ, count, *initial, laps[-1] - laps[-2])
        cycle[:0] = header
        with recording.open("xb") as dest:
            dest.write(cycle)
            dest.write(struct.pack("<Q", checksum(cycle)))
    return Run(f"{name}@{occurrence}", geometry, key, activation - 1, laps, cells)


def conflicts(a: Run, b: Run, margin: int) -> list[tuple[int, int]]:
    """Closed, forbidden integer ranges for delay(b) - delay(a)."""
    cuts = []
    for cell in a.cells.keys() & b.cells.keys():
        for left, right, bottom, top in a.cells[cell]:
            for enter, leave, low, high in b.cells[cell]:
                if bottom > high or low > top:
                    continue
                # A waiting body already occupies its starting cells. Moving
                # the departure later extends that visit back to activation.
                lo = -INF if left == a.start + 1 else left - leave + 1 - margin
                hi = INF if enter == b.start + 1 else right - enter - 1 + margin
                cuts.append((lo, hi))
    merged = []
    for lo, hi in sorted(cuts):
        if merged and lo <= merged[-1][1] + 1:
            merged[-1] = merged[-1][0], max(hi, merged[-1][1])
        else:
            merged.append((lo, hi))
    return merged

def solve(group, edges, reserve, completion=None):
    """Branch on which passage clears first, never on every possible tick."""
    best = None
    pending = [[]]
    # Enumerate orderings, never run an unbounded search on a crowded map.
    for attempt in range(20000):
        if not pending:
            break
        order = pending.pop()
        delay = {i: 0 for i in group}
        # Least solution of the precedence constraints. A strictly positive
        # cycle or a delay above the bound is infeasible.
        for _ in group:
            changed = False
            for i, j, gap in order:
                if delay[j] < delay[i] + gap:
                    delay[j] = delay[i] + gap
                    changed = True
            if not changed:
                break
        if changed or max(delay.values()) > MAX_DELAY:
            continue
        cost = max(delay.values()), sum(delay.values())
        if completion is not None:
            end = [completion[i] + delay[i] for i in group]
            cost = (max(end), sum(end), *cost)
        if best and cost >= best[0]:
            continue
        clash = next(((i, j, lo, hi) for (i, j), bands in edges.items() if i in delay
                      for lo, hi in bands if lo - reserve <= delay[j] - delay[i] <= hi + reserve), None)
        if not clash:
            best = cost, delay
            continue
        i, j, lo, hi = clash
        pending.extend([order + [(i, j, hi + reserve + 1)], order + [(j, i, reserve - lo + 1)]])
    if pending:
        raise RuntimeError(f"dispatch search limit for {len(group)} patrols")
    return best[1] if best else None


def plan(runs: list[Run]) -> dict[int, int]:
    completion = [run.start + 1 + run.laps[0] for run in runs]
    edges = {}
    neighbours = defaultdict(set)
    for i, j in combinations(range(len(runs)), 2):
        a, b = runs[i], runs[j]
        drift = sum(abs(r.laps[2] - 2 * r.laps[1] + r.laps[0]) for r in (a, b))
        bands = conflicts(a, b, 1 + 2 * DISPATCH_TOLERANCE + drift)
        if bands:
            edges[i, j] = bands
            neighbours[i].add(j)
            neighbours[j].add(i)
    result = dict.fromkeys(range(len(runs)), 0)
    remaining = set(neighbours)
    while remaining:
        group, pending = set(), [min(remaining)]
        while pending:
            node = pending.pop()
            if node not in group:
                group.add(node)
                pending.extend(neighbours[node] - group)
        remaining -= group
        if not any(lo <= 0 <= hi for (i, j), cuts in edges.items() if i in group for lo, hi in cuts):
            continue
        # Allow up to one second of headway including the start jitter
        # already charged to each endpoint. Rank by the latest expected
        # first return and then total time, including the start waits.
        low, high, feasible = 0, HZ - 2 * DISPATCH_TOLERANCE, None
        while low <= high:
            mid = (low + high) // 2
            delays = solve(group, edges, mid, completion)
            if delays is None:
                high = mid - 1
            else:
                feasible, low = delays, mid + 1
        if feasible is None:
            print("no static departure window:", [runs[i].name for i in sorted(group)])
        else:
            result.update(feasible)
    return result


def write_schedule(paths: list[Path], output: Path, playback: Path | None = None) -> None:
    if playback is not None and playback not in paths:
        raise ValueError("playback track is outside the dispatch group")
    runs = [read_run(path, output.with_suffix(".motion") if path == playback else None) for path in paths]
    if not 2 <= len(runs) <= 3000 or len({run.geometry for run in runs}) != 1 or any(
            a.key == b.key and abs(a.start - b.start) <= 2 * DISPATCH_TOLERANCE
            for a, b in combinations(runs, 2)):
        raise ValueError("expected distinct patrol activations on one map")
    if max(r.start for r in runs) - min(r.start for r in runs) > DISPATCH_TOLERANCE:
        raise ValueError("the dispatch group needs a common activation window")
    delays = plan(runs)
    data = bytearray(struct.pack("<4sQII", b"SCH2", runs[0].geometry, HZ, len(runs)))
    for i, run in enumerate(runs):
        print(run.name, run.key, "start", run.start, "delay", delays[i], "laps", run.laps)
        data += struct.pack("<QQI", run.key, run.start, delays[i])
    with output.open("xb") as dest:
        dest.write(data + struct.pack("<Q", checksum(data)))
