"""Audit each available recruitment project from a fresh retail level start."""

import argparse
import configparser
import csv
import shlex
from pathlib import Path

from run_game_check import run_game_check


def run(command, log):
    with log.open("wb") as output:
        code = run_game_check(command, output=output).returncode
    return code, log.read_text(encoding="utf-8", errors="replace").splitlines()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "logs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--ticks", type=int, default=120)
    args = parser.parse_args()
    if not 0 < args.ticks < 2**32 - 1:
        parser.error("--ticks must be a positive runtime tick count")
    root = args.retail.resolve(strict=True)
    lab = args.lab.resolve(strict=True)
    overlay = ["--mod-dir", args.pack.resolve(strict=True)]
    config = configparser.ConfigParser()
    config.read(root / "game.cfg", encoding="cp1251")
    args.logs.mkdir(parents=True, exist_ok=True)
    failures = 0
    with (args.logs / "summary.csv").open("w", encoding="utf-8", newline="") as output:
        table = csv.writer(output)
        table.writerow(["level", "center", "project", "required_missions", "result", "detail", "log"])
        for index, level in sorted(config.items("Levels"), key=lambda item: int(item[0])):
            prefix = [lab, root / level]
            catalog = args.logs / f"level-{index}-catalog.log"
            code, lines = run([*prefix, "--mission-catalog", *overlay], catalog)
            entries = [dict(field.split("=", 1) for field in shlex.split(line)[1:])
                       for line in lines if line.startswith("mission-entry ")]
            if code or f"mission-catalog entries={len(entries)}" not in lines:
                raise RuntimeError(f"Incomplete recruitment catalog for {level}: {catalog}")
            for number, entry in enumerate(entries, 1):
                center, project = entry["center"], entry["project"]
                log, result, detail = catalog, "locked", ""
                if entry["available"] == "1":
                    log = args.logs / f"level-{index}-project-{number}.log"
                    code, lines = run([*prefix, f"--runtime-route-audit={args.ticks}", *overlay,
                                       "--mission", center, project], log)
                    detail = next((line for line in lines if line.startswith("retail-unit-movement FAIL ")), "")
                    completed = any(line.startswith("route-audit observed=") and
                                    f" ticks={args.ticks} " in line for line in lines)
                    if code == 0 and completed:
                        result = "ran"
                    elif detail:
                        result = "failed"
                        failures += 1
                    else:
                        raise RuntimeError(f"Incomplete runtime log (exit {code}): {log}")
                table.writerow([level, center, project, entry["required"], result, detail, log.name])
                output.flush()
            print(f"{level}: {len(entries)} recruitment entries", flush=True)
    return int(failures > 0)


if __name__ == "__main__":
    raise SystemExit(main())
