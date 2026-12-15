"""Build a local overlay for corrected retail 03N vehicle and route markers."""

import argparse
import hashlib
import json
import time
from pathlib import Path
from tempfile import TemporaryDirectory


def placement_03n(retail: Path, test_detour: str = "") -> tuple[dict, dict]:
    relative = Path("Level.03N/Scinc/SET_TAXI.SCI")
    source = (retail / relative).read_bytes()
    if hashlib.sha256(source).hexdigest() != "46684c9a1203340c7524f7416d755590f62c13c9412db6a1a0b72dd6e0435297":
        raise ValueError("unrecognized retail SET_TAXI.SCI revision")
    for original, corrected in (
        (b"[3143.218,84.500, -1888.453]", b"[3143.218,1888.453,84.500]"),
        (b"[3476.854,927.970,98.250]", b"[3476.854,933.970,98.250]"),
        (b"[4432.666,3744.147,126.050]", b"[4432.416,3744.147,126.050]"),
    ):
        if source.count(original) != 1:
            raise ValueError("expected a single occurrence of " + original.decode())
        source = source.replace(original, corrected)
    route_path = Path("Level.03N/Route/DEF/rb30.rt")
    route = (retail / route_path).read_bytes()
    if hashlib.sha256(route).hexdigest() != "aa2de0df4bd649777c0e7f6dd1b00b6d201fdea13aa853db096496cbded39bbe":
        raise ValueError("unrecognized retail def.rb30 revision")
    route = route.replace(b"[1627.738,105.551,-2904.644]", b"[1627.238,105.551,-2904.644]", 1)
    manifest = {
        "schema": 1, "engine_api": 1, "id": "rr2nw.03n-parking", "version": "1.2.0",
        "files": [
            {"source": "scripts/SET_TAXI.SCI", "target": relative.as_posix()},
            {"source": "maps/rb30.rt", "target": route_path.as_posix()},
        ],
    }
    files = {"scripts/SET_TAXI.SCI": source, "maps/rb30.rt": route}
    if test_detour == "parked":
        # Park an existing tank across the first leg of the unchanged S25 route.
        original = b'[1804.969,2065.443,114.500],0~,"taxi.attr.war_t00"'
        across_leg = b'[2764.125,2650.930,63.250],135~,"taxi.attr.war_t00"'
        if source.count(original) != 1:
            raise ValueError("expected one parked S25 obstacle fixture donor")
        files["scripts/SET_TAXI.SCI"] = source.replace(original, across_leg)
        manifest["id"] = "rr2nw.test-parked-detour"
    elif test_detour:
        route_name = {"jeep": "jp00", "soldier": "emn00"}[test_detour]
        manifest["id"] = f"rr2nw.test-{test_detour}-detour"
        manifest["files"].append({"source": f"maps/{route_name}.rt", "target": f"Level.03N/Route/S25/{route_name}.rt"})
        # The first leg crosses the imported vertical wall at z = -2334.90476.
        start_x, goal_x = (718, 718) if test_detour == "soldier" else (714.666667, 702)
        goal_z = -2416 if test_detour == "soldier" else -2350
        files[f"maps/{route_name}.rt"] = (f"ms25.{route_name}\n3\n[{start_x},63.25,-2324.904762]\n"
                                          f"[{goal_x},63.25,{goal_z}]\n[693,63.25,{goal_z}]\n").encode("ascii")
    return manifest, files


def write_pack(destination: Path, manifest: dict, files: dict) -> None:
    files = {**files, "mod.json": (json.dumps(manifest, indent=2) + "\n").encode()}
    if destination.exists():
        if all((destination / name).is_file() and (destination / name).read_bytes() == data
               for name, data in files.items()):
            return
        raise FileExistsError(f"different files already exist in {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=destination.parent) as temporary:
        stage = Path(temporary) / "pack"
        for name, data in files.items():
            (stage / name).parent.mkdir(parents=True, exist_ok=True)
            (stage / name).write_bytes(data)
        # Windows can deny a directory rename while a reader has a child
        # file open. Retry only this final step, keeping the pack private.
        for delay in (0.025, 0.05, 0.1, 0.2):
            try:
                stage.rename(destination)
                return
            except PermissionError as error:
                if getattr(error, "winerror", None) not in (5, 32) or destination.exists():
                    raise
                time.sleep(delay)
        stage.rename(destination)


def build(retail: Path, destination: Path, test_detour: str = "") -> None:
    write_pack(destination, *placement_03n(retail, test_detour))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--test-detour", choices=("jeep", "soldier", "parked"), default="",
                        help="stage a 03N wall course or park a tank across the original S25 route")
    arguments = parser.parse_args()
    build(arguments.retail, arguments.destination, arguments.test_detour)
