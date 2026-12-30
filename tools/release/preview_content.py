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

ROOT = Path(__file__).resolve().parents[2]
# SHA-256 over sorted "hex  relative/path\n" rows. Both names and bytes are locked.
# Original Russian CD data, excluding 3 legacy executables, 5 editor backups and SAVES.
DATA = "d1bdb6760232d9612137eb1b80bbf58fefcbd92541c369642bcb231c3d6fa364"
# Verified campaign 1.22.0, including the rail guideways and the 02N walking crossing.
PLACEMENT = "570a3480efeb46d1f580ffa0a9b334dac9617f54ffc5a913f03948c32999ad3b"
ARCHIVE = "RR2NW-Windows-x64.zip"
PAYLOAD = "campaign-input.zip"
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
    if sum(f.file_size for f in z.infolist()) > 400 * 1024 * 1024:
        raise ValueError("Unexpected unpacked size")
    if kind != "client":
        for folder, expected in (("data/", DATA), ("placement/", PLACEMENT)):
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


def pack(data, navigation, out):
    with TemporaryDirectory() as temp:
        placement = Path(temp) / "placement"
        subprocess.run([sys.executable, "-B", ROOT / "tools/physics/build_campaign_placement_pack.py",
                        data, placement, "--navigation", navigation], check=True)
        files = {}
        for base, folder in ((data, "data"), (placement, "placement")):
            for path in base.rglob("*"):
                rel = path.relative_to(base)
                if rel.parts[0].lower() == "saves" or path.suffix.lower() in (".exe", ".~~~"):
                    continue
                if path.is_file():
                    files[folder + "/" + rel.as_posix()] = path
        for folder, expected in (("data/", DATA), ("placement/", PLACEMENT)):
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
        pack(args.data, args.navigation, args.directory / PAYLOAD)
    else:
        assemble(args.client, args.payload, args.directory / ARCHIVE, args.revision)


if __name__ == "__main__":
    main()
