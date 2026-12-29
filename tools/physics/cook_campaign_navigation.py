"""Prepare local campaign navigation from the owner's data using the offscreen lab."""
import argparse
import os
from pathlib import Path
import re
from tempfile import TemporaryDirectory

from build_campaign_placement_pack import build
from run_game_check import run_game_check
from ground_tiles import pack_ground_tiles
from patrol_schedule import read_run, write_schedule


def prepare(retail: Path, lab: Path, destination: Path, levels: list[str], ticks: int,
            patrols: tuple[str, ...] = (), playback: str = "", walkers: tuple[str, ...] = ()) -> None:
    if playback and (len(levels) != 1 or (patrols and playback not in patrols)):
        raise ValueError("select a single map and a recording from its patrol group")
    if destination.exists():
        raise FileExistsError(destination)
    if ticks < 0 or not levels or len(set(levels)) != len(levels):
        raise ValueError("expected distinct levels and a nonnegative warmup duration")
    if patrols and (len(levels) != 1 or len(set(patrols)) != len(patrols) or len(patrols) < 2):
        raise ValueError("specify one map and distinct patrols in the conflict group")
    if walkers and (len(levels) != 1 or len(set(walkers)) != len(walkers)):
        raise ValueError("specify one map and distinct walking patrols")
    destination.parent.mkdir(parents=True, exist_ok=True)
    previous = os.environ.get("RR2NW_NAV_CACHE")
    try:
        with TemporaryDirectory(dir=destination.parent) as temporary:
            root = Path(temporary).resolve()
            stage, placement = root / "navigation", root / "placement"
            stage.mkdir()
            build(retail, placement)
            for level in levels:
                if not re.fullmatch(r"[0-9]{2}[DN]", level):
                    raise ValueError(f"unexpected level {level}")
                scene = retail / f"Level.{level}"
                cache = root / f"cache-{level}"
                proposals = root / f"turns-{level}"
                proposals.mkdir()
                output = proposals / level
                os.environ["RR2NW_NAV_CACHE"] = str(cache)
                command = [lab, scene, f"--cook-patrol-turns={output}", "--mod-dir", placement]
                run_game_check(command, output=None).check_returncode()
                for number, actor in enumerate(walkers):
                    # Each isolated cook inherits the previous validated legs.
                    # The lab writes the new table only after three full circuits.
                    source = root / f"walk-{number}"
                    build(retail, source, navigation=proposals)
                    result = root / f"walk-{number}.bin"
                    command = [lab, scene, f"--cook-walk={actor}", "--mod-dir", source, "--record", result]
                    run_game_check(command, output=None).check_returncode()
                    result.replace(output / "patrol.walk")
                if patrols or playback:
                    solo = root / "solo"
                    build(retail, solo, navigation=proposals)
                    tracks = []
                    for actor in patrols or (playback,):
                        track = root / f"{len(tracks)}.raw"
                        command = [lab, scene, f"--solo-patrol={actor}", "--mod-dir", solo, "--record", track]
                        run_game_check(command, output=None).check_returncode()
                        tracks.append(track)
                    if patrols:
                        selected = tracks[patrols.index(playback)] if playback else None
                        write_schedule(tracks, output / "patrol.schedule", selected)
                    else:
                        read_run(tracks[0], output / "patrol.motion")
                count = 0
                if ticks:
                    # Warm exactly the routes that will use these proposals.
                    overlay = root / f"placement-{level}"
                    build(retail, overlay, navigation=proposals)
                    command = [lab, scene, f"--runtime-route-audit={ticks}", "--mod-dir", overlay]
                    run_game_check(command, output=None).check_returncode()
                if ticks or walkers:
                    # The archive writes only permanent, uncarved tiles. Never take
                    # files from a shared player cache or copy scratch directories.
                    count = pack_ground_tiles(list(cache.glob("v1-*/*.nav")), output)
                print(level, len(list(output.glob("*.turn"))), "turns,", count, "tiles")
                output.rename(stage / level)
            stage.rename(destination)
    finally:
        if previous is None:
            os.environ.pop("RR2NW_NAV_CACHE", None)
        else:
            os.environ["RR2NW_NAV_CACHE"] = previous


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("retail", type=Path)
    parser.add_argument("lab", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("levels", nargs="+")
    parser.add_argument("--ticks", type=int, default=2500, help="warmup per map, zero to skip the population run")
    parser.add_argument("--walk-patrol", action="append", default=[], metavar="OWNER[@OCCURRENCE]",
                        help="prepare crossing coverage for a walking patrol on one map, repeat for each walker")
    parser.add_argument("--patrol", action="append", default=[], metavar="OWNER[@OCCURRENCE]",
                        help="record and deconflict one wheeled group on one map, repeat for every member")
    parser.add_argument("--playback", default="", help="record one patrol, independently or as part of the departure group")
    args = parser.parse_args()
    prepare(args.retail.resolve(), args.lab.resolve(), args.destination.resolve(), args.levels, args.ticks,
            tuple(args.patrol), args.playback, tuple(args.walk_patrol))
