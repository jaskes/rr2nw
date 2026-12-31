"""Export a bounded interactive frame trace to lossless, byte-verified RGB stills.

The renderer owns every pixel. This utility never draws a dashboard, reticle or label.
"""
from __future__ import annotations

import argparse
from hashlib import sha256
import html
import json
from pathlib import Path
import re
import struct
import subprocess

import numpy as np
from PIL import Image


def frames(log):
    shots = []
    values = {}
    optical = None
    for line in log.splitlines():
        if line.startswith("# optical centre "):
            match = re.fullmatch(r"# optical centre (\d+),(\d+) at tick \d+", line)
            if not match:
                raise ValueError(line)
            optical = list(map(int, match.groups()))
        elif line.startswith("# panel,"):
            _, frame, tick, ratio, left, capacity, sight, identity = line.split(",")
            if not re.fullmatch(r"[0-9a-f]{64}", identity) or (frame, tick) in values:
                raise ValueError("bad or duplicate panel identity")
            values[frame, tick] = dict(key=identity, speed_ratio=float(ratio), rounds=int(left),
                                       maximum=int(capacity), reticle_enabled=bool(int(sight)))
        elif line.startswith("# still,"):
            _, index, frame, tick, width, height, success = line.split(",")
            n = int(index)
            if n != len(shots) or n >= 24 or (width, height, success) != ("2560", "1440", "1"):
                raise ValueError("missing, incomplete or non-QHD still")
            if n and (int(frame) <= shots[-1]["frame"] or int(tick) < shots[-1]["tick"]+20):
                raise ValueError("unexpected frame order")
            shots.append(dict(index=n, frame=int(frame), tick=int(tick), centre=optical,
                              panel=values.pop((frame, tick), None)))
    if not shots or values:
        raise ValueError("incomplete interactive session")
    return shots


def read_bitmap(path):
    data = path.read_bytes()
    total, start, dib, w, h, planes, bits, codec = struct.unpack_from("<I4xIIiiHHI", data, 2)
    if (data[:2] != b"BM" or (total, start, dib, w, h, planes, bits, codec) !=
            (len(data), 54, 40, 2560, -1440, 1, 32, 0) or len(data) != start+2560*1440*4):
        raise ValueError(f"incomplete desktop frame {path}")
    return np.frombuffer(data, np.uint8, offset=start).reshape(1440, 2560, 4)[:, :, 2::-1]


def export(src, dst, original):
    # Explicitly keep all RGB bytes including the side pillars outside the HUD.
    subprocess.run(["ffmpeg", "-nostdin", "-n", "-v", "error", "-i", str(src),
                    "-frames:v", "1", "-pix_fmt", "rgb24", "-compression_level", "3", str(dst)], check=True)
    with Image.open(dst) as check:
        if check.mode != "RGB" or not np.array_equal(original, np.asarray(check)):
            raise ValueError(f"RGB mismatch in {dst}")
    return sha256(dst.read_bytes()).hexdigest()


def inspect(folder, source, output, selected=None):
    log = (folder/"rr2nw-startup.log").read_text("cp1251", errors="replace")
    status = dict(line.split("=", 1) for line in log.splitlines() if "=" in line)
    for key, value in (("renderer_backend", "d3d11-hardware"), ("runtime_shutdown", "clean"),
                       ("new_movement", "1"), ("game_services_issues", "0")):
        if status.get(key) != value:
            raise ValueError(f"unverified session {folder} {key}")
    panels = {r["pnl_sha256"]: r for r in json.loads((source/"panels.json").read_bytes())}
    controls = json.loads((source/"mounts.json").read_bytes())
    records = frames((folder/"frames.csv").read_text("ascii"))
    selected = set(range(len(records))) if selected is None else set(selected)
    if selected-set(range(len(records))):
        raise ValueError("unknown still")
    output.mkdir(parents=True, exist_ok=False)
    sheets = {}
    reference = {}
    cards = []
    for row in records:
        i = row["index"]
        src = folder/("frame.bmp" if i == 0 else f"frame.bmp.{i:02d}.bmp")
        rgb = read_bitmap(src)
        instrument = row["panel"]
        if instrument:
            key = instrument["key"]
            panel = panels[key]
            if row["centre"] != panel["qhd_aim"]:
                raise ValueError(f"projection moved at tick {row['tick']}")
            if key not in sheets:
                with Image.open(source/panel["png"]) as png:
                    sheets[key] = np.asarray(png)
            pic = sheets[key]
            for edge in (np.s_[:, :320], np.s_[:, -320:]):
                opaque = pic[edge][:, :, 3] == 255
                if not np.array_equal(rgb[edge][opaque], pic[edge][:, :, :3][opaque]):
                    raise ValueError("frame differs from original side material")
            label = panel["id"]
            instrument["id"] = label
            instrument["controls"] = []
            for c in controls[label]:
                l, t, r, b = c["bounds_qhd"]
                area = rgb[t:b, l:r]
                ref = reference.setdefault((key, c["index"]), area.copy())
                changed = int((ref != area).any(axis=2).sum())
                instrument["controls"].append(dict(index=c["index"], name=c["name"],
                                                     pixels_changed_from_first=changed))
        if i in selected:
            dst = output/f"frame-{i:02d}.png"
            row["file"] = dst.name
            row["sha256"] = export(src, dst, rgb)
            detail = (f'{instrument["id"]} · {instrument["speed_ratio"]:.3f} · '
                      f'{instrument["rounds"]}/{instrument["maximum"]}') if instrument else "Без новой панели"
            cards.append(f'<figure><a href="{dst.name}"><img loading="lazy" src="{dst.name}"></a>'
                         f'<figcaption>Такт {row["tick"]} · {html.escape(detail)}</figcaption></figure>')
    numbers = ("windows_input_secondary_fire_accepted_shots", "windows_input_primary_fire_accepted_shots",
               "vehicle_maximum_speed_magnitude")
    result = dict(metrics={k: status.get(k) for k in numbers}, frames=records)
    (output/"measurements.json").write_text(json.dumps(result, indent=2, allow_nan=False), "utf8")
    (output/"index.html").write_text(
        '<!doctype html><meta charset="utf-8"><title>RR2NW · приборы</title>'
        '<style>body{background:#10171e;color:white;font:16px system-ui}a{color:skyblue}'
        'figure{width:46%;margin:1%;display:inline-block}img{width:100%}</style>'
        '<p><a href="measurements.json">Замеры клиента</a> · Под кадрами указаны доля предельной скорости '
        'и запас боеприпасов для второго оружия.</p>'+"".join(cards), "utf8")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("folder", "source", "output"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--frames", type=int, nargs="+")
    args = parser.parse_args()
    print(inspect(args.folder, args.source, args.output, args.frames)["metrics"])
