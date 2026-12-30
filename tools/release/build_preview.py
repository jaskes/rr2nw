"""Build and check the Windows launcher and client. See preview_content.py for the standalone release."""
from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import hashlib
import os
import shutil
import subprocess
import zipfile

ROOT = Path(__file__).resolve().parents[2]
WINDOWS = ROOT / "packaging/windows"
ARCHIVE = "RR2NW-Client-x64.zip"


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def redist():
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output([vswhere, "-latest", "-products", "*", "-version", "[17.0,18.0)",
                                  "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                  "-property", "installationPath", "-utf8"], encoding="utf-8").strip()
    if not vs:
        raise RuntimeError("Visual Studio 2022 x64 tools not found")
    roots = (Path(vs) / "VC/Redist/MSVC").glob("*/x64/Microsoft.VC143.CRT")
    versions = [d for d in roots if all(x.isdigit() for x in d.parents[1].name.split("."))]
    if not versions:
        raise RuntimeError("No x64 Microsoft.VC143.CRT redist directory found")
    return max(versions, key=lambda p: tuple(int(x) for x in p.parents[1].name.split(".")))


def prepare(root, game):
    engine = root / "engine"
    engine.mkdir()
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    (root / "revision.txt").write_text(revision + "\n", encoding="ascii", newline="\n")
    shutil.copyfile(game, engine / "rr2nw.exe")
    crt = redist()
    for name in ("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "msvcp140_atomic_wait.dll",
                 "msvcp140_codecvt_ids.dll", "vcruntime140.dll", "vcruntime140_1.dll", "concrt140.dll"):
        shutil.copyfile(crt / name, engine / name)
    for name in ("Jolt-LICENSE.txt", "Recast-LICENSE.txt"):
        shutil.copyfile(ROOT / "third_party/notices" / name, engine / name)
    shutil.copyfile(ROOT / "License.txt", root / "License.txt")
    shutil.copyfile(WINDOWS / "PLAY.txt", root / "README.txt")
    compiler = Path(os.environ["SystemRoot"]) / "Microsoft.NET/Framework64/v4.0.30319/csc.exe"
    subprocess.run([compiler, "/nologo", "/target:winexe", "/platform:x64", "/optimize+", "/codepage:65001",
                    "/reference:System.Windows.Forms.dll", "/out:" + str(root / "RR2NW.exe"),
                    WINDOWS / "Launcher.cs"], check=True)


def verify(root):
    from preview_content import verify_pe
    for exe in (root / "RR2NW.exe", root / "engine/rr2nw.exe"):
        verify_pe(exe.read_bytes())
    missing = subprocess.run([root / "RR2NW.exe", "--prepare-only", "--profile-dir", root / "test-profile",
                              "--data-dir", root / "absent"], cwd=root, timeout=30)
    if missing.returncode != 2 or (root / "test-profile").exists():
        raise RuntimeError("Missing data must be rejected without writing a profile")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, default=ROOT / "build/windows-msvc-x64/Release/rr2nw.exe")
    parser.add_argument("--output", type=Path, default=ROOT / "build/preview")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    target = args.output / ARCHIVE
    with TemporaryDirectory() as folder:
        temp = Path(folder)
        root = temp / "stage"
        root.mkdir()
        prepare(root, args.game)
        archive = temp / ARCHIVE
        with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED) as z:
            for p in sorted(root.rglob("*")):
                if p.is_file():
                    z.write(p, p.relative_to(root).as_posix())
        check = temp / "unpacked game"
        with zipfile.ZipFile(archive) as z:
            z.extractall(check)
        verify(check)
        shutil.copyfile(archive, target)
        if sha256(target) != sha256(archive):
            raise RuntimeError("ZIP differs from verified archive")
    digest = sha256(target)
    (target.parent / (target.name + ".sha256")).write_text(f"{digest}  {target.name}\n", encoding="ascii", newline="\n")
    print(f"{digest}  {target.name}  {target.stat().st_size} bytes")


if __name__ == "__main__":
    main()
