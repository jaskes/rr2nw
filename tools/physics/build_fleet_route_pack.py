"""Put a surveyed straight course on an existing campaign patrol for a game check."""

import argparse
import json
import math
import re
from pathlib import Path
import subprocess

from build_03n_placement_pack import write_pack
from run_game_check import run_game_check


def delayed_script(script: bytes, route: str, actor: str, seconds: str) -> bytes:
    """Delay one literal CreatePatrol call, preserving the retail script encoding."""
    delay = int(seconds)
    if delay <= 0:
        raise ValueError("expected a positive departure delay in seconds")
    path, name = (f'"{value}"'.encode("ascii") for value in (route, actor))
    calls = re.finditer(rb"(?m)^[ \t]*CreatePatrol[ \t]*\(([^()\r\n]*)\)[ \t]*;", script)
    matches = []
    for call in calls:
        args = [s.strip() for s in call[1].split(b",")]
        if len(args) == 7 and args[2] == path and args[4] == name:
            matches.append(call)
    if len(matches) != 1:
        raise ValueError(f"expected one literal CreatePatrol for {actor} on {route}, found {len(matches)}")

    # nw/SYSF.SCI forwards CreatePatrol to CreatePatrolEx with 0,-1,0.
    # Preserve spawn time, initial node and spacing. Only departure changes.
    call = matches[0]
    prefix = script[call.start():call.end(1)].replace(b"CreatePatrol", b"CreatePatrolEx", 1)
    return script[:call.start()] + prefix + f",0,-1,{delay}".encode("ascii") + script[call.end(1):]


def build(lab: Path, level: Path, route: Path, seed: int, kind: str, pack: Path, output: Path,
          reverse: bool = False, delay_patrol: tuple[str, str] | None = None) -> None:
    level = level.resolve(strict=True)
    original = (level / route).resolve(strict=True)
    original.relative_to((level / "Route").resolve(strict=True))
    if original.suffix.lower() != ".rt":
        raise ValueError(f"expected a retail route: {original}")
    target = f"{level.name}/{original.relative_to(level).as_posix()}"
    # The fleet command reports unsuccessful drives on other courses through
    # its exit status. A complete survey has a summary with the requested seed.
    command = [str(lab.resolve(strict=True)), str(level), f"--fleet-mobility={seed}"]
    run = run_game_check(command, output=subprocess.PIPE)
    lines = run.stdout.splitlines()
    if not any(line.startswith(f"fleet-summary seed={seed} ".encode()) for line in lines):
        detail = run.stdout[-1500:].decode(errors="replace").strip()
        raise RuntimeError(f"incomplete survey (exit {run.returncode}) for {level}\n{detail}")
    prefix = f"fleet-course seed={seed} kind={kind} ".encode()
    matches = [line for line in lines if line.startswith(prefix)]
    if len(matches) != 1:
        raise ValueError(f"expected one {kind} course for seed {seed}, found {len(matches)}")
    fields = dict(word.split(b"=", 1) for word in matches[0].split()[1:])
    points = [fields[key] for key in (b"start", b"end")]
    if reverse:
        points.reverse()
    for point in points:
        xyz = tuple(map(float, point.split(b",")))
        if len(xyz) != 3 or not all(map(math.isfinite, xyz)):
            raise ValueError(f"invalid survey point: {point!r}")

    pack = pack.resolve(strict=True)
    manifest = json.loads((pack / "mod.json").read_bytes())
    if manifest["id"] != "rr2nw.campaign-placement":
        raise ValueError("expected the campaign placement pack")
    files = {}
    route_data = original.read_bytes()
    for entry in manifest["files"]:
        relative = Path(entry["source"])
        if relative.anchor or ".." in relative.parts:
            raise ValueError(f"invalid pack source: {relative}")
        source = (pack / relative).resolve(strict=True)
        source.relative_to(pack)
        files[entry["source"]] = source.read_bytes()
        if entry["target"].casefold() == target.casefold():
            route_data = files[entry["source"]]
    manifest["files"] = [e for e in manifest["files"] if e["target"].casefold() != target.casefold()]
    source = "maps/fleet-course.rt"
    if source in files:
        raise ValueError(f"base pack already uses {source}")
    manifest["id"] = "rr2nw.test-fleet-route"
    manifest["files"].append({"source": source, "target": target})
    name = route_data.splitlines()[0]
    files[source] = b"\r\n".join([name, b"2", *(b"[" + p + b"]" for p in points), b""])
    if delay_patrol:
        script = (level / "SCINC" / "set_people.sci").resolve(strict=True)
        script.relative_to(level)
        source = "maps/set_people.sci"
        target = f"{level.name}/SCINC/set_people.sci"
        if source in files or any(e["target"].casefold() == target.casefold() for e in manifest["files"]):
            raise ValueError(f"base pack already modifies {target}")
        files[source] = delayed_script(script.read_bytes(), original.relative_to(level).as_posix(), *delay_patrol)
        manifest["files"].append({"source": source, "target": target})
    write_pack(output, manifest, files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lab", type=Path)
    parser.add_argument("level", type=Path)
    parser.add_argument("route", type=Path, help="original .rt file relative to the Level directory")
    parser.add_argument("seed", type=int)
    parser.add_argument("kind", choices=("level-ground", "incline", "structure", "open-water"))
    parser.add_argument("pack", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--reverse", action="store_true", help="start at the surveyed endpoint and patrol back")
    parser.add_argument("--delay-patrol", nargs=2, metavar=("ACTOR", "SECONDS"),
                        help="delay departure of one literal CreatePatrol in SCINC/set_people.sci")
    build(**vars(parser.parse_args()))
