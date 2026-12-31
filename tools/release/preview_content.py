"""Package the approved Logos game data separately from Git. Assemble one offline x64 ZIP."""
import argparse
import hashlib
import re
import struct
import subprocess
import sys
import zipfile
from pathlib import Path
from tempfile import TemporaryDirectory
import check_flic_hd

ROOT = Path(__file__).resolve().parents[2]
# SHA-256 over sorted "hex  relative/path\n" rows. Both names and bytes are locked.
# Original Russian CD data, excluding 3 legacy executables, 5 editor backups and SAVES.
DATA = "d1bdb6760232d9612137eb1b80bbf58fefcbd92541c369642bcb231c3d6fa364"
# Verified campaign 1.22.0, including the rail guideways and the 02N walking crossing.
PLACEMENT = "570a3480efeb46d1f580ffa0a9b334dac9617f54ffc5a913f03948c32999ad3b"
ARCHIVE = "RR2NW-Windows-x64.zip"
PAYLOAD = "campaign-input.zip"
CAMPAIGN_PIN = "engine/campaign.sha256"
PANEL_DIR = "engine/cockpits-qhd/"
FILM_DIR = "engine/flic-hd/"
PANELS = "b2fa75b9a47fd1c628d5c3fdf1e2a122cc4a5e059978605910c6d3d87e0e64de"
CLIENT = {"revision.txt", "License.txt", "README.txt", "RR2NW.exe", "engine/rr2nw.exe",
          "engine/Jolt-LICENSE.txt", "engine/Recast-LICENSE.txt"}
CLIENT.update("engine/" + name + ".dll" for name in (
    "msvcp140", "msvcp140_1", "msvcp140_2", "msvcp140_atomic_wait", "msvcp140_codecvt_ids",
    "vcruntime140", "vcruntime140_1", "concrt140"))


def verify_pe(blob):
    pe, = struct.unpack_from("<I", blob, 60)
    if blob[:2] != b"MZ" or blob[pe:pe + 6] != b"PE\x00\x00\x64\x86":
        raise ValueError("Expected a Windows x64 binary")


def digest(rows):
    return hashlib.sha256("".join(f"{value}  {name}\n" for name, value in sorted(rows.items())).encode()).hexdigest()


def check(z, kind, revision=None):
    names = set(z.namelist())
    if len({s.casefold() for s in names}) != len(z.infolist()):
        raise ValueError("Duplicate archive entry")
    # Only the pinned content set may grow beyond the client ZIP allowance.
    if sum(f.file_size for f in z.infolist() if not f.filename.startswith(("placement/", PANEL_DIR, FILM_DIR))) > 400 * 1024 * 1024:
        raise ValueError("Unexpected unpacked client and original data size")
    if kind != "client":
        movies = {FILM_DIR+k+".mp4": v[2] for k, v in check_flic_hd.catalog().items()}
        if {s for s in names if s.startswith(FILM_DIR)} != movies.keys():
            raise ValueError("Incomplete HD briefing library")
        for path, locked in movies.items():
            if z.getinfo(path).file_size > 64*1024*1024 or hashlib.sha256(z.read(path)).hexdigest() != locked:
                raise ValueError("Wrong HD movie "+path)
            names.remove(path)
        panels = [f for f in z.infolist() if f.filename.startswith(PANEL_DIR)]
        if len(panels) != 27 or any(f.file_size > 21*1024*1024 or
                not re.fullmatch(r"[0-9a-f]{64}\.cabq", f.filename[len(PANEL_DIR):]) for f in panels):
            raise ValueError("Incorrect QHD instrument set")
        if any(f.file_size > 64 * 1024**2 for f in z.infolist() if f.filename.startswith("placement/")):
            raise ValueError("Oversized campaign file")
        if sum(s.startswith("placement/") for s in names) > 1025:
            raise ValueError("Too many campaign files")
        if kind == "full":
            if z.read(CAMPAIGN_PIN) != PLACEMENT.encode("ascii"):
                raise ValueError("Incorrect campaign pin")
            names.remove(CAMPAIGN_PIN)
        for folder, expected in (("data/", DATA), ("placement/", PLACEMENT), (PANEL_DIR, PANELS)):
            hashes = {s: hashlib.sha256(z.read(s)).hexdigest() for s in names if s.startswith(folder)}
            if digest(hashes) != expected:
                raise ValueError(f"Unapproved {folder} contents ({len(hashes)} files, {digest(hashes)})")
            names.difference_update(hashes)
            print(f"{folder} {len(hashes)} files verified")
    if names != ({"License.txt"} if kind == "input" else CLIENT):
        raise ValueError("Unexpected client file set")
    if z.read("License.txt").replace(b"\r\n", b"\n") != (ROOT / "License.txt").read_bytes().replace(b"\r\n", b"\n"):
        raise ValueError("Logos attribution does not match")
    if kind != "input":
        if not re.fullmatch(r"[a-f0-9]{40}", revision) or z.read("revision.txt").decode().strip() != revision:
            raise ValueError("Incorrect client revision")
        for name in names:
            data = z.read(name)
            if name.endswith((".exe", ".dll")):
                verify_pe(data)


def pack(data, navigation, out, cockpits, masters):
    with TemporaryDirectory() as temp:
        placement = Path(temp) / "placement"
        subprocess.run([sys.executable, "-B", ROOT / "tools/physics/build_campaign_placement_pack.py",
                        data, temp, "--stock", "--navigation", navigation], check=True)
        if (Path(temp) / CAMPAIGN_PIN).read_bytes() != PLACEMENT.encode("ascii"):
            raise ValueError("Unapproved campaign content pin")
        files = {PANEL_DIR + path.name: path for path in cockpits.glob("*.cabq")}
        for name in check_flic_hd.match(data, masters):
            files[FILM_DIR+name+".mp4"] = masters/(name+".mp4")
        for base, folder in ((data, "data"), (placement, "placement")):
            for path in base.rglob("*"):
                rel = path.relative_to(base)
                if rel.parts[0].lower() == "saves" or path.suffix.lower() in (".exe", ".~~~"):
                    continue
                if path.is_file():
                    files[folder + "/" + rel.as_posix()] = path
        for folder, expected in (("data/", DATA), ("placement/", PLACEMENT), (PANEL_DIR, PANELS)):
            hashes = {s: hashlib.sha256(p.read_bytes()).hexdigest() for s, p in files.items() if s.startswith(folder)}
            if digest(hashes) != expected:
                raise ValueError(f"Use the clean, verified {folder} tree. Found {len(hashes)} files, {digest(hashes)}")
        with zipfile.ZipFile(out, "x", compression=zipfile.ZIP_DEFLATED) as z:
            z.writestr("License.txt", (ROOT / "License.txt").read_bytes())
            for name, path in sorted(files.items()):
                z.writestr(name, path.read_bytes())
    with zipfile.ZipFile(out) as z:
        check(z, "input")


def assemble(client, payload, out, revision):
    with zipfile.ZipFile(client) as engine, zipfile.ZipFile(payload) as content:
        check(engine, "client", revision)
        check(content, "input")
        with zipfile.ZipFile(out, "x", compression=zipfile.ZIP_DEFLATED) as target:
            target.writestr(CAMPAIGN_PIN, PLACEMENT.encode("ascii"))
            for z in (engine, content):
                for name in sorted(z.namelist()):
                    if z is content and name == "License.txt":
                        continue
                    target.writestr(name, z.read(name))
    with zipfile.ZipFile(out) as z:
        check(z, "full", revision)
    with out.open("rb") as stream:
        sha = hashlib.file_digest(stream, "sha256").hexdigest()
    out.with_suffix(".zip.sha256").write_text(f"{sha}  {out.name}\n", encoding="ascii", newline="\n")
    print(f"{sha}  {out.name}  {out.stat().st_size} bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    create = sub.add_parser("pack")
    create.add_argument("data", type=Path)
    create.add_argument("navigation", type=Path)
    create.add_argument("directory", type=Path)
    create.add_argument("--cockpits", type=Path, required=True,
                        help="Directory of 27 CQH2 materials built by pack_cockpits.py")
    create.add_argument("--movies", type=Path, required=True,
                        help="Verified silent HD masters matching all 16 original FLC files")
    join = sub.add_parser("assemble")
    join.add_argument("client", type=Path)
    join.add_argument("payload", type=Path)
    join.add_argument("directory", type=Path)
    join.add_argument("revision")
    verify = sub.add_parser("verify")
    verify.add_argument("zip", type=Path)
    verify.add_argument("revision")
    args = parser.parse_args()
    if args.action == "verify":
        with zipfile.ZipFile(args.zip) as archive:
            check(archive, "full", args.revision)
        return
    args.directory.mkdir(exist_ok=True, parents=True)
    if args.action == "pack":
        pack(args.data, args.navigation, args.directory / PAYLOAD, args.cockpits, args.movies)
    else:
        assemble(args.client, args.payload, args.directory / ARCHIVE, args.revision)


if __name__ == "__main__":
    main()
