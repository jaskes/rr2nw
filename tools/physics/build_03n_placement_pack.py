"""Build a data-pack overlay for the defective retail 03N parking markers."""

import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory


def build(retail: Path, destination: Path) -> None:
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
    manifest = {
        "schema": 1, "engine_api": 1, "id": "rr2nw.03n-parking", "version": "1.1.0",
        "files": [{"source": "scripts/SET_TAXI.SCI", "target": relative.as_posix()}],
    }
    files = {"scripts/SET_TAXI.SCI": source, "mod.json": (json.dumps(manifest, indent=2) + "\n").encode()}
    if destination.exists():
        if all((destination / name).is_file() and (destination / name).read_bytes() == data
               for name, data in files.items()):
            return
        raise FileExistsError(f"different files already exist in {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=destination.parent) as temporary:
        stage = Path(temporary) / "pack"
        (stage / "scripts").mkdir(parents=True)
        for name, data in files.items():
            (stage / name).write_bytes(data)
        stage.rename(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("destination", type=Path)
    arguments = parser.parse_args()
    build(arguments.retail, arguments.destination)
