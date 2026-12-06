# Fresh Level continuation (`LCN1`)

## Scope

`LCN1` version 1 is the first executable continuation container for the
recovered Windows Level runtime. It binds one canonical `AWV1` active-world
snapshot to one sealed `CTJ1` normalized-control journal at the same
authoritative tick and simulation time.

It is the internal persistence boundary used by the modern
[`RR2SLOT1`](SaveSlots.md) save-slot envelope, not an importer for retail
saves. Loading still starts the matching retail Level normally so its scripts,
attributes, models, textures, sounds and fixed pools exist, then overlays the
captured dynamic state transactionally.

## Container

All integer fields are little-endian:

| Field | Type |
| --- | --- |
| magic `LCN1`, version `1` | `u32`, `u32` |
| `AWV1` byte count | `u32` |
| sealed `CTJ1` byte count | `u32` |
| canonical `AWV1` bytes | byte array |
| canonical `CTJ1` bytes | byte array |
| container fingerprint | `u64` |

Each embedded part is capped at 64 MiB. The final fingerprint is FNV-1a over
the complete preceding container. Both embedded codecs retain their own
validation and fingerprints. Decode uses a temporary result and rejects wrong
magic/version, truncation, trailing data, corrupt embedded parts, a non-sealed
journal or a boundary mismatch without modifying the caller's destination.

The journal final tick/time must equal the active-world envelope tick/time and
both must identify the same simulation RNG algorithm. Restore additionally
requires the current Level identity and retail content fingerprint to match
the snapshot before any world mutation.

<a id="physical-campaign-sessions-version-2"></a>

## Physical campaign sessions (versions 2–5)

With `--new-movement`, a campaign with the Hardware service and a player writes `LCN1` version 5. The reader retains the layouts of versions 1–4. The header
adds the byte count for `MOV1` after the two existing counts. After the world
and controls come the movement bytes, the Arena scheduler data and the final
container fingerprint. The originating and receiving processes use the same
executable, retail Level and mod stack. A mode mismatch is rejected before
the Level is altered.

| Owner | State at the completed tick |
| --- | --- |
| Movement and mechanisms | Physical tick, authored mechanism phases, Jolt world, saved commands and player contact sensors |
| Arena bindings (BND1–3) | Body-to-instance identity, last published pose, occupied vehicle and roller axle angles. BND2 includes command-group tanks. BND3 also records the previous and current yaw of turning patrol guns. |
| Group orders (RET2) | Extends the patrol route stream with each commanded tank’s departure, destination and arrival radius. Each member restores its own follower and temporary obstruction state. Sessions with only ordinary patrols still emit RET1. |
| Route controllers | Patrol markers, waypoint cursor, retry and yield state, obstacle observations, water steering and hover passage search |
| Arena scheduler | Dispatch order of simultaneous live events and delayed removals. Removal targets use the class, symbolic name and instance ordinal |
| Input routing (v3) | Active subscriber slots in delivery order, their normal or exclusive modes, the exclusive owner, and pending subscription and mode changes. Owner names resolve against the newly constructed Level. |
| Unit routines (v4) | Scheduled AI commands retain the recipient's class, name, instance ordinal, dispatch time, label and command data. |
| Player collisions (v5) | Each pending contact retains its dispatch time and the recipient's class, name and instance ordinal. The reader binds both the sender and collision payload to the restored player. An empty list clears contacts accumulated during level startup. |
| Tank groups (TGRP v2) | Current AI state, locked targets and pending search, move and arrival events. A move timer includes its previous time argument. |
| Commanders (CMDR v2) | Script-addressable member slots, ordered routes, route geometry, current route, node and patrol direction. Records with default slot order and no route orders can use v1. |

The 04D escort exposed a queue mismatch on fresh load. The saved world had
27 events in equal-time groups. The diagnostic startup of the receiving
client left 104 additional player-to-portal contacts in those groups. The
other 27 event keys and times matched exactly. Contact delivery still uses
the original Arena scheduler. The slot replaces its outgoing collision queue
before the saved ordering is applied. The native physics archive also verifies
the executable fingerprint, so both processes must run the same binary.

Win32 build `54b365d1` wrote a slot on each of the nine installed retail
maps. Nine fresh client processes each loaded the matching map, reproduced
its saved world fingerprint, and left the slot file byte-for-byte intact.
On 04D the early diagnostic slot contained 327 pending portal contacts. The
mid-mission G0 and S22 slots each had an empty collision queue. A separate
04D disk replay from tick 3750 matched the uninterrupted run through tick
3850 with 118 routes and 139 physical bodies.

The game rebuilds the Arena, reconnects its pending events, validates the
physical world and controllers together, then resumes the fixed 40 Hz clock.
Portable smoke particles obtain their palette handles from the current
renderer. An active 04D portal fountain restores its branches, light and both
timers, preserving subsequent simulation RNG draws. Each new fountain branch keeps the palette index chosen by that RNG draw. Distinct indices may map to the same renderer handle, so the handle cannot identify which entry the simulation selected.

On Windows 10 LTSC, two independent processes compared each of the next 100
scheduled ticks on all nine retail Levels and from tick 900 of the populated
S22 mission. The lab compares complete container fingerprints each tick and
the complete bytes immediately after loading and at steps 1, 10 and 100. It
also tests rejection of a corrupted movement component and recovery of the
previous live session. The production executable saved and loaded a 03N slot
in separate launches. The native dialog saved a second slot, and the 04D
Portal advanced to 01D. Campaign completion and compatibility across different
physics builds remain separate acceptance work.

The G0 replay starts after the player walks from the 04D portal to the Actek
briefing and boards the issued walker. A fresh process reproduced ticks
2083–2182 with 142 physical bodies and 119 route controllers. This interval
includes a commander advancing a group along its assigned route. The restored
camera is published before visibility and sound queries, and each tyre recovers
its native steering angle before the first movement query.

The 02N campaign test completes Project2G02, admits ProjectA19, and saves the reward. An invalid destination exercises the rollback before the real portal opens 05D. A second process loads the 05D slot and compares its world fingerprint. The same test passed on 03N for ProjectS22 and ProjectA39 with the saved destination on 02D. Fresh Level entry initializes every vessel profile from its defaults before reading that Level's partial `vessels.cfg`. The 05D turtle then has the same physical suspension travel (0.65 m maximum) when reached by portal as on a cold start.

```powershell
& ./tools/acceptance/Invoke-CampaignQuestChainSmoke.ps1 -Configuration RelWithDebInfo -DataRoot 'E:/Games/The Next Worlds' -Level Level.02N -Center Magician.Recruit.0 -Project Project2G02 -ExpectedNextProject ProjectA19 -NewMovement -ModDirectory build/physics-admission/distribution/rr2nw.campaign-placement-1.9.0 -TimeoutSeconds 300
```

Run both commands against the same binary and placement pack. The S22 writer
activates the mission before recording. Use `--movement-archive-write` for
an ordinary Level start.

```powershell
$lab = 'build/windows-msvc-x86/src/movement_lab/RelWithDebInfo/rr2nw_retail_unit_movement_admission.exe'
$pack = 'build/physics-admission/distribution/rr2nw.campaign-placement-1.9.0'
$level = 'E:/Games/The Next Worlds/Level.03N'
& $lab $level '--movement-s22-archive-write=build/physics-admission/s22-branch.bin' --mod-dir $pack
& $lab $level '--movement-archive-read=build/physics-admission/s22-branch.bin' --mod-dir $pack
```

### Wheel controls and turret motion

The vehicle section (`VEH1`) owns the player's turret yaw relative to the
hull, its angular velocity, the steering and lateral input values, and the
strafe-mode switch. Version 1 already saves the hull and gun frames. At rest
their right axes determine the relative yaw even on a banked chassis with
an elevated gun. With a centred turret, matching right axes and neutral
controls, the writer keeps the original version 1 bytes.
Otherwise it appends the five control fields to the wheel record and writes
version 2. On loading an old native vessel snapshot or version 1 record,
the angle comes from the two frames and the missing motion and inputs start
at zero. New snapshots resume braking or acceleration from the saved rate.

An armed patrol with a horizontal `Gun` hinge stores its two most recent angles relative to the chassis in the movement binding. The renderer interpolates across the shortest arc. The loader resolves the pivot and modifier from the original model, validates that the reconstructed owner has the hinge, and reinstalls the same pose before the next tick. If every gun is centred at both boundaries, the writer keeps BND2. BND1 and BND2 load with centred guns.

## Capture boundary

Production capture differs from the admission probe:

- it does not inject synthetic missions or effect events;
- it does not run the deliberate corruption/rollback fixture;
- it captures the exact live admitted owner/event graph;
- it seals a copy of the live journal, leaving recording active in memory.

Capture is legal only after a completed simulation/drawable frame. Open
Explosion, Spark, Smoke or Corpse publications are rejected by their owner
codecs. `CLK1` must also be valid; in particular, the transient frame delta is
finite and no greater than the current 100 ms serialization ceiling. Failure
reports the exact owner or clock fields rather than a generic aggregate.

## Fresh-session restore

The service-level restore sequence is:

1. decode and validate `LCN1`, including content, Level and symbolic Vehicle
   target identity;
2. capture a second `LCN1` backup of the current target session;
3. detach the admitted semantic event queue;
4. pre-apply the saved `CLK1` boundary before owner references can compare
   saved timestamps with a new session's near-zero clock;
5. run all fourteen owner-allocation phases and all fourteen symbolic-reference
   phases, then rebuild every admitted `EVT1` record;
6. apply and verify the saved RNG, commit, and non-mutatingly recapture the
   admitted world;
7. require the recaptured world fingerprint to equal the source fingerprint;
8. rebase the existing live Vehicle-control owner to the restored Vehicle
   timestamp, derive focus/held actions from sealed `CTJ1`, resume the journal
   and accept new records only at or after the saved boundary.

Clock pre-application is repeated during the ordinary Clock reference phase.
Rollback likewise restores the backup clock before rebuilding backup owner
references, then reapplies it after reconstruction for exactness. This avoids
negative Vehicle dynamics deltas in either direction when the source and
target sessions have very different elapsed times.

If world restore, fingerprint proof or control adoption fails after mutation,
the service wrapper restores the backup world and backup journal. Diagnostics
distinguish the original failure from a failed backup-world or backup-journal
rollback.

Object references remain symbolic and context-scoped. A reconstructed object
must be the correct object in the new `SimulationContext`; its numeric
`KR_ObjectID` bit pattern is not required to differ from the old process-local
value because deterministic pool allocation may reuse the same number.

## Regression proof

The retail service smoke captures after 24 real Vehicle frames, continues
through the existing effects, Taxi, fire and embodiment suites, destroys the
Level and its complete service context, starts the same Level again, and then
applies the old `LCN1`.

Acceptance requires:

- fourteen owner and fourteen reference phases;
- event restore phases equal the captured `EVT1` count;
- exact source/recaptured admitted-world fingerprint;
- exact sealed journal and container fingerprints;
- exact restored Vehicle position;
- resumed journal recording with the captured action/focus counts;
- a new forward press, four moving frames, release and one final frame;
- non-zero post-restore travel, two new action records, no journal append
  failure, no Vehicle fallback and clean second shutdown.

`rr2nw_level_continuation_smoke` separately fixes canonical container decode,
corruption/truncation rejection, lifecycle derivation and journal resume. The
retail sweep is automated by
`tools/acceptance/Invoke-FreshLevelContinuationMatrix.ps1`.

The original accepted Windows LCN1 gate was 57/57 CTest in both Debug and
Release. RR2SLOT1 adds one hermetic test and extends the same destroyed-context
retail proof with a real atomic disk slot.

## Current limits and next gate

The fingerprint covers the admitted dynamic world: Commander, TankGroup,
People, Tank/Cannon, Vehicle, Player mission state, Bullet, Explosion, Spark,
Smoke, Corpse/DynSmoker, Clock, Taxi, Orphan, Howitzer, Artefact, Portal,
simulation
RNG and supported semantic events. `TXI1` and `ORP1` preserve repeated retail names by stable
occurrence order inside each equal-name group; uniqueness is not assumed.
ORP1 also preserves the exact private moving event that resumes a falling body
after reconstruction. AWV1 remains format version 1 with engine compatibility
5; engine-4 snapshots fail before mutation because they have no PRT1 Portal
owner section.
Level resources and derived renderer/audio caches are reloaded, not serialized.
Live owner families outside that admitted set require their own section before
they may cross a public save boundary.

MSH1 version 6 distinguishes an objective whose owner was destroyed from an
objective that has yet to bind. A saved S22 encounter can therefore keep two
completed kills while the remaining robots are still active. The reader
restores an expired reference with a reserved negative Arena slot. A pending
reference retains the ordinary null ID. This applies to kill, survival and
destination conditions on both the success and failure branches. Versions
1–5 used the same value for both states. Their ambiguous references retain
the previous pending behaviour. Physical slots additionally require the
executable that wrote the native solver state.

Mission Routes are reloaded resources but their object identity is mutable
mission state. MSH1 version 3 stores the symbolic identity, node-geometry
fingerprint and reward flag; version 4 adds the complete ProjectTable roster.
Version 5 appends the bounded `CPK1` command-34 checkpoint graph after that
roster without changing raw `PlayerData`. It preserves symbolic center/project
owners, authored point/script identity, the active ordinal and committed
execution counters. A staged but uncommitted trigger rejects capture. Fresh
restore re-preflights every checkpoint script and resolves both symbolic owners
before adopting the graph. `CPK1` payload version 2 additionally records every
stable command-33 watcher by symbolic center/actor identity, exact 3D sphere,
polling delta, timestamp and script, then rebuilds raw event ObjectIDs after
restore. Its v1 checkpoint-only payload stays readable. MSH1 versions 1..4
remain readable and migrate to an empty checkpoint/watcher set. Fresh restore
resolves mission Route identity against both the mod-aware
virtual relative path and authored Route header; version 1 remains readable
through semantic migration, while versions 1/2 default the reward flag off.
ART1 restores live Artefact identity, dependencies, optional carrier relation,
pose and private events. The three-process mission Route gate is documented
in [`ManualAcceptance.md`](ManualAcceptance.md).
People Routes have a broader lifetime: mission scripts may create them without
any resource file and then delete them during a result transaction. PEO1
version 8 therefore embeds the exact finite node sequence for each referenced
Route. Fresh restore retains an exact live owner or reconstructs a missing
Route in memory after bounded geometry/fingerprint validation. PEO1 versions
1..7 remain readable through the existing unique catalog/header migration.
This closes result rollback for runtime names such as `Route.m2g03.e.p0`
without changing MSH1's separate virtual-filename contract.
PRT1 restores only authored Level-local Portal occupancy after validating its
symbolic roster and immutable placement/capacity. A Portal callback never
tears down the Level directly; it stages a request consumed by the same
complete-frame transaction/rollback boundary used by other Level switches.

Atomic named slots, bounded metadata/optional preview, same- and cross-Level
reload orchestration, source rollback and non-destructive replacement are now implemented in
[`SaveSlots.md`](SaveSlots.md). The Windows executable now adds the native
eight-slot menu, per-user root, real framebuffer preview and safe frame-boundary
broker. The next gate is visible preview/title UX and a longer recorded
multi-Level manual pass. Fixed-tick replay, retail-save import, Linux/macOS and
multiplayer remain later work.
