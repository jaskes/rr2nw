# Development checkpoint

## Current continuation - 2026-11-20

The active architecture is [the physics/navigation design](design/physics-navigation/README.md),
with priorities in [NavigationAndCampaignPlan.md](NavigationAndCampaignPlan.md):
new arcade physics and correct spawn/contact ownership, general navigation for
all supported units, then capable campaign opponents. CTI and standalone skirmish
are deferred. The user confirms the tested build still has broken movement and
airborne ground-vehicle spawns. Position jumps, robot overlap, slope/guide failures
and ineffective enemies remain open; earlier automated passes do not close them.

The user explicitly resumed implementation on 2026-11-20 and requested an active
goal through the finished solution. Work now continues on `codex/physics-navigation`;
see [Progress.md](design/physics-navigation/Progress.md) for measured results.
The selected direction is Jolt plus small gameplay controllers and Recast/Detour,
subject to P0 verification. The user permits preliminary x64 migration if needed;
there is no current evidence that it is required. Preserve the game's feel and
measure cost instead of optimizing for the fewest lines or building a framework.

The last committed technical baseline is `4e6b282f104a` (2026-09-06).
Its frozen package and unchanged archive hash were rechecked on 2026-11-17;
the manual ledger had eighteen pending rows at that check. That package remains local
historical evidence. No new gameplay reproduction or fix is claimed by this
plan update. The review evidence below is the 2026-09-06 snapshot.

## Historical review: verified starting point (2026-09-06)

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

## Next implementation gate after design review

P0 in [Delivery.md](design/physics-navigation/Delivery.md): pin and validate the
backend on the actual toolchain, inventory movement profiles and collision geometry,
establish scale and whole-motion measurements, and prove the small integration
fixture. PHY-01 and NAV-01…04 are mandatory regressions for the replacement.
Implementation is authorized by the user's active goal, not merely by this list.

The clean post-review archive was prepared under `build/rc-20260906/`; its
`CANDIDATE.md` and verifier output under `build/rc-20260906-verify/` preserve
the earlier package identity and all-pending manual ledger. Do not overwrite
that evidence. New runtime changes require a new frozen package and fresh
acceptance under [WindowsPackage.md](WindowsPackage.md).
