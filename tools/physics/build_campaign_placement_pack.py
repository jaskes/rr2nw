"""Build the local campaign placement overlay from the installed retail data."""

import argparse
import hashlib
from pathlib import Path

from build_03n_placement_pack import placement_03n, write_pack


def build(retail: Path, destination: Path) -> None:
    manifest, files = placement_03n(retail)
    manifest.update(id="rr2nw.campaign-placement", version="1.0.0")
    # Move the start along its original first leg. Preserve all later nodes,
    # event order, node count, actor attributes and the retail file encoding.
    for name, expected, before, after in (
        ("msl20", "979676d6dc1993448233451b8a8971c449de8eb6908068e95d9f1471c0339ba8",
         b"[3954.262,25.398,-2532.367]", b"[3954.446,26.639,-2534.359]"),
        ("msl23", "1a21229ddb2f448c3396361e3a83f3dc0c2ddad1ea67449835ae570b41e9a194",
         b"[3385.513,97.662,-1026.323]", b"[3390.505,97.078,-1026.038]"),
        ("msl41", "4928c5a81cd715f24bc08db4baa2d86fd32acdc80f0b08322bcbe621b2d20b56",
         b"[1120.757,58.041,-3270.792]", b"[1119.214,62.991,-3263.964]"),
    ):
        target = f"Level.06N/Route/CIVIL/{name}.rt"
        route = (retail / target).read_bytes()
        if hashlib.sha256(route).hexdigest() != expected or route.splitlines()[2] != before:
            raise ValueError(f"unrecognized retail route {target}")
        source = f"maps/{name}.rt"
        files[source] = route.replace(before, after, 1)
        manifest["files"].append({"source": source, "target": target})
    write_pack(destination, manifest, files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("destination", type=Path)
    arguments = parser.parse_args()
    build(arguments.retail, arguments.destination)
