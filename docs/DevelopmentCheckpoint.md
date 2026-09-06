# Development checkpoint - 2026-09-06

## Verified starting point

Work resumed in `C:\Users\jaskes\rr2nw` on `develop` at
`35341e3f4f16a9cf32c066140d70f84a76b3d81f`. A live remote comparison found
`origin/develop` at the same commit; local/origin/upstream `master` remained at
`d5d8e94b`. There were no tracked local modifications before this review.
Existing untracked `manual-logs/` contains local evidence and was preserved.

The last three commits were:

| Commit | Delivered behavior |
| --- | --- |
| `35341e3f` (August 15) | Mission-result/Portal messages and source-owned Artifact free flight |
| `373443e4` (August 14) | Canonical campaign root, last-save title background, removal of the full-client black erase |
| `00ad7170` (August 12) | Transactional startup title with New Game, Continue and Load |

The active toolchain is CMake/MSVC Win32, with Debug, Release and
RelWithDebInfo presets. The historical Watcom handoff is archival context;
it does not describe the current build or the remaining release gate.
The first public target is **0.1.0**, with full campaign acceptance reserved
for the later 1.0 definition in [Roadmap.md](Roadmap.md).

## Review and continuation

The review focused on the last three commits' startup, presentation and reward
boundaries, their callers and the acceptance harness. It was not an exhaustive
audit of every legacy subsystem.

Two reproduced P2 defects in the last console integration were corrected:

1. **Duplicate presentation.** `GameConsole::Draw()` calls `GRDumpScreen()`;
   `RunFrameInternal` called both, producing six screen-copy attempts for three
   completed gameplay frames. `DrawOverlay()` now composes messages, and the
   maintained frame loop owns the one checked presentation. The old `Draw()`
   entry point still presents for standalone briefing callers.
2. **Messages overwrote menus.** The console pass followed `DrawInGameShell`,
   so a centered mission message painted 525 pixels over the pause card in the
   Level.03N reproduction. The shell is now the final layer. The regression
   proves that the real retail font paints a nonempty message, then requires
   zero changed pixels inside both the pause and title cards.

`SGRSoftwarePresentStats::calls` counts all presentation attempts, including
headless calls. Physical-window counters retain their previous meaning. The
whole-process call count can also include WM_PAINT and synchronous briefings;
the one-per-frame assertion therefore measures an isolated gameplay interval.

The ordinary CTest service smoke now checks the independent console drawing
boundary without retail files. Full frame counting and menu pixel comparisons
run when the same executable receives a retail Level directory. The existing
mission-result gate continues to cover moving rewards, carry/drop, Portal
admission, continuation and rollback. Legacy non-ASCII bytes were preserved.

The front-end acceptance script now accepts `-Hidden` and finds its window by
process ID plus the maintained renderer class. This fixes its previous reliance
on `Process.MainWindowHandle`, which returns zero for hidden windows. The
non-interactive retail matrix also starts hidden; interactive observation keeps
its existing path. These changes permit background acceptance without selecting
an unrelated application window.

## Verification

Evidence is local under `build/review-20260906/`. The two original failures are
retained in `console-double-present-red.log` and
`console-menu-occlusion-red.log`.

| Local gate | Result |
| --- | --- |
| MSVC Win32 builds | Debug, Release, RelWithDebInfo passed |
| CTest | 76/76 in each configuration |
| Python reference tooling | 6/6 |
| Retail Level.03N service probes | 3/3; three present calls for three frames |
| Real-font menu pixels | Pause: 525 message pixels; title: 375; zero pixels overwrite either card in all configurations |
| Mission result/reward/carry/drop/Portal/rollback | 3/3 |
| RecruitCenter result-to-briefing presentation loop | 3/3 |
| Hidden New Game -> Save -> fresh-process Continue | 3/3 |
| Isolated nine-Level retail matrix | 27/27 |
| Patch/encoding checks | `git diff --check` passed; original non-ASCII bytes retained in all four edited legacy files |

The relevant summaries are `mission-result/summary.json`,
`presentation-loop/summary.json`,
`front-end-hidden-final/front-end-menu-summary.csv` and
`retail-matrix-isolated/summary.json`. Full service-probe output is in
`services-*-Level.03N.log`; CTest output is in `ctest-*.log`.

The first retail sweep overlapped the Windows front-end gate and rejected
three Debug rows with zero simulation ticks in the focus-sensitive cadence
probe. All 27 rows passed when repeated without another Windows gate running.
The rejected run remains in `retail-matrix/`; do not merge its rows into the
accepted report. Run Windows acceptance gates sequentially, including hidden
ones: process-local settings and saves do not isolate desktop focus messages.

These are local automated results, not a new remote CI run or human Windows
10/11 acceptance. The existing source-encoding compiler warnings also remain;
this slice does not claim a warning-free full build.

## Next bounded step

Prepare a clean post-review 0.1.0 package, verify its frozen archive and bind
the manual acceptance ledger to that exact ZIP. Windows 10 LTSC is available
locally; Windows 11 acceptance remains pending until a suitable host is
available.

Use the frozen package to repeat the visible Level.03N loop:
finish a mission, read its result, pick up the moving reward, drop it near the
Portal, deposit four Artifacts and verify the Level transition. Include title
New Game/Continue and pause-menu readability during that pass.

Run that same frozen archive through the nine Windows 10 and nine Windows 11
manual rows described in
[WindowsPackage.md](WindowsPackage.md) and [ReleaseProcess.md](ReleaseProcess.md).
Earlier package hashes and manual rows do not carry forward. This checkpoint
does not assert a completed human playthrough, a frozen RC or a release.
