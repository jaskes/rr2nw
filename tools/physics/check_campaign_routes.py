"""Audit retail recruitment projects or the initial patrols on every world."""

import argparse
import configparser
import csv
import shlex
from collections import Counter
from pathlib import Path

from run_game_check import run_game_check


def run(command, log):
    with log.open("wb") as output:
        code = run_game_check(command, output=output).returncode
    return code, log.read_text(encoding="utf-8", errors="replace").splitlines()


def audit_world_patrols(levels, root, lab, overlay, logs, ticks):
    states = ("active", "blocked", "yielding", "released", "finished")
    failures = 0
    with (logs / "world-patrols.csv").open("w", encoding="utf-8", newline="") as output:
        table = csv.writer(output)
        table.writerow(["level", "result", "observed", *states, "p95_ms", "p99_ms", "max_ms", "log"])
        for _, level in levels:
            log = logs / f"{level}-patrols.log"
            code, lines = run([lab, root / level, f"--runtime-route-audit={ticks}", *overlay], log)
            counts = Counter()
            timing = {}
            for line in lines:
                if line.startswith("route-audit actor="):
                    fields = dict(item.split("=", 1) for item in line.split() if "=" in item)
                    counts[fields.get("state", "unknown")] += 1
                elif line.startswith("route-audit timing phase=physics_and_controls "):
                    timing = dict(item.split("=", 1) for item in line.split() if "=" in item)
            observed = sum(counts.values())
            complete = (code == 0 and counts.keys() <= set(states) and timing.get("samples") == str(ticks)
                        and all(key in timing for key in ("p95_ms", "p99_ms", "max_ms"))
                        and f"route-audit observed={observed} ticks={ticks} sample_ticks=10" in lines)
            result = "ran" if complete else "incomplete"
            table.writerow([level, result, observed, *(counts[state] for state in states),
                            *(timing.get(key, "") for key in ("p95_ms", "p99_ms", "max_ms")), log.name])
            output.flush()
            print(f"{level}: {result}, {observed} patrols, {counts['blocked']} blocked", flush=True)
            failures += not complete
    return int(failures > 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("retail", "pack", "lab", "logs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--ticks", type=int, default=120)
    parser.add_argument("--world-patrols", action="store_true",
                        help="follow each level's initial population without accepting a project")
    args = parser.parse_args()
    if not 0 < args.ticks < 2**32 - 1:
        parser.error("--ticks must be a positive runtime tick count")
    root = args.retail.resolve(strict=True)
    lab = args.lab.resolve(strict=True)
    overlay = ["--mod-dir", args.pack.resolve(strict=True)]
    config = configparser.ConfigParser()
    config.read(root / "game.cfg", encoding="cp1251")
    args.logs.mkdir(parents=True, exist_ok=True)
    levels = sorted(config.items("Levels"), key=lambda item: int(item[0]))
    if args.world_patrols:
        return audit_world_patrols(levels, root, lab, overlay, args.logs, args.ticks)
    failures = 0
    with (args.logs / "summary.csv").open("w", encoding="utf-8", newline="") as output:
        table = csv.writer(output)
        table.writerow(["level", "center", "project", "required_missions", "result", "detail", "log"])
        for index, level in levels:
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
