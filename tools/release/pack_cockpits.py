"""Build optional CQH2 materials. No changes to original panels or generated artwork."""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import re
import struct


def keep_runs(controls):
    """Union of gauge faces, sprite tracks, anchored struts and digit surrounds."""
    bits = bytearray(640*480//8)

    def mark(x, y):
        i = y*640+x
        bits[i >> 3] |= 1 << (i & 7)

    def capsule(left, top, right, bottom, radius, dial=None):
        r = min(radius, (right-left)/2, (bottom-top)/2)
        for y in range(max(0, top), min(480, bottom)):
            dy = max(top+r-y-.5, 0, y+.5-bottom+r)
            inset = round(r-math.sqrt(max(0., r*r-dy*dy)))
            for x in range(max(0, left+inset), min(640, right-inset)):
                if dial and math.hypot(x-dial["x"], y-dial["y"]) > dial["r"]+17:
                    continue
                mark(x, y)

    for c in controls:
        l, t, r, b = c["bounds_640"]
        if not (0 <= l < r <= 640 and 0 <= t < b <= 480 and
                c["bounds_qhd"] == [320+3*l, 3*t, 320+3*r, 3*b]):
            raise ValueError("invalid control bounds")
        # The old sector colour is drawn below the PNL cutout. Include the
        # complete masked region and its border, not only the visible needle.
        kind = int(c["kind"], 16)
        if kind == 0x100 and c["r"] < 50:
            radius = math.ceil(c["r"])+9
            x, y = c["x"], c["y"]
            capsule(x-radius, y-radius, x+radius, y+radius, radius)
        elif kind in (0x100, 0x200):
            pad = 11
            # A large sector can be surrounded by windscreen pillars.
            # Keep the entire instrument opening plus its trim, not the
            # corners of the old dashboard that reached into the window.
            dial = c if kind == 0x200 and c["r"] > 50 else None
            capsule(l-pad, t-pad, r+pad, b+pad, 14, dial)
        elif kind in (0x300, 0x400, 0x500):
            capsule(l-8, t-7, r+8, b+7, 7)
        else:
            raise ValueError("unknown panel control")
        if c.get("extend_mount_to_y") and c["extend_mount_to_y"] <= 3*(b+8):
            end = min(480, math.ceil(c["extend_mount_to_y"]/3)+5)
            if end > b:
                stem = max(7, min(19, (r-l)//3))
                cx = (l+r)//2
                capsule(cx-stem, b-6, cx+stem, end, 4)
                capsule(cx-stem-5, end-7, cx+stem+5, end+3, 3)
    return bytes(bits)


def brackets(controls):
    # A strip from the original panel can cut across other instruments.
    # Use an independent mounting post when the gauge stands above the dash.
    entries = []
    for c in controls:
        l, t, r, b = c["bounds_qhd"]
        y = c.get("extend_mount_to_y")
        if not y or y <= b+24:
            continue
        x = (l+r)//2
        # On narrow vertical slider tracks the moving part overhangs the
        # inner edge of the casing. Attach to its fixed outer rail.
        if c.get("axis") == "0x302" and b-t > 2*(r-l):
            x += ((r-l)//4) * (-1 if x < 1280 else 1)
        if not (320 <= x < 2240 and b < y < 1440):
            raise ValueError("invalid instrument mounting")
        half_width = max(15, min(38, (r-l)//5))
        entries.append(struct.pack("<4H", x, max(t, b-15), y, half_width))
    if len(entries) > 8:
        raise ValueError("too many posts")
    return bytes([len(entries)]) + b"".join(entries).ljust(64, b"\0")


def build(retail, source, output):
    from PIL import Image
    panels = json.loads((source/"panels.json").read_bytes())
    mounts = json.loads((source/"mounts.json").read_bytes())
    checks = {r["id"]: r for r in json.loads((source/"checks.json").read_bytes())}
    expected = {p.relative_to(retail).as_posix().casefold() for p in retail.glob("Level.*/Panels/*.pnl")}
    ids, seen, files = set(), set(), {}
    output.mkdir(parents=True, exist_ok=False)
    for row in panels:
        label = row["id"]
        if not re.fullmatch(r"[a-z0-9_-]+", label) or row["png"] != f"png/{label}.png" or label in ids:
            raise ValueError("bad material index")
        ids.add(label)
        key = bytes.fromhex(row["pnl_sha256"])
        if len(key) != 32 or key in files or not row["files"]:
            raise ValueError("ambiguous archive identity")
        for name in row["files"]:
            if name.casefold() not in expected or name.casefold() in seen:
                raise ValueError("duplicate or unexpected panel")
            seen.add(name.casefold())
            data = (retail/name).read_bytes()
            if sha256(data).digest() != key or data[:4] != b"PNL\0":
                raise ValueError("retail panel changed")
            widths = struct.unpack_from("<11i", data, 776)
            if (widths[:2] != (640, 480) or list(widths[2:4]) != row["origin"] or
                    list(widths[4:8]) != row["clip"] or
                    struct.unpack_from("<i", data, 820+sum(widths[8:]))[0] != row["controls"]):
                raise ValueError("instrument metadata mismatch")
        controls = mounts[label]
        if [s["index"] for s in controls] != list(range(row["controls"])):
            raise ValueError("missing instrument")
        mask = keep_runs(controls)
        png = source/row["png"]
        image = png.read_bytes()
        if (sha256(image).hexdigest() != checks[label]["sha256"] or
                len(image) > 20*1024*1024 or image[24:26] != b"\x08\x06"):
            raise ValueError("unverified PNG")
        x, y = row["origin"]
        if row["qhd_aim"] != [320+3*x, 3*y]:
            raise ValueError("incorrect optical axis")
        with Image.open(png) as im:
            if im.format != "PNG" or im.mode != "RGBA" or im.size != (2560, 1440):
                raise ValueError("expected QHD straight-alpha PNG")
            im.verify()
        with Image.open(png) as im:
            alpha = im.getchannel("A")
            u, v = row["qhd_aim"]
            if (alpha.crop((u-128, v-88, u+128, v+88)).getextrema() != (0, 0) or
                    alpha.getextrema()[1] != 255):
                raise ValueError("missing frame or obstructed optical axis")
        payload = mask+brackets(controls)+image
        body = b"CQH2"+key+sha256(payload).digest()+payload
        path = output/(key.hex()+".cabq")
        temp = path.with_suffix(".partial")
        temp.write_bytes(body)
        temp.replace(path)
        files[key] = sha256(body).hexdigest()
    if ids != set(mounts) or ids != set(checks) or seen != expected:
        raise ValueError("incomplete catalogue")
    rows = "".join(f"{v}  engine/cockpits-qhd/{k.hex()}.cabq\n" for k, v in sorted(files.items()))
    print(len(files), "materials", len(seen), "panels", sum(len(c) for c in mounts.values()),
          "instruments", sha256(rows.encode()).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "source", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    build(args.retail, args.source, args.output)
