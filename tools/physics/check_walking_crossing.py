"""Verify both directions of the 02N KP.18 crossing in a solo PTR3 recording."""
import argparse
from itertools import groupby
import math
from pathlib import Path
import struct

from patrol_schedule import checksum


def check_crossings(track: Path) -> None:
    if track.stat().st_size > 64 * 1024 * 1024:
        raise ValueError("oversized patrol recording")
    data = track.read_bytes()
    end = len(data) - 8
    if end < 36 or checksum(memoryview(data)[:end]) != struct.unpack_from("<Q", data, end)[0]:
        raise ValueError("invalid patrol recording")
    pos = 0

    def read(fmt):
        nonlocal pos
        fields = struct.unpack_from("<" + fmt, data, pos)
        pos += struct.calcsize("<" + fmt)
        return fields

    def label():
        return read(f"{read('I')[0]}s")[0].decode("cp1251")

    magic, geometry, _, hz, kind, activation = read("4sQQIIQ")
    if (magic, hz, kind) != (b"PTR3", 40, 1) or not activation:
        raise ValueError("expected a 40 Hz character track")
    if geometry != 8761231269473070900:
        raise ValueError("expected the 02N geometry used to identify the bridge surfaces")
    if (label(), read("I")[0], label(), read("II")) != ("KP.18", 0, "kn.route.eman18", (10, 0)):
        raise ValueError("expected the original 02N KP.18 course")
    markers = [read("3d") for _ in range(10)]
    visited = []
    previous = tick = supported = 0
    # Inspect the whole span by position, including the ramps. Filtering by
    # SurfaceId alone would miss a loss of contact or a fall onto a lower floor.
    deck = [3781, *range(3808, 3791, -1), 3821]
    spans = []
    while pos < end:
        if tick:
            read("15d")  # state and input at the intermediate physics step
        x, _, z, *_ = read("13d")
        marker, target = read("ii")
        read("13d")  # obstacle footprint and top
        grounded, surface, _, foot_y, *_ = read("?I9d")
        if not 0 <= marker < 10 or target != (marker + 1) % 10:
            raise ValueError(f"unexpected target at tick {tick}")
        if marker != previous:
            mx, _, mz = markers[marker]
            if marker != (previous + 1) % 10 or not math.hypot(x - mx, z - mz) <= .35:
                raise ValueError(f"missed marker {marker} at tick {tick}")
            visited.append(marker)
            previous = marker
        # At the end of a ramp the foot can still bear on the bridge
        # after the centre of the capsule has left the rectangle.
        if (2178 < x < 2183 and -1070 < z < -860) or surface in deck:
            if not grounded or (marker, target) not in ((5, 6), (9, 0)):
                raise ValueError(f"unexpected bridge contact at tick {tick}")
            if -1049 < z < -881 and not abs(foot_y - 79) < .05:
                raise ValueError(f"wrong deck height at tick {tick}")
            if not spans or tick != spans[-1][-1][0] + 1:
                spans.append([])
            spans[-1].append((tick, marker, surface))
            supported += 1
        tick += 1

    if pos != end or visited != [1, 2, 3, 4, 5, 6, 7, 8, 9, 0] * 3 or len(spans) != 6:
        raise ValueError(f"incomplete patrol with {len(visited)} visits and {len(spans)} crossings")
    for i, span in enumerate(spans):
        contacts = [s for s, _ in groupby(frame[2] for frame in span)]
        if contacts != (deck[::-1] if i % 2 else deck) or span[0][1] != (9 if i % 2 else 5):
            raise ValueError(f"unexpected bridge sequence on crossing {i + 1}: {contacts}")
    print(f"02N KP.18 completed 3 circuits, 30 markers, 6 crossings and {supported} supported bridge samples")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("track", type=Path)
    check_crossings(parser.parse_args().track)
