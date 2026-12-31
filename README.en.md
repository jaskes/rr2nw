# RR2NW

[Русский](README.md) · [Original vs. HD · 2:25](https://jaskes.github.io/rr2nw/hd/) · [Screenshots](docs/screenshots/README.md) · [Build on Windows](#modern-build-foundation) · [Project thread](https://www.old-games.ru/forum/threads/russkaja-ruletka-2-zakrytye-planety-remejk.120870/)

[![Riding a dragon towards the sunlit castle in the Kingdom](docs/screenshots/thumbs/02d-dragon-castle.jpg)](docs/screenshots/02d-dragon-castle.png)

*A dragon’s-eye view in Preview 3. The game includes 27 widescreen cockpits and 16 HD cutscenes at 1920×1440 and 15 fps.*

Community continuation and preservation project for *Русская рулетка II:
Закрытые планеты* / *Russian Roulette II: The Next Worlds* by Logos.

Explore worlds connected by portals, take on missions for competing factions
and switch from walking to driving and flying. This Windows x64 prototype
can start all nine retail maps. Some patrols still get stuck and the full
campaign remains unverified.

[**Watch all 16 cutscenes side by side**](https://jaskes.github.io/rr2nw/hd/) · [Download the comparison video](https://jaskes.github.io/rr2nw/hd/rr2nw-hd.mp4)

<table>
  <tr>
    <th align="center" width="50%"><a href="https://jaskes.github.io/rr2nw/hd/#civil1">City resident at the radar station</a></th>
    <th align="center" width="50%"><a href="https://jaskes.github.io/rr2nw/hd/#napoleon">Island resident with a map</a></th>
  </tr>
  <tr>
    <td align="center"><a href="docs/screenshots/hd-civil1.jpg"><img alt="Two green radar screens at the control desk" src="docs/screenshots/thumbs/hd-civil1.jpg"></a></td>
    <td align="center"><a href="docs/screenshots/hd-napoleon.jpg"><img alt="An island resident in a white hat looking over a map" src="docs/screenshots/thumbs/hd-napoleon.jpg"></a></td>
  </tr>
</table>

[**Download the standalone Windows x64 game**](https://github.com/jaskes/rr2nw/releases/download/v0.1.0-preview.3/RR2NW-Windows-x64.zip).
Extract the entire ZIP into a new folder and open **RR2NW.exe**. Press **Enter**
to skip the intro and start a new game. The archive includes all nine maps,
the Russian game files by Logos, cutscenes, sound and the prepared campaign.
No CD, previous installation, Python or internet connection is required to play.

The default is Direct3D 11 at 2560×1440. Hold **Ctrl** at launch for 640×480
software rendering. Settings and saves live in `%LOCALAPPDATA%\RR2NW\Preview3`.
Saves from the previous preview are kept separate. For local builds you can
use the included `data` folder as your data root.
See the [QHD playtest](#qhd-playtest-on-windows) for a source build.

The repository contains an approximately 18 January 1999 source snapshot. It
is not the retail source tree: the historical release date is 26 March 1999,
while the currently verified official Russian CD was mastered on 27 May 1999
and contains substantial later content changes.

Original files were provided by developer Svyatoslav Obraztsov (Suavik) with
permission from Logos. Original attribution and [License.txt](License.txt) are
preserved.

The [geometry atlas](docs/geometry-atlas/README.md) shows 106 original models
from the nine campaign maps, including vehicles and creatures introduced by
mission scripts. Each sheet gives dimensions in metres and three views at a
common scale. Selected sheets identify the Roller's drums, the feet of rideable
creatures and the wheels of the steam pusher and transporter.
The [downloadable atlas](docs/geometry-atlas/RR2NW-Geometry-Atlas.pdf) includes
all 106 sheets, a linked contents page and bookmarks for individual models.

## Current direction

Version 1.0 is Windows-first:

- modern reproducible CMake build;
- stable operation on current 64-bit Windows 10/11;
- a playable official retail campaign with reliable navigation and capable enemies;
- no required CD mount, legacy setup, Intel RSX, dgVoodoo or disabled OS
  protections;
- compatible saves, deterministic replay foundations and crash diagnostics;
- external data-driven mod packages.

Windows x64 is the primary game and tools build. Windows x86 remains available for
[same-revision acceptance](docs/design/physics-navigation/Delivery.md#переход-на-windows-x64).
Linux, macOS and multiplayer remain later work.

The project uses a **modernization-first** plan. Automated manifests, retail
diffs and clean fixtures are the initial reference gate; PCem/Windows 98 manual
testing and a completed Watcom rebuild are not prerequisites for beginning the
modern port.

See the detailed [Windows-first roadmap](docs/Roadmap.md) and
[documentation index](docs/README.md).

## QHD playtest on Windows

Run `tools/physics/New-CampaignPlaytest.ps1` with `-DataRoot` pointing to the
retail installation and `-Destination` pointing to a new folder. The campaign
shortcuts use `--prefer-qhd` on first launch. Saved settings take precedence.
The 640×480 shortcut uses independent display settings and the same slots.
In Video, select borderless and the 2560×1440 world option. Startup falls
back to windowed software rendering if the D3D11 hardware device cannot start.

ZAV retains visibility and draw order. The hardware path submits projected
triangles, sprites and particles to an indexed 2560×1440 target. Background
blends use the original palette tables. The new QHD cockpits retain the original optical centre, working gauges and
sights. Software rendering uses the original panels. If HD decoding is
unavailable, the game plays the original FLC. Saving reads the centre crop once for the preview.
Camera translation interpolates between fixed 40 Hz positions. Aim, simulation
and saved poses stay on the authoritative tick. Movement saves require the
same executable that wrote them.

For local profiling, set `RR2NW_FRAME_TRACE` to a writable CSV path. Intervals
measure completed presentations in gameplay, including any inter-frame wait.
GPU timestamps cover world draws only. Optional `RR2NW_CAPTURE_BMP` captures
one frame at or after `RR2NW_CAPTURE_TICK` and stalls that frame for readback.
Exclude capture and loading from pacing results. The interactive QHD loop
prepares a frame ahead of its 60 Hz presentation deadline and skips expired
presentation slots. This does not change desktop display settings or the
simulation clock. When tracing, set `RR2NW_TIMING_BASELINE=1` to compare the
previous 12.5 ms loop limiter on the same executable. Set it to 2 to do
all deadline waiting just before presentation. The default reserves time
for simulation and rendering, then polls input and waits only for the
remaining time before presentation. Early and late waits are recorded
separately. In baseline mode the inter-frame sleep is outside both columns.
Step rows split the fixed simulation into Arena and movement work. People and
mechanisms are subsets of controls, which in turn is part of total movement time.

The live physics world shares its Jolt workers with small batches of independent
navigation queries between steps. Results are applied in action order. Windows
selects up to four lanes including the caller, subject to process affinity,
CPU sets and physical core count. RR2NW_WORK_LANES=1 runs serially. Values
2 through 6 cap the lane count for comparison. RR2NW_PROFILE_ROUTES=1 reports
the actual concurrency and slow route operations. A range such as 2200:2500
also records individual operations during those ticks, including nested work.

On grades, wheel-plane estimates rank possible turns. Only a full placement
and swept clearance test can promote a pose to a parent in the search.
The chosen path is checked again from the actual vehicle before handoff.
A save stores both pending and fitted edges. Steering archives use ARC2
and remain specific to the executable that wrote the save.

## Current status

The opt-in movement build runs the new physics in all nine retail level starts.
The Roller and Jeep have completed their authored 03N guide patrols in the game
loop. On 05D a pedestrian has climbed the harbour ramp, crossed the deck and
returned to the ground. Other routes still stall. Campaign completion, combat
AI and player acceptance remain open. The [physics and navigation checkpoint](docs/design/physics-navigation/Progress.md)
records the scenarios, results and outstanding work. The [design](docs/design/physics-navigation/README.md)
describes the architecture and acceptance criteria.

The default branch, `master`, contains the published prototype and will be updated only for releases. Active development continues on [`develop`](https://github.com/jaskes/rr2nw/tree/develop).

The MSVC x64 build produces `rr2nw.exe`, which
loads all nine May retail Levels from an installation or mounted CD, constructs
the recovered gameplay/service graph and renders the real textured scene. The
software path owns and clears the 640x480 frame, supports all twelve submitted
polygon families, perspective textures, Gouraud shading, haze, transparency,
the retail `DITH.DTH` texel-offset mode and palette-driven dynamic lights.

`Vehicle.Default` owns live input, physics and camera state. The admitted graph
also includes Taxi/F1 transitions, cockpit panels, primary fire and Bullet
effects, People, Tank/Cannon and the first Commander/TankGroup mission chain.
Initialization and teardown are transactional, diagnostics publish renderer and
gameplay evidence, and the automated tests run in Debug, Release and
RelWithDebInfo. Retail integration runs separately against player-supplied data;
a green CTest run alone does not prove the playable campaign. Ordinary startup
offers New Game, Continue and Load over a disposable live scene. Mission-result
messages and moving reward Artifacts use their recovered gameplay owners.

Versioned LCN1 continuation, deterministic Vehicle controls and eight atomic
RR2SLOT1 files survive a destroyed and recreated Level. Deterministic schema-1
mod stacks and restart-applied profiles bind complete content identity to saves.
Full retail-world save import, broader manual campaign acceptance and final
visual parity remain open. The frozen 0.1.0 package is a historical technical
candidate, not accepted gameplay. Navigation failures must be resolved before
returning to a new package and its Windows 10/11 manual ledger. Linux/macOS and
multiplayer remain post-1.0 work.

The latest review, verified development checkpoint and next acceptance gate are
recorded in [DevelopmentCheckpoint.md](docs/DevelopmentCheckpoint.md).

Use [the Windows retail acceptance guide](docs/ManualAcceptance.md) to select a
Level without editing `game.cfg`, sweep all retail Levels or record a manual
driving/Alt-Tab result. The first data-pack contract and example are described
in [the modding guide](docs/Modding.md).

### Earlier M1 integration notes

Milestone M0 is complete: deterministic manifests, source/retail diff, stable
parity IDs, PE inspection, a verified read-only retail fixture, private Windows
state capture and a bounded launch observer are implemented and tested. M1 is
active: the first design-library boundary and both legacy script libraries now
build and execute under MSVC Win32. The eight-object Arena kernel archive also
builds, with its event-state transport covered by an executable contract. The
complete Arena storage archive and its low-level save backend now build and
round-trip state as well. The core `SimulationContext` is now executable, and
the first two-object object-base boundary (`Route`) compiles and runs without
Supervisor or renderer stubs. Fountain branch serialization and pool recovery
also build independently of the renderer, while the complete recovered
`Fountain.cpp` is held as a warning-free compile gate. Vehicle static state now
round-trips through the real save backend, and all four recovered Vehicle
translation units form a strict warning-free compile gate. The first bounded
Windows `rr2nw.exe` now starts without the legacy installer, validates an explicit
read-only retail data directory and records a deterministic pre-content marker;
the recovered gameplay runtime and level-ready gate are still open.
The first link-dependency tranche now builds the real config parser and Player,
executes `ICarrier`/`IArtefact` carry behavior, and compile-gates the complete
Artefact source. A diagnostic link probe reduced Vehicle's unresolved surface
from 77 to 53 symbols. The second tranche executes the real MPROJ tree/heap,
Level attributes and bounded DebugMap mission/input boundary, while the full
DebugMap is a warning-free compile gate. Its dependency tranche reduced the
probe to 39 symbols. The following tranche compiles the complete Arena physics
unit, executes the original angle/sphere/dynamic collision algorithms and
moves god-mode storage behind a shared owner. The probe now exposes 34 symbols,
then falls to 26 after connecting view projection, haze/terrain waterline,
ZAV scene/viewport and the 40 script-viewpoint slots. Complete recovered
`MOVINGOB.CPP` and `VESSEL.CPP` compile gates plus a bounded scene/Vessel
runtime boundary then reduce it to 22. Scene and Vessel draw dispatch now link
and execute without opening graphics; the remainder is concentrated in
panel/graph, Hardware/briefing/timing, Taxi and RSX services.

The reviewed aggregate baseline is in
[reference/reports/m0-baseline.json](reference/reports/m0-baseline.json); full
retail/install manifests remain local and ignored.

## Modern build foundation

Use Visual Studio 2022/MSVC. Both architectures support Debug, Release and
RelWithDebInfo (playtest) in separate build trees.

```powershell
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-playtest --parallel 4
ctest --preset windows-msvc-x64-playtest
```

For a control build, substitute `x86` for `x64` in all three preset names.
The Windows package and campaign playtest tools default to x64. For Win32,
pass `-BuildDirectory build/windows-msvc-x86` to `tools/release/New-WindowsPackage.ps1`
or `-Game build/windows-msvc-x86/RelWithDebInfo/rr2nw.exe` to
`tools/physics/New-CampaignPlaytest.ps1`. Set `RR2NW_ACCEPTANCE_ARCH=x86`
for the optional Win32 acceptance scripts. Explicit build roots take priority.
The package name and manifest use the architecture of both PE images. For
cross-architecture checks, use separate settings, diagnostic and save paths
and separate `RR2NW_NAV_CACHE` directories. Test existing saves on copies.

This currently builds the recovered math, tagged-filesystem and assertion
aggregates, all 14 translation units in the legacy script compiler/runtime
libraries, all eight objects from `kernelw.lib` and the complete Arena storage
archive, plus the first two objects from `obasew.lib`'s Route module and the
complete Fountain object with its renderer-independent state boundary. It also
compile-gates all four Vehicle objects and links their renderer-independent
state boundary. CTest covers ABI/PRNG/vector/matrix behavior, tagged-file
nested round-trip, legacy config parsing and clean truncation rejection,
compilation/execution of a minimal script in the
original bytecode VM, Arena event payload/label-registry state, and read-only
save-file round-trip with clean truncated-payload rejection. It also executes
`SimulationContext` object/event lifecycle and Route geometry/static-state
serialization, Fountain branch serialization and reconstruction of its
2,000-entry free list, Vehicle static-state save compatibility, and the shared
carrier lifecycle/save boundary. It additionally executes MPROJ tree/data/
project state, all Level attribute defaults/bindings and DebugMap's bounded
mission pool plus Hardware subscription protocol. It is not yet the game
executable or a completed M1 milestone. The suite also locks the Win32
`SBumpDef` ABI (120-byte Release and 128-byte Debug layouts) and executes
legacy angle interpolation, sphere timing, cubic coefficients, dynamic
collision response and god-mode state. The view-state contract covers legacy
projection scales and clip rays, haze/waterline defaults, ZAV pointer ownership
and all 40 script-viewpoint slots without creating a window or renderer. The
scene contract also executes moving-object visibility dispatch, Vessel shield/
weapon bonus arithmetic and the original encoded message bytes while keeping
the disabled legacy sprite/laser raster bodies explicitly outside this gate.
The normal build also produces `rr2nw.exe`; its automated launch contract uses
a synthetic nine-level fixture and verifies that startup does not alter data.

An original retail Level can be selected without changing its `game.cfg`:

```powershell
& ".\build\windows-msvc-x64\RelWithDebInfo\rr2nw.exe" --data-dir "X:\path\to\retail\nw" --start-level "Level.03N"
```

The executable reads retail content in place and writes diagnostics to the user
log directory (or an explicit `--diagnostics-dir`). It does not modify the
selected retail root. See [ManualAcceptance.md](docs/ManualAcceptance.md) for
the automated and interactive evidence contracts.

## Verified baseline findings

- Published runtime snapshot: 1,403 files.
- Official May retail data directory: 6,768 files.
- Common paths: 1,287; exact: 937; changed: 350.
- 181 of 237 common `.SCI` files and 47 of 57 `.SC` files differ.
- Retail adds the absent `Level.07N` runtime directory.
- The verified retail `nw.exe` executes code from a data-only PE section; on a
  DEP OptOut system this strongly correlates with the repeated modern-Windows
  `0xc0000005` crashes. Release builds must fix the layout and must not require
  disabling DEP.

Details and acceptance rules are in [RetailParity.md](docs/RetailParity.md),
[ReferenceBuild.md](docs/ReferenceBuild.md) and
[BehaviorDecisions.md](docs/BehaviorDecisions.md).

## Historical build note

The original tree expects:

- Turbo Assembler;
- Watcom C/C++, most likely 10.6;
- `angel.exe`/`angelmasm.exe`;
- a `C:\nw` source path in several BAT/make files;
- `disgnwr.make` to build `designwr.lib` because its original makefile was
  missing from the recovered archive.

This toolchain remains an optional reference lane. The active product target
is described in [Architecture.md](docs/Architecture.md).

## Data and distribution

The Windows preview on GitHub Releases includes game data and the campaign
overlay. Original game files were developed and provided by **Logos**.
Disc images, original executables, old installers, player saves and
diagnostics stay outside the package.

See [DataProvenance.md](docs/DataProvenance.md) and
[ReleaseProcess.md](docs/ReleaseProcess.md).
