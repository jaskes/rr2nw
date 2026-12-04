"""Run a retail gameplay check through the shared offscreen guard on Windows."""
import json
import os
from pathlib import Path
import subprocess


def run_game_check(command, *, output, point=None):
    if os.name != "nt":
        data = None if point is None else (point + "\n").encode("ascii")
        return subprocess.run(command, input=data, stdout=output, stderr=subprocess.STDOUT)

    # Transport values as data, including paths containing spaces or quotes.
    guard = Path(__file__).resolve().with_name("Invoke-GameCheck.ps1")
    env = {**os.environ, "RR2NW_CHECK_GUARD": str(guard),
           "RR2NW_CHECK_GAME": str(command[0]),
           "RR2NW_CHECK_ARGUMENTS": json.dumps(list(map(str, command[1:])))}
    script = ("$ErrorActionPreference='Stop'; $code=-1; "
              "[string[]]$arguments=ConvertFrom-Json -InputObject $env:RR2NW_CHECK_ARGUMENTS; "
              "& $env:RR2NW_CHECK_GUARD -Game $env:RR2NW_CHECK_GAME -GameArguments $arguments ")
    if point is not None:
        env["RR2NW_CHECK_INPUT"] = point
        script += "-StandardInput $env:RR2NW_CHECK_INPUT "
    script += "-ExitCode ([ref]$code); exit $code"
    return subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
                          env=env, stdout=output, stderr=subprocess.STDOUT,
                          creationflags=subprocess.CREATE_NO_WINDOW)
