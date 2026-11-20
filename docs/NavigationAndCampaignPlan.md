# Current development plan: new physics, navigation, then campaign

Updated 2026-11-20. The current architecture and implementation gates are in
[the physics/navigation design](design/physics-navigation/README.md). The user
explicitly replaced the earlier repair-first direction with a new physical
foundation. This is a design/documentation checkpoint, not an implemented fix.

## Product priorities

1. A new, coherent arcade physics foundation: correct grounded spawning,
   support, collision and continuous movement, preserving the game's feel.
   Simplicity means limited responsibilities and measured cost, not minimum
   line count. Jolt is the selected backend direction, subject to the P0
   integration gate; x64 is authorized if that gate establishes a real need.
2. Reliable autonomous movement for every supported unit type: soldiers,
   robots, ground vehicles and flying vehicles, with water movement handled
   wherever a supported unit requires it.
3. A playable retail campaign with capable enemies and engaging combat.
   Small gameplay extensions may follow demonstrated needs of that campaign.

CTI, purchasable armies, strategic conquest and a standalone skirmish mode
are long-term ideas. They are not prerequisites or current implementation
milestones. This sequence does not assign a new release version.

## Current gameplay assessment

The user's latest playtests report the following unresolved failures:

| ID | Observed failure | Required regression |
| --- | --- | --- |
| PHY-01 | Ground vehicles appear in the air, including a Roller with spinning wheels | Validate full-body grounded placement before publication; reject invalid spawn rather than publish it in the air |
| NAV-01 | Soldiers appear to teleport into the air or forward | Continuous movement and correct ground support; compare authoritative and rendered poses |
| NAV-02 | Robots climb onto or overlap one another | Correct dynamic collision, clearance and yielding for their actual bodies |
| NAV-03 | Rollers stall on small hills | Traverse physically reachable slopes, or select a valid alternative when the direct slope is impassable |
| NAV-04 | Guides drive into walls or hills and fail to finish the route normally | Reach the destination without assistance, sustained collision loops or coordinate relocation |
| COMBAT-01 | Enemies offer little resistance and shoot only at near-contact range | Diagnose perception, target selection, movement, aiming and firing as separate stages; validate useful engagement distances in the campaign |

These are user-reported gameplay observations, not newly reproduced traces or
identified root causes. Earlier green automated results do not close them.
The existing 0.1.0 archive remains a historical technical candidate; it is not
evidence that navigation or campaign gameplay is accepted.

## Stage 1: new physics and autonomous navigation

### Meaning of any start and any destination

The target is a general destination command, not a solution hardcoded to the
two known guide routes. For any valid start and destination connected by a
physically traversable path for that unit, the unit should find and follow
such a path. Support height, body clearance, movement domain and turning
constraints belong to that reachability decision.

When a destination is unreachable, the system must report a meaningful
failure. It must distinguish no valid path, temporary obstruction and a search
budget being exhausted. It must not report success at a different location,
teleport, ignore collisions or drive against a wall indefinitely. An optional
nearest reachable destination must be explicitly requested, not substituted.

Normal command acceptance uses a defined arrival tolerance appropriate to the
unit and goal. Scripted portals, spawning, authored jumps and loading a save
are separate explicit state transitions, not navigation recovery techniques.

### Unit capability profiles

Describe actual movement capability rather than inferring it from the model's
appearance or from the words wheels, tracks or walker:

- occupied collision shape, width, height and clearance;
- supported surfaces and movement domain: ground, water or air;
- reachable slope and step, support requirements and permitted drops;
- speed, acceleration, braking, turning limits and reverse capability;
- for flight, climb/descent and turning limits, obstacle clearance and whether
  hovering or a ground/air transition is actually supported.

Existing Vehicle, Tank and People movement implementations differ. Audit their
attributes and measure representative motion before assigning these profiles.
If wheels, tracks and walkers have equivalent physical limits in the maintained
engine, they may share a profile; if their limits differ, navigation must use
those differences. Do not invent suspension or traction advantages from art.

### Responsibilities

Use one destination/result contract with movement-specific implementations:

1. World queries identify traversable terrain, static geometry and dynamic
   bodies for a capability profile.
2. Path planning chooses a reachable route. Ground routes and volumetric flight
   need appropriate representations; one planar solver is not the requirement.
3. Local control follows the route, anticipates body clearance and moving
   obstacles, and issues physically achievable movement commands.
4. Collision and support resolution own accepted motion. Route correction
   must not bypass this boundary by assigning an unchecked position.
5. Progress monitoring detects stalls and oscillation and requests recovery or
   replanning; bounded failure remains preferable to false arrival.
6. Rendering derives a pose from confirmed movement. Visual smoothing must not
   hide authoritative jumps, interpenetration or invalid ground placement.

Authored mission waypoints remain required destinations where the script
depends on them; navigation can find the traversable path between them.
The replacement architecture selects a shared physical world and Recast/Detour
for ground route queries. Reproductions remain mandatory acceptance cases;
they are not a requirement to keep patching the previous movement kernels.
Backend feasibility, real profiles and geometry are validated in P0 before
full integration. Volumetric flight and vehicle turning are specified separately.

### Work order and acceptance

Capture PHY-01 and NAV-01 through NAV-04 in normal visible gameplay and retain
unit identity, Level, start/goal or route segment, initial state and commands.
Record simulation and rendered positions, time step, intended motion, accepted
motion, support height/normal, contact owners and progress along the route.
Check whether a passable hill also fails under direct control of the same
movement implementation; similar appearance alone does not establish equivalence.

Implement P0–P4 from [Delivery.md](design/physics-navigation/Delivery.md): backend
admission, world/spawn/state ownership, movement controllers, general navigation,
then whole-Level integration. Preserve scenario behavior through adapters while
retiring legacy movement for migrated bodies. Keep perception/fire-range
diagnostics available; campaign expansion follows navigation acceptance.

The regression matrix must cover:

- small and large ground units, flying units and every distinct supported
  movement profile, including water profiles where applicable;
- open ground, narrow passages, corners, slopes, crest transitions, obstacles
  requiring a detour away from the goal, and genuinely unreachable targets;
- stationary and moving units, opposing traffic and temporary blockage;
- route start, route middle and destination positions, plus reproducible
  sampled start/goal pairs beyond the authored guide routes;
- variable frame cadence, visibility changes and save/load during movement.

Before implementation, set explicit tolerances for body clearance, arrival,
contact penetration, support error, motion continuity and stall duration for
the tested profiles. Derive them from engine scale and measured capability.
Do not silently loosen them to obtain a pass. Finite test samples do not prove
every possible start/goal pair, so report exact coverage and remaining gaps.

Arrival alone is insufficient. Inspect the whole route for position jumps,
invalid vertical motion, persistent overlap, repeated wall contact and stalls.
Ordinary ground units must not use other units as traversable support unless
that interaction is explicitly part of their intended behavior. Re-run the
user's visible failure scenarios as well as deterministic regressions.

## Stage 2: campaign and combat

After navigation is accepted, establish credible perception and target memory,
weapon-appropriate engagement distance, pursuit, firing positions and combat
reactions. Preserve mission triggers and essential authored participants while
making opponents capable of carrying out their roles.

Validate the playable sequence from ordinary New Game through objectives,
combat, rewards, Portal/world transitions, death/restart and save/load. Compare
with the original to identify port regressions, while treating approved behavior
improvements as deliberate design changes rather than accidental differences.
Possible small extensions must improve this campaign loop; they do not reopen
the deferred CTI/skirmish scope.

## Existing evidence and starting points

- [DevelopmentCheckpoint.md](DevelopmentCheckpoint.md): historical build and
  package checkpoint, plus current continuation routing.
- [CompatibilityLedger.md](CompatibilityLedger.md#cq-295-a-guide-could-pass-the-old-route-gate-while-visibly-stuck): earlier mismatch between route-test success and visible guide failure.
- [BehaviorDecisions.md](BehaviorDecisions.md#bd-150-refactor-people-and-guide-ai-behind-preserved-may-behavior-kernels): historical staged cleanup; its preserve-old-movement restriction is superseded by the new design.
- [PeopleRouteMotion.cpp](../nw/ARENA/OBASE/People/PeopleRouteMotion.cpp): route progress and direct corridor-position correction; investigate rather than assume it causes the reported teleportation.
- [PeopleSupportSampling.cpp](../nw/ARENA/OBASE/People/PeopleSupportSampling.cpp): local support-probe construction, separate from global reachability.
- [Nearai.cpp](../nw/ARENA/OBASE/Tank/Nearai.cpp): the Tank local-direction path has a stub static-obstacle-distance query; this is not a diagnosis of the separate People guide path.
- [VS_ZAV.H](../nw/ARENA/OBASE/Vehicle/VS_ZAV.H): existing Vehicle movement attributes, including climb, friction and turning parameters.

Existing save migration and deterministic rollback checks remain required for
changes to persisted movement state. Current package and publication rules
still apply after gameplay acceptance; old archive hashes and manual rows
cannot validate changed binaries.
