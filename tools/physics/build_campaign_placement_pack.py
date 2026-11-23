"""Build the local campaign placement overlay from the installed retail data."""

import argparse
import hashlib
from pathlib import Path

from build_03n_placement_pack import placement_03n, write_pack


def build(retail: Path, destination: Path) -> None:
    manifest, files = placement_03n(retail)
    manifest.update(id="rr2nw.campaign-placement", version="1.2.0")

    def overlay(target: str, expected: str, moves: tuple, source: str) -> None:
        data = (retail / target).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"unrecognized retail file {target}")
        for before, after in moves:
            if data.count(before) != 1:
                raise ValueError(f"expected one marker in {target}: {before!r}")
            data = data.replace(before, after)
        files[source] = data
        manifest["files"].append({"source": source, "target": target})
    # Five robot parking places clip the east wall in both versions of the
    # city. The two additional night markers are under a low roof.
    city = (
        (b"[3848.955,3644.359", b"[3848.205,3644.359"),
        (b"[3848.928,3632.775", b"[3848.428,3632.775"),
        (b"[3848.905,3622.435", b"[3848.405,3622.435"),
        (b"[3848.718,3610.619", b"[3848.218,3610.619"),
        (b"[3848.593,3599.048", b"[3848.343,3599.048"),
    )
    night = (
        (b"[4743.886,4367.943", b"[4743.886,4378.943"),
        (b"[4730.901,4367.686", b"[4730.901,4378.936"),
    )
    for level, parking_hash, moves, people_hash in (
        ("01D", "68a9fc60459a59839158bec5fb9f946a9a856571c2f2395a20041fc71bde1bb1", city,
         "b336b3887cbc5aa75011d9f4dbcc6a4a75e7eeeb0c8337e3becc771988ebe7eb"),
        ("01N", "0fb6ae65eab04478c5ff5f117aecc58459a21d7fc735be32931a76b6b5a46a9f", city + night,
         "9da15948c1e97080327433349dd73985bf9223d04d7794d9d113e673266b4731"),
    ):
        overlay(f"Level.{level}/SCINC/SET_TAXI.SCI", parking_hash, moves, f"scripts/{level}/SET_TAXI.SCI")
        # The four-foot patrol straddles the quarry lip. Move its first
        # footprint 3.5 m west and retain every following waypoint.
        overlay(f"Level.{level}/Route/Pwr_Def/rp_hg_02.rt",
                "5097cbaf3a923bd68a6a48fb7164c4c3fe56632e388ef35b58dba2ce446f8582",
                ((b"[2678.030000,40.530000,-3354.260000]", b"[2674.530000,40.530000,-3354.260000]"),),
                f"maps/{level}/rp_hg_02.rt")
        # The guideway points describe the wagon centre. Use the measured
        # model centre to place its underside inside the station opening.
        overlay(f"Level.{level}/SCINC/PEOPLE.SCI", people_hash,
                ((b'"sk.train.wagon",30,2,-3,500', b'"sk.train.wagon",30,2,-2.173913,500'),),
                f"scripts/{level}/PEOPLE.SCI")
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
        overlay(f"Level.06N/Route/CIVIL/{name}.rt", expected, ((before, after),), f"maps/{name}.rt")
    write_pack(destination, manifest, files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("destination", type=Path)
    arguments = parser.parse_args()
    build(arguments.retail, arguments.destination)
