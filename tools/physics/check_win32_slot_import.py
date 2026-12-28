"""Import a copy of a Win32 movement slot, then reopen it in a fresh x64 client."""
import argparse
from hashlib import sha256
import os
from pathlib import Path
import shutil
import subprocess

from run_game_check import run_game_check


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def run(args, name, source, *, owner=None, expect_failure=False):
    folder = args.logs / name
    folder.mkdir()
    slots = folder / "saves"
    slots.mkdir()
    filename = f"Slot{args.slot - 1}.rr2save"
    copy = slots / filename
    shutil.copyfile(source, copy)
    command = [args.game, "--new-movement", "--data-dir", args.retail, "--mod-dir", args.pack,
               "--start-level", "Level." + args.level, "--skip-level-briefing",
               "--settings-file", folder / "settings.ini", "--diagnostics-dir", folder,
               "--save-dir", slots, "--load-slot", str(args.slot)]
    if owner is not None:
        command += ["--import-win32-slot", owner]
    else:
        command += ["--audit-patrols", str(args.ticks)]
    os.environ["RR2NW_NAV_CACHE"] = str(folder / "cache")
    if os.name == "nt":
        subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                        "if (Get-Process -Name rr2nw*,dota2 -ErrorAction SilentlyContinue) "
                        "{ throw 'Another client or Dota is running' }"],
                       creationflags=subprocess.CREATE_NO_WINDOW, check=True)
    with (folder / "console.log").open("wb") as output:
        result = run_game_check(command, output=output)
    if digest(source) != digest(copy):
        raise RuntimeError(f"{name} changed its input slot")
    lines = (folder / "rr2nw-startup.log").read_text(encoding="utf-8", errors="replace").splitlines()
    fields = dict(line.split("=", 1) for line in lines if "=" in line)
    target = folder / "imported-slots" / filename
    if expect_failure:
        if not result.returncode or not fields.get("win32_import_failure") or target.parent.exists():
            raise RuntimeError(f"{name} failed to reject the wrong executable")
        print(name, fields["win32_import_failure"], flush=True)
        return
    expected = {"runtime_shutdown": "clean", "graph_output": "offscreen", "new_movement": "1",
                "startup_load_slot": str(args.slot), "game_services_issues": "0"}
    if owner is None:
        expected["patrol_audit"] = "observed ticks=" + str(args.ticks)
    if result.returncode or any(fields.get(k) != v for k, v in expected.items()):
        errors = [line for line in lines if "_failure=" in line or "save_menu_error=" in line]
        raise RuntimeError(f"{name} failed ({result.returncode}) in {folder}: {errors}")
    if owner is not None:
        if not fields.get("win32_import_directory") or not target.is_file() or digest(source) == digest(target):
            raise RuntimeError("import did not publish a separate native snapshot")
        print(name, digest(source), "->", digest(target), flush=True)
        return target
    print(name, fields["patrol_audit"], flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "source-exe", "source-saves", "pack", "retail", "logs"):
        parser.add_argument("--" + name, type=lambda path: Path(path).resolve(), required=True)
    parser.add_argument("--level", required=True, choices=("01D", "01N", "02D", "02N", "03N",
                                                            "04D", "05D", "06N", "07N"))
    parser.add_argument("--slot", type=int, required=True, choices=range(1, 9))
    parser.add_argument("--ticks", type=int, default=24)
    parser.add_argument("--reject-exe", type=Path, help="also check a mismatched source client")
    args = parser.parse_args()
    if args.ticks < 1:
        parser.error("--ticks must be positive")
    source = args.source_saves / f"Slot{args.slot - 1}.rr2save"
    original = digest(source)
    args.logs.mkdir(parents=True)
    if args.reject_exe:
        run(args, "negative", source, owner=args.reject_exe.resolve(), expect_failure=True)
    native = run(args, "import", source, owner=args.source_exe)
    run(args, "fresh", native)
    if digest(source) != original:
        raise RuntimeError("original slot changed during the check")


if __name__ == "__main__":
    main()
