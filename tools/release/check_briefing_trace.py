"""Verify a complete desktop briefing and its optional HD playback trace.

The caller supplies the exact list of authored movie occurrences in script order,
including repeats. The startup log also covers the original palette path and
gameplay handoff when no HD picture reaches the screen.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
from check_flic_hd import catalog


def require(condition, message):
    if not condition:
        raise ValueError(message)


def report(directory, expected, skip="none", fallback=None, rect=(320, 0, 1920, 1440)):
    count = {name: c for name, (c, _, _) in catalog().items()}
    require(expected and all(name in count for name in expected), "unknown movie")
    require(not fallback or (skip == "none" and len(expected) == 1), "ambiguous failure")
    startup = (directory/"rr2nw-startup.log").read_text("cp1251", errors="replace")
    entries = dict(row.split("=", 1) for row in startup.splitlines() if "=" in row)
    require(entries.get("runtime_shutdown") == "clean" and entries.get("game_services_issues") == "0",
            "unverified shutdown")
    prefix = "level_briefing_"
    def field(key):
        return entries[prefix+key]

    require(field("playback") == "returned", "briefing did not return")
    starts, ends, polls, decoded, presents = map(int, field("presentation").split("/"))
    require(starts == ends == 1 and polls >= decoded == presents > 0, "incomplete playback")
    require(field("presentation_skip").split("/")[0] == skip, "unexpected key")
    require(field("presentation_handoff") == ("1/0/1/0" if skip == "none" else "1/0/0/1"),
            "unclean input handoff")
    palettes, black = map(int, field("presentation_palette").split("/"))
    require(not black, "black intermediate presentation")
    stream = {k[len(prefix):]: v for k, v in entries.items() if k.startswith(prefix+"audio_")}
    log = (directory/"movie.log").read_text("ascii").splitlines()
    plays = []
    active = None
    requests, rejected = [], []
    for line in log:
        if line.startswith(("read ", "2D ", "1D ")):
            continue
        m = re.fullmatch(r"(\w+) (\w+) index=(\d+) pixels=(\d+) rect=([\d,-]+) ms=([\d.]+)", line)
        require(m, "invalid trace line "+line)
        name, event, index, pixels, box, at = m.groups()
        at, index = float(at), int(index)
        if event == "request":
            requests.append(name)
        elif event == "primed":
            require(index == 0 and name in requests, "unscheduled predecode")
        elif event == "open":
            require(not active and index == 0 and name == expected[len(plays)], "unexpected movie start")
            active = dict(stem=name, start=at, times=[], overlay_pixels=0)
        elif event in ("close", "hd"):
            require(active and name == active["stem"] and index == len(active["times"]),
                    "frame order mismatch at "+line)
            if event == "hd":
                require(tuple(map(int, box.split(","))) == rect, "unexpected picture area")
                active["times"].append(at)
                active["overlay_pixels"] += int(pixels)
                continue
            times = active.pop("times")
            require(times and index <= count[name], "invalid frame count")
            delta = [b-a for a, b in zip(times, times[1:])]
            require(all(d > 0 for d in delta), "timestamps not increasing")
            active.update(presented=index, first_ms=times[0]-active["start"],
                          max_interval_ms=max(delta, default=0),
                          drift_ms=times[-1]-times[0]-(len(times)-1)*1000/15,
                          measured_fps=1000*len(delta)/(times[-1]-times[0]) if delta else None)
            plays.append(active)
            active = None
        else:
            rejected.append((name, event))

    require(not active and requests == expected, "incomplete or duplicate requests")
    if fallback:
        require(not plays and rejected == [(expected[0], fallback)], "unexpected fallback")
        require(decoded == count[expected[0]], "original FLC did not finish")
    else:
        require(not rejected and sum(p["presented"] for p in plays) == decoded, "lost HD playback")
        require([p["stem"] for p in plays] == expected[:len(plays)], "playback order changed")
        if skip == "none":
            require(len(plays) == len(expected), "missing movie occurrence")
        for i, p in enumerate(plays):
            early = skip != "none" and i+1 == len(plays)
            require((p["presented"] < count[p["stem"]]) == early, "unexpected last frame")

    return dict(decoded=decoded, presented=presents, skip=skip, fallback=fallback, palettes=palettes,
                observed=plays, audio=stream, handoff=field("presentation_handoff"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("movies", nargs="+")
    parser.add_argument("--skip", choices=["none", "enter", "escape"], default="none")
    parser.add_argument("--fallback", choices=["absent", "integrity", "source", "unavailable"])
    parser.add_argument("--rect", nargs=4, type=int, default=(320, 0, 1920, 1440))
    args = parser.parse_args()
    data = report(args.directory, args.movies, args.skip, args.fallback, tuple(args.rect))
    print(json.dumps(data, indent=2, allow_nan=False))
