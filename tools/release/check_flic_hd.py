"""Check the 16 silent replacement tracks against retail and the in-engine reader."""
from __future__ import annotations

import argparse
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess

INDEX = Path(__file__).resolve().parents[2]/"nw/GRAPH/FlicSet.inc"


def catalog():
    table = {}
    for s in INDEX.read_text("ascii").splitlines():
        if s.startswith("//"):
            continue
        match = re.fullmatch(r'    \{"([a-z0-9_]+)", (\d+), "([0-9a-f]{64})", "([0-9a-f]{64})"\},', s)
        if not match or match[1] in table:
            raise ValueError("invalid or unfinished movie index")
        table[match[1]] = (int(match[2]), match[3], match[4])
    if len(table) != 16:
        raise ValueError("missing movie pair")
    return table


def file_sha(p):
    with p.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def match(retail, masters):
    table = catalog()
    for folder, ext in ((retail/"flic", ".flc"), (masters, ".mp4")):
        found = [p.stem.casefold() for p in folder.iterdir() if p.suffix.lower() == ext]
        if sorted(found) != sorted(table):
            raise ValueError(f"wrong {ext} contents at {folder}")
    for name, (count, original, movie) in table.items():
        f = retail/"flic"/(name+".flc")
        hd = masters/(name+".mp4")
        with f.open("rb") as src:
            if struct.unpack_from("<5H", src.read(128), 4) != (0xaf12, count, 320, 240, 8):
                raise ValueError(f"wrong FLC dimensions or frame count for {name}")
        if file_sha(f) != original or file_sha(hd) != movie:
            raise ValueError(f"wrong movie pair at {name}")
    return table


def timing(movie, count):
    data = json.loads(subprocess.check_output([
        "ffprobe", "-loglevel", "error", "-show_streams", "-show_frames",
        "-show_entries", "frame=best_effort_timestamp", "-of", "json", movie]))
    stream, = data["streams"]
    expected = dict(codec_type="video", codec_name="h264", profile="High",
                    width=1920, height=1440, pix_fmt="yuv420p", color_range="tv",
                    color_space="bt709", color_transfer="bt709", color_primaries="bt709",
                    avg_frame_rate="15/1", r_frame_rate="15/1", nb_frames=str(count))
    if any(stream.get(k) != v for k, v in expected.items()):
        raise ValueError(f"wrong HD encoding in {movie}")
    unit = Fraction(stream["time_base"])
    if ([f["best_effort_timestamp"]*unit for f in data["frames"]] != [Fraction(n, 15) for n in range(count)]
            or unit*stream["duration_ts"] != Fraction(count, 15)):
        raise ValueError(f"wrong HD picture order, timing or duration in {movie}")


def check_frames(movie, count, trace):
    import numpy as np
    indexes = [0, count//2, count-1]
    rgb = [s.split() for s in trace if s.startswith("rgb ")]
    if [int(r[1]) for r in rgb] != indexes:
        raise ValueError("missing decoder measurements")
    select = "+".join(r"eq(n\,"+str(n)+")" for n in indexes)
    raw = subprocess.check_output(["ffmpeg", "-nostdin", "-v", "error", "-threads", "2",
        "-i", movie, "-vf", "select="+select, "-fps_mode", "passthrough", "-threads", "1",
        "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1"])
    reference = np.frombuffer(raw, dtype="u1").reshape(3, 1440, 1920, 3)[:, 9::61, 13::79, :]
    observed = np.frombuffer(b"".join(bytes.fromhex(r[2]) for r in rgb), dtype="u1").reshape(reference.shape)
    diff = np.abs(observed.astype(int)-reference)
    if diff.max() > 5 or diff.mean() > 2.:
        raise ValueError(f"wrong BT.709 output or frame index for {movie}, maximum {diff.max()}")
    return dict(frames=indexes, pixels=diff.size//3, mean=float(diff.mean()), maximum=int(diff.max()))


def verify(retail, masters, reader, output, stop=lambda: False):
    manifest = match(retail, masters)
    output.mkdir(parents=True, exist_ok=False)
    base = output/"flic-hd"
    base.mkdir()
    probe = shutil.copy(reader, output)
    env = dict(os.environ, RR2NW_FLIC_TRACE=str(output/"trace.txt"))
    results = {}

    def run(original, name, expected, tag):
        if stop():
            raise InterruptedError()
        log = output/(tag+".txt")
        with log.open("xb") as f:
            subprocess.run([probe, original, name+".flc", str(expected)], stdout=f, env=env, check=True)
        return log.read_text("ascii").splitlines()

    for name, (count, src_sha, mp4_sha) in manifest.items():
        if stop():
            raise InterruptedError()
        original = retail/"flic"/(name+".flc")
        movie = shutil.copy(masters/(name+".mp4"), base)
        timing(movie, count)
        samples = run(original, name, count, name)
        observations = check_frames(movie, count, samples)
        results[name] = dict(count=count, source=src_sha, master=mp4_sha, comparison=observations)
        print(name, count, observations, flush=True)
    # Only the disposable verification copy is changed. Exercise all fallbacks
    # with a valid original and no fixtures that reach into game state.
    test = "intro2"
    original = retail/"flic"/(test+".flc")
    run(original, test, 9, "lost-clock")
    movie = base/(test+".mp4")
    movie.rename(output/"reference.mp4")
    run(original, test, 0, "absent")
    movie.write_bytes(b"invalid")
    run(original, test, 0, "bad-movie")
    (output/"reference.mp4").replace(movie)
    modified = output/"edited.flc"
    blob = bytearray(original.read_bytes())
    blob[96] ^= 1
    modified.write_bytes(blob)
    run(modified, test, 0, "other-source")
    run(original, test, manifest[test][0], "again")
    trace = (output/"trace.txt").read_text("ascii").splitlines()
    for state in ("fallback index=9", "source index=0", "integrity index=0", "absent index=0"):
        if sum(s.startswith(test+" "+state+" ") for s in trace) != 1:
            raise ValueError("missing fallback report for "+state)
    (output/"result.json").write_text(json.dumps(results, indent=2), encoding="utf8")
    print("verified", len(results), "clips,", sum(d["count"] for d in results.values()), "authored frames")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("retail", "masters", "reader", "output"):
        parser.add_argument(argument, type=Path)
    args = parser.parse_args()
    verify(args.retail, args.masters, args.reader, args.output)
