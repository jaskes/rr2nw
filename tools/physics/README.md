# Physics/navigation admission tools

These tools do **not** enable the new physics in `rr2nw.exe`. The current gate
is recorded in [Progress](../../docs/design/physics-navigation/Progress.md).
Use the x86 presets and explicit -Game or -Lab paths for control runs.
Run from the repository root with MSVC 2022 x64 and CMake 3.24+.

```powershell
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-playtest --parallel 4
ctest --preset windows-msvc-x64-playtest --output-on-failure
python tools/physics/test_inventory.py -v
python tools/physics/inventory_retail.py --retail-root 'E:\Games\The Next Worlds' --output build/physics-admission/retail-inventory.json

# Pure synthetic backend + resource-decoder cases; no retail files needed:
& build/windows-msvc-x64/src/movement_lab/RelWithDebInfo/rr2nw_movement_admission.exe

# Read-only retail geometry: all static objects and all 512x512 terrain cells:
& build/windows-msvc-x64/src/movement_lab/RelWithDebInfo/rr2nw_scene_geometry_admission.exe 'E:\Games\The Next Worlds\Level.03N'

# Existing runtime at 40 fixed 25 ms frames; stdout includes legacy diagnostics:
& build/windows-msvc-x64/src/movement_lab/RelWithDebInfo/rr2nw_live_profile_admission.exe 'E:\Games\The Next Worlds\Level.03N'
```

Repeat both retail tools for the nine directories listed in the installation's
`game.cfg [Levels]`. They allocate software render buffers but do not open a game
window. The live catalog runs the **existing** startup with destructive startup
diagnostics disabled. Its separate animation analysis happens afterwards in the
disposable process; it does not certify the maximum campaign population. Attributes
are effective values from the engine's reflection; model bounds are the current
LOD 0 pose. `uncreated=1` means that a script object is not an active physical unit.
`vessel-profile` rows include initialized defaults from the real legacy reader,
not only fields present in `vessels.cfg`. A configured dynamic is not necessarily
referenced by VehicleAttr; join by `m_dynamic` before counting supported families.

Repeat the synthetic target under `windows-msvc-x64-debug` and
`windows-msvc-x64-release` for the other configurations. The CTest case is named
`movement-backend-admission`. Geometry and profile runs require separately
installed, legally owned data and are intentionally not made unconditional CTest
fixtures. No retail meshes/textures/scripts are copied into this repository.

Pinned sources/options are in `cmake/MovementDependencies.cmake`; redistribution
must include `third_party/notices`. Source-level parser tests intentionally cover
malformed binary boundaries and comment/string ambiguity. They do not execute
the retail script language and do not replace the live catalog.

## Прогон движения на полной геометрии

`rr2nw_scene_geometry_admission.exe "E:\Games\The Next Worlds\Level.03N" --motion`
дополнительно выбирает пустой ровный коридор по collision queries и печатает
его координаты. Это исследовательский P0-прогон пяти семейств с одним/двумя
подшагами, не проверка заданного миссионного маршрута. Каталоги запуска и
сборка исполняемых файлов приведены выше.

## Physics owner

`rr2nw_physics_world_admission` / CTest `physics-world-admission` checks the
new owner API: atomic spawn refusals, ground/bridge selection, footprint and
ceiling, slopes, handle invalidation, topology restore, allocation history and
2000-tick exact continuation. Repeat in Debug/Release/RelWithDebInfo.

`rr2nw_physics_retail_admission.exe "E:\Games\The Next Worlds\Level.03N"`
loads the full imported world and measures 209/418 active bodies, then
repeats 400 ticks after restore. It runs rigid-only and approximately 80%
CharacterVirtual / 20% rigid-box cases, then the same character population with
wheeled/tracked suspension controllers instead of the boxes (`controller_mode`
0/1/2 respectively). This is a solver/controller baseline, not the final mixed
navigation/water/render benchmark or gameplay acceptance. Mode 3 replaces half
the chassis with hover/plane bodies, spawned at 1000 m; it measures controller
load, not obstacle-clearance routing.

`rr2nw_flight_admission` / CTest `flight-admission` exercises force-controlled
hover/plane motion, low-speed lift loss, power-off gravity, attitude limits,
wall/opposing-unit contact, high-speed CCD and topology restore. Repeat in all
three configurations. These checks do not certify the old game runtime.

`rr2nw_water_admission` / CTest `water-admission` checks triangle-based terrain
depth, waterborne placement, draft, buoyancy, manoeuvres, opposing boats and
restore. `rr2nw_physics_retail_admission.exe "E:\Games\The Next Worlds\Level.02N" --water`
selects a clear 48 m water course through read-only placement checks, then drives
the boat for 400 ticks and repeats after restore. The source scene waterline and
course coordinates are printed. This is a generic test hull on real geometry,
not the mission's ship model or an amphibious shore-transition test.

The same water CTest also covers neutral underwater Character/Wheeled/Tracked
motion, submerged ground placement/contact, capability gating, bidirectional
shore transitions and exact continuation from a transition snapshot.
`rr2nw_physics_retail_admission.exe "E:\Games\The Next Worlds\Level.02N" --amphibious`
selects a clear moderate shore course, moves all three generic profiles out of
water and back, then repeats the complete exercise after restore. It reports the
coordinates and elapsed ticks. The course selector is a fixture picker, not a
general navigation planner or proof that an arbitrary mission route is passable.

`rr2nw_surface_admission` / CTest `surface-admission` covers moving supports,
bounded surface targets, queued-target restore, fast translating walls and
occupied-rotation refusal. These are rigid surfaces, not legacy vertex morphs.
`rr2nw_physics_retail_admission.exe "E:\Games\The Next Worlds\Level.03N" --surfaces`
compares the same mixed 209/418 population before and after adding a synthetic
moving surface above the map with a 20 m/s bound. This measures the cost of
contact prediction; it does not certify the campaign's animated machinery.

## Drive a stock chassis between two points

`--chassis-order=<attribute>` runs one wheeled or tracked chassis, including
tracked profiles with articulated feet, on the installed level. It settles the
vehicle on its suspension for 60 ticks and issues a destination to the game's
ground vehicle follower. The input is one line containing the starting body
centre XYZ, heading in radians, minimum and maximum support height at spawn,
target body centre XYZ, cruise speed in m/s and maximum number of driving ticks.
Coordinates are in world metres, with Y up. The vertical interval distinguishes
roads that pass over one another.

```powershell
$lab = 'build/windows-msvc-x64/src/movement_lab/RelWithDebInfo/rr2nw_retail_unit_movement_admission.exe'
$data = 'E:/Games/The Next Worlds'
$order = '1436.45719 321 -4924.78092 -2.75825 317 319.5 1427.48107 320.4 -4947.03916 4 1200'
./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @("$data/Level.03N", '--chassis-order=peop.attr.Jeep.P1') -StandardInput $order
```

An arrival requires a physical stop within 0.5 m horizontally and 0.8 m
vertically. The `chassis-order` row gives the driver's result, final position,
errors, minimum vertical component of the chassis up vector, and ticks with
no load-bearing wheel. Stalls, timeouts and refused spawns return a nonzero
exit code. The original static level geometry is present. Use the populated
route and mission checks for traffic interactions.

## Compare fleet results

Run `python tools/physics/compare_fleet_mobility.py BEFORE AFTER` on the
two output directories from `Test-FleetMobility.ps1`. Keep the log names
and use the same courses, profiles and control inputs in both runs.
Exit code 1 means at least one previously successful drive failed or
became ineligible. Exit code 2 indicates incompatible or malformed data,
including duplicate fields and non-finite course coordinates or motion
measurements. Exit code 0 allows pre-existing failures. Review `outcomes`
for the complete breakdown.

The report separates rejected drives (`refused_runs`) from distinct
failed starts (`refused_poses`). A straight course uses one pose per
profile for both controls. The direct and follower headings on a bend
can differ, so each control gets its own entry. Counts stay separate
across maps, seeds and reference radii. Changes between `NoSupport` and
`Occupied` count as changes even when both drives failed. The comparison
rejects missing or invalid spawn codes and conflicting placement results
at the same straight start.

## Plan and drive the surveyed ground courses

Use `--fleet-routes=<seed>` on the retail movement lab with the same
level and placement pack as `--fleet-mobility=<seed>`. See the
[launch commands](../../docs/design/physics-navigation/Delivery.md).
Each ground profile gets one attempt per dry course. The route test
plans on the surveyed layer and keeps the original finish. It runs
without mission traffic. Read `route-run` and `route-summary` separately
from the direct drive and steering results.

A `left-lane` result in this mode means the actor arrived and met the
stop checks but strayed over 2 m from the course axis. It counts as a
failure and is included in `stopped_outside_lane`. Check `start_nav`,
`finish_nav`, `path_reason` or `walk_reason` for planning failures.
A missing polygon alone does not establish that the goal is physically
unreachable.

## Drum contact during the S22 drive

Run `python tools/physics/drum_support.py <diagnostics-dir>/s22-encounter.log`
after a full `--s22-encounter-smoke sortie` or its resumed drive. The client
records the initial support, each change and the exclusive end tick. Older
logs with only occasional tilt samples cannot determine these durations.

Each interval includes its first tick and excludes its end. Each tick spans
25 ms. The rear and front totals each include the time with both drums
unsupported. The last interval can end at the observation boundary, so
the end of the log alone does not establish renewed contact. These readings
describe registered drive contacts. The chassis can still rest on a crest.

## Ordinary startup without destructive self-tests

### Survey the campaign opening on every installed map

Run from the checkout with the placement pack used by the game. Each
catalog comes from the level's live recruitment centres and project table.
Each eligible centre/project pair gets a fresh process, original mission
script, and the requested number of fixed simulation ticks. The runner
uses the shared offscreen guard on Windows.

```powershell
$lab = 'build/windows-msvc-x64/src/movement_lab/RelWithDebInfo/rr2nw_retail_unit_movement_admission.exe'
python tools/physics/check_campaign_routes.py 'E:/Games/The Next Worlds' <placement-pack-directory> $lab build/physics-admission/campaign-routes --ticks 120
```

`summary.csv` records the first failure and the individual log for each
entry. A locked row records the mission count required by the commander.
A successful row covers the specified opening interval (120 ticks = 3 s).
The runner exits with status 1 when a mission fails. An incomplete catalog
or interrupted process raises an error and leaves the collected rows on disk.

For a patrol created by a contract, pass `--mission <center> <project>` as
the last option to `--runtime-ground-route-fit=<route>` or
`--runtime-ground-patrol=<route>`. The first checks body placement at each
marker with the other units present and accepts `--preview <image.png>` to
inspect the actor one second after mission issue. The second follows the
actor through its markers and checks the published position against its
physical body on each tick. Use `--max-ticks <N>` before `--mission` to
bound the observation. Air patrols support the same mission selection.

For the upright walkers on 03N, run `--runtime-ground-patrol=def.rb11`
with `--max-ticks 4200` and `--runtime-ground-patrol=def.rb14` with
`--max-ticks 2400`. Use the campaign placement pack. The courses return
to their starting markers after 13 and 7 legs respectively. The report
includes the lowest vertical component of the body's up axis and the
longest interval without a loaded foot. Setting `RR2NW_FOOT_TRACE=1`
also records the individual heel and toe contacts every five ticks.

To observe a later contract with the preceding actors still on the map,
repeat the trailing `--mission <center> <project>` arguments in campaign
order. Runtime route audits, named patrols, point orders and occupied marker
fits support this. Each preceding contract must support the kill-objective
hand-in probe with no centre reward. The probe records the number of
controlled kills and passes through the recruitment centre's eligibility
and result handling. The last contract runs with its normal objectives.

```powershell
./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    'E:/Games/The Next Worlds/Level.02N', '--runtime-route-audit=120',
    '--mod-dir', $pack, '--mission', 'Magician.Recruit.0', 'ProjectA13',
    '--mission', 'Magician.Recruit.0', 'ProjectA19')
```

For one mission, the route audit also prints the player's mission counts at
the final tick. An exit code of zero means the simulation reached that tick.
Read `active`, `won`, and `failed` to see the gameplay outcome. For example,
on the Buka retail data with placement pack 1.14.0, leave the player idle
after accepting the ship escort on 01D:

```powershell
./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    'E:/Games/The Next Worlds/Level.01D', '--runtime-route-audit=5240',
    '--mod-dir', $pack, '--mission', 'Recruit.Flyers', 'Flyer_03')
```

Set `$pack` to the generated placement pack directory. At 120 ticks the
only mission is active. At 5240 ticks the expected counts are `missions=1
active=0 won=0 failed=1` after the loss of the ship.

### Verify the unmodified start on one map

`rr2nw_startup_admission.exe "E:\Games\The Next Worlds\Level.03N"` runs the
production initialization path, verifies the original bootstrap Vehicle ID,
absence of the Taxi probe replacement, unexecuted diagnostic counters, unchanged
roster/time across begin-loop, and 40 real fixed frames. Repeat on all nine Levels.
Retail data are read-only and required separately; this is not an unconditional
CTest fixture or a visible gameplay test.

`RecoveredGameServices_UseRuntime()` defaults to production. Explicit `true`
enables destructive startup probes in disposable smoke executables; the game CLI
does this only with `--runtime-smoke`. Changing this mode after platform/session
initialization is rejected. Resource/reference validation and actual animation
binding remain active in production; only synthetic exercises are skipped.
