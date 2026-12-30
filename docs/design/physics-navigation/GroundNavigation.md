# Ground navigation — IN PROGRESS

The experimental campaign runtime follows ground routes with physical characters
and vehicles. The 03N guides and two original 06N ground patrols have completed
their scripted routes. Campaign slots retain active routes. A 04D to 01D Portal
transition has run in the game. See [level continuation](../../LevelContinuation.md).

## Preparing navigation for the first visit

Run `python tools/physics/cook_campaign_navigation.py RETAIL LAB OUTPUT 02N --ticks 2500`
with `rr2nw_retail_unit_movement_admission.exe` as LAB, then pass the new
OUTPUT directory to `New-CampaignPlaytest.ps1 -Navigation`. Build the placement
overlay before creating any slots. Its file list is part of the slot identity.
The generated files stay with the local installation.

* The cook packs static tiles observed during the run into `ground-*.navpack`
  files. Extend `--ticks` to cover later legs. The game indexes the active
  level's packs, older loose `.nav` files and compatible local tiles on entry.
  All three sources use the same geometry, profile, coordinate, version and
  integrity checks. Moving geometry and carved traffic remain outside the
  persistent archive. Recast builds missing tiles.
* Each Detour mesh receives its own copy. The level holds up to 256 MiB of
  payload on x64 or 32 MiB on x86, capped at one sixteenth of available
  physical and virtual memory when reported. The index, active meshes and
  other game resources consume additional memory. Nonresident packed tiles
  use the original file range and checksum on the shared open stream.
* The game installs one tile from one queued job per tick. Preloading removes
  repeated reads and static builds while preserving the turn of each driver.
  The admission tests also exercise bounded batches. Enabling those in the
  shared queue changed the order of unrelated traffic on 02N and left two
  additional patrols blocked at tick 13300.
* For short climbing bends the offline driver runs an isolated vehicle from
  the first of five gates through the fifth. A successful reversing approach
  can produce a `.turn` keyed by geometry, chassis, cruise speed and the
  directed gates including offsets, layer and tolerances. Patrols with
  different starting indices can share it.
* On approach the driver keeps control. Near the reversing point it checks
  one signed leg per tick from the actual axle pose, then reconnects inside
  the original gate. The driver verifies support, clearance, traffic and
  speed before shifting. A rejected proposal leaves the ordinary approach
  intact. Only the original gate advances the patrol. Passing and new orders
  invalidate the approach. The BND1 slot extension preserves a partial fit
  or the current one-visit path through the gate.

### Preparing a walking patrol

To include a crossing in a fresh local navigation directory, run
`python tools/physics/cook_campaign_navigation.py RETAIL LAB OUTPUT 02N --walk-patrol KP.18 --ticks 2500`.
Repeat `--walk-patrol OWNER[@OCCURRENCE]` for other walkers on the same map.
With `--ticks 0` the isolated walks still run and contribute static tiles.
The population warmup is skipped. A separate run with the full population
is needed to evaluate changes to traffic.

The lab follows the original markers for one circuit and two repeats.
On the last static retry it samples terrain and fixed walking surfaces to
choose tiles around a possible crossing. The game uses the resulting
`patrol.walk` (WLK1) table only for that direction, geometry, body profile,
ground layer and compatible entrance. For example, the two directions of
the 02N KP.18 crossing have different approaches and different tile lists.
No steering, ground contact or permission to cross is stored.

When a proposed crossing uses fewer tiles than the original sparse
request, the cook keeps adjacent tiles from the original approaches up to
that request's tile count. It checks direct edge neighbours only, nearest
to the endpoints first. A wider crossing keeps its full set within the
sector limit. There are no empty turns to force a particular completion
tick. Check other patrols when changing coverage because releasing a job
can change the next driver selected from the shared queue.

The live driver still resolves both endpoints and needs a complete Detour
path. If the proposed area misses a connection or a moving surface
invalidates the path, the driver retries the ordinary sector on the same
attempt. A rejected proposal invalidates the offline cook. An active bake
in a slot retains the grid, ordered tile set and cursor. The shared queue
still grants one tile per turn, including for prepared crossings.

To inspect the physical contacts on the original 02N bridge, run the lab
with `RETAIL/Level.02N --solo-patrol=KP.18 --mod-dir PLACEMENT --record TRACK`
through `tools/physics/Invoke-GameCheck.ps1`. Use the placement overlay
containing the prepared crossings and a fresh track path. Run
`python tools/physics/check_walking_crossing.py TRACK` to verify all 30
marker visits, the two ramps and 17 deck sections in each direction.

## Braking distance on descents

[ChassisMotion](../../../src/physics/ChassisMotion.cpp) reuses the
[downhill component](#holding-speed-downhill-on-wheels) for the requested
gear. Call this fraction of gravity `s`. On a straight, uniform grade it
is the sine of the slope angle. For `s > 0` the available deceleration is

```
grip = g * sqrt(0.8 * (1 - s²))
available = max(0, min(ratedBrakeAcceleration, grip) - g * s)
```

Jolt combines the [locked tyre coefficient](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Vehicle/WheeledVehicleController.cpp#L48-L50)
(1 at unit slip) with the dry surface coefficient (0.8) by
[geometric mean](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Vehicle/VehicleConstraint.h#L238-L244).
The normal load falls on a
slope and gravity acts along it. At an 80% grade and 9.81 m/s², even strong
brakes can give only about 0.72 m/s². Without a shared descent, or before
fresh contacts after a pose reset, the estimate returns the rated value.

[GroundVehicleFollower](../../../src/navigation/GroundVehicleFollower.cpp)
caps approach deceleration at the smaller of the estimate and 1.5 m/s².
It limits speed with `v² ≤ v_exit² + 2 a d`, using horizontal room `d`
to leave some margin. Straight approaches, short corrections and arcs use
the intended gear. The forward clearance probe caps its own 3 m/s² estimate
and includes speed along the chassis when braking is limited. With no
reserve the driver commands a stop and reports a stall. The estimate assumes
steady dry contact. It does not predict a grade change or grip used by
cornering. Earlier lookahead for crests and traffic priority still uses
the nominal limits.

For a final stop on a descent the speed controller takes time to respond.
With a speed feedback gain of 4 s⁻¹, the driver reserves one response interval
`T = 0.25 s`. For horizontal room `d` and available approach deceleration `a`,
the speed limit follows from `v T + v² / (2 a) ≤ d`. The positive root is
`sqrt((a T)² + 2 a d) − a T`. Only a terminal point with zero exit speed
on a non-repeating path uses this allowance. The travel direction and
loaded contacts must agree on the descent.

Reversing near the destination brings the fixed axle into play. On a long
chassis, steering toward the centre of a close disc can swing the body out
of it. Within one wheelbase the driver keeps a straight line if that line
crosses the disc. Otherwise it can use an arc about the fixed axle when
the arc fits the steering range and needs less lock. This rule is shared
with reverse transit corners. Offset markers keep their own geometry.

On a chassis with trailing feet the motor still drives only the wheels.
Each contact gets brake torque `mass * ratedBrakeAcceleration * radius / count`.
A sole resists longitudinal sliding only while the brake is applied, using
the locked tyre coefficient. This shares the existing brake force budget
without adding drive axles. At rest on a grade the driver can hold a
[locked contact](PhysicsOwner.md#удержание-на-уклоне) in either direction
within the available brake and tyre impulses.

[Wheel admission](../../../src/movement_lab/WheeledPathFollowerAdmission.cpp)
restores a moving chassis and its driver, then compares the final physics
state after a stop in either gear. The [fleet descent trial](../../../src/movement_lab/RetailFleetMobility.cpp)
takes profiles from a retail level and runs them on a straight mesh at the
requested percent grade. The matching `--fleet-park` trial tests eight headings
in 45° steps, including broadside and mirrored diagonal stops. It records
peak displacement over one minute and from the halfway pose, plus the
maximum change of the chassis up vector since spawn. See
[runs and limits](Progress.md#опора-и-удержание-на-уклоне).

## Transmitting torque on large wheels

The direct drive in [ChassisMotion](../../../src/physics/ChassisMotion.cpp)
uses the front axle radius `r` as its reference. Each differential scales
wheel speed to that radius. With mass `m`, rated acceleration `a` and the
larger of the forward and reverse speed limits `v`, peak torque is `T = m a r` and
rated angular speed is `ω = v / r`. Available torque falls from full at
`ω` to zero at `1.25 ω`.

Jolt's engaged clutch transfers torque proportional to the angular speed
difference between the engine and the geared wheels. With the original
coupling `S` numerically equal to mass, the slip required to transfer peak
torque was `T/S`. Relative to rated speed this grew as `a r² / v`. On the
mill cart it consumed 83% of rated speed. The engine could enter its torque
falloff at a walk.

For wheels, require `S >= T / (0.25 ω)` at construction. This bounds the
slip needed for peak torque by the width of the existing falloff range.
It does not guarantee peak torque at rated road speed. Boost scales torque
and RPM together, so the bound stays the same. Tracks keep their own
coupling. This change leaves tyre friction, steering, brakes and placement
unchanged.

The [wheel test](../../../src/movement_lab/WheeledPathFollowerAdmission.cpp)
checks both gears on a 60% climb, including a checkpoint and a stop.
[`--cart-footing`](../../../src/movement_lab/RetailParkedGround.cpp) also runs
the decoded mill and wagon on a 65% ramp. The measured speed is displacement
along the slope over two seconds after four seconds of acceleration.

### Settling a wheeled vehicle and crossing a dip

The horizontal stop speed does not tell us whether the vehicle has
finished pitching or rolling. During braking a three-wheel support
polygon can briefly collapse to a diagonal. A later call to
`AtDestination()` would revoke arrival even with the centre well
inside the target circle.

At a terminal wheeled stop, [the driver](../../../src/navigation/GroundVehicleFollower.cpp)
uses the force arm `r` of every wheel in world space, including unloaded
wheels. Its vertical velocity is `v.y + ω.z r.x − ω.x r.z`. In the
[suspension model](../../../src/physics/ChassisMotion.cpp) each wheel
carries a nominal share `m` of the vehicle mass and has stiffness `k = m g / restCompression`.
The damping coefficient is `c = 2 sqrt(k m)`. The damper response time
`m/c` is therefore `0.5 sqrt(restCompression / g)`. The driver keeps braking
until the vertical travel at each current speed over this interval fits within the contact
skin. This is a settling criterion. It does not predict a future contact.
The current support polygon, road layer, distance and stop speed must
still pass. No timer or extra save state is required. The suspension
check applies to `Destination` and `PlannedDestination`. At a temporary
stop to reverse or make a turn, waiting for the suspension would move
the starting pose of the next manoeuvre.

For moving wheels, a single steep triangle in one tyre lane can be
shorter than the wheelbase. On a descent the driver may span one dip
per clearance check. The other loaded tyres must support the projected
centre without that wheel. Samples at most 25 cm apart must stay on the
same dry terrain body and return to the allowed slope within one
wheelbase. The elevation checks bound the loss of height from the
current contact and between samples using the grade limit and remaining
spring extension. At the exit the overall descent must fit the grade
without the extension allowance. This check does not grant a destination
or authorize a shortcut to a different road level.

A separate recovery check handles wheels already on an excessive slope.
A sample below a ledge can have a legal normal. Recovery also checks
the vertical reach from the loaded contact, so a floor far below cannot
be used as the exit.

[Wheel regressions](../../../src/movement_lab/WheeledPathFollowerAdmission.cpp)
cover both gears, two crest positions, dips on either side and a full-width
drop. On a retail map, `--runtime-point-order=<actor>` with `hold` on
the input line checks the live order status for 160 ticks after arrival
as well as drift, load and speed.

### Checking the working grade of a wheeled profile

For a road grade `g` (rise divided by horizontal distance), the component
of gravity along the road is `gravity * g / sqrt(1 + g²)`. On a dry plane
the locked tyre and road material give an effective friction coefficient
of `sqrt(1 * 0.8)`. At 80% grade this leaves about 0.72 m/s² for slowing
downhill. At 90% there is no such reserve. The calculation is a bound.
Axle load transfer, steering and the slope under each tyre still matter.

The [powered mill](../../../src/runtime/LegacyVehiclePlacement.cpp) has
four driven wheels. Its dry grade limit is `atan(0.80)` (38.66°).
The wagon has a separate profile with hoof contacts. It retains the
35° limit. There is no change to tyre friction, engine torque or the
allowed error at a marker. The planner, placement checks and driver all
read the profile. The slope is part of the
[body fingerprint](../../../src/physics/PhysicsFingerprint.cpp).

[Cart checks](../../../src/movement_lab/RetailParkedGround.cpp) retain
the 65% climb for both profiles. At 80% the mill gets seven seconds
to accelerate before the two-second speed sample. Both gears must hold
4 ± 0.25 m/s. Two seconds after applying the brake the body must be
within 1 m of the braking point and moving at most 0.05 m/s.
[Downhill and parking runs](../../../src/movement_lab/RetailFleetMobility.cpp)
separately test a 24 m descent in both gears and a one-minute hold
in eight orientations. Check the number of tested profiles at each grade.
An excluded profile has no result at that grade.

## Holding speed downhill on wheels

A speed controller that compensates only for climbs starts braking on a
descent once the vehicle exceeds the requested speed. A constant grade
then leaves a persistent speed error. For a slope of 0.6, the component
of gravity along the road is about 5.05 m/s². A proportional gain of
4 s⁻¹ would need about 1.26 m/s of overspeed to counter it in an ideal
rolling model.

[ChassisMotion](../../../src/physics/ChassisMotion.cpp) estimates that
acceleration from the previous suspension solve. Let `d` be the chassis
forward axis signed for the requested gear and `n` the outward unit
normal at a loaded tyre. Removing the road's normal reaction leaves a
fraction `dot(d,n) * n.y - d.y` of gravity along the drive axis. Use the
smallest positive descent shared by the chassis and every loaded tyre.
A level or opposing contact cancels compensation. An unloaded vehicle
gets none. A horizontal normal component alone can be cast noise when
the vertical component rounds to one.

The correction grows from zero to full strength as speed in the chosen
gear rises to the setpoint. This leaves the brakes free at launch.
A stop or direction reversal still uses the original braking logic.
Jolt applies drive and brake torque within the existing force limits.
This calculation changes neither placement nor the slope allowed for
pathfinding.

[wheel-path-admission](../../../src/movement_lab/WheeledPathFollowerAdmission.cpp)
starts from rest in both orientations on a 60% grade. It checks speed
along the slope on each of 80 ticks after acceleration, restores the
moving state, replays the same interval and then commands a stop.
The separate [tyre edge test](../../../src/movement_lab/GroundFitAdmission.cpp)
exercises a bevel with and without the adjoining slab.

## Taking a straight approach to a planned stop

A mesh path may lead away from a clear approach. Steering a long tractor
through both corners can take it past the destination. When starting a
non-repeating order, `GroundVehicleFollower` checks once whether a wheeled
or tracked chassis can keep its heading. Only unpinned `Transit` points
before a `PlannedDestination` are eligible. A script marker, a required
surface, a turn, a manoeuvre or a step in that prefix keeps the whole route.
Articulated walkers use their own foot placement rules.

The driver evaluates the stop at the current orientation, including its
marker offset. For a stop within 0.25 m of the chassis plane, the centre
must lie at most 32 m ahead. The ordinary straight approach requires
the lateral offset to fit both the requested radius and the 0.25 m margin.
A stationary tracked vehicle next to a wall can also check the [near edge of
the circle](#a-short-lane-outside-the-eroded-mesh). A moving patrol must
also be travelling forward. Projecting
its velocity to the finish must miss the centreline by at most 0.25 m.
The available distance to the inner half of the arrival circle must cover
one reaction tick and braking at the normal approach deceleration. A yaw
rate moving the outer hull faster than 0.15 m/s prevents the shortcut.

The ordinary traffic sweep checks both headings with a 0.25 m margin.
The road probe follows the loaded contact lanes, checking grade, support
and the destination layer. If either check fails the planned corners stay
in effect. A successful check advances the existing route cursor. It
changes neither the stored points nor the body pose. Regular steering,
traffic checks, braking and arrival tests still run on every update.
Saves retain that cursor without recomputing a choice on load.

### Checking a change of grade from rest

A destination above or below the initial chassis plane by more than
0.25 m takes a separate path through `GradedApproach.cpp`. It is only
considered when both translation speed and angular speed times the turn
radius are at most 0.15 m/s. Check alignment in the horizontal plane.
The centre must lie ahead, outside the arrival circle, within 32 m and
within the smaller of 0.25 m and the requested radius of the heading.

Use the current load-bearing contacts as the starting footprint. Take
a sample at intervals of at most 1 m along each contact lane. Reject a
missing, submerged or excessively steep surface. Limit the change of
floor height at each step by the allowed grade and contact skin. Find
the lowest plane at the chassis centre that covers the **changes** in
contact heights. Testing non-collinear triples is bounded by the number
of loaded wheels. Adding this plane to the starting attitude preserves
the initial suspension offset. No second physics simulation runs.

For each segment, sweep the chassis in the midpoint orientation. Add
space for rotation, displacement off that tangent and 0.25 m of tracking
error. Keep the planned turns if the sweep reports an obstacle, the
predicted tilt exceeds the profile, or the stop fails its layer, height
or marker-offset checks. This is a sampled preview. It cannot establish
continuous contact between samples or predict moving traffic. The live
controller and suspension still govern every tick.

Straight and graded approaches share the endpoint layer check in
`ArrivalLayer`. When the footprint spans adjoining slabs, require at
least one projected bearing on the requested layer and that layer
under the centre within the sampled height band. The road below a
bridge and the slab under only one side cannot select the destination.
[SplitDeckStop](../../../src/movement_lab/GroundNavigationAdmission.cpp)
checks both wheels and tracks over a longitudinal joint on level ground
and on an 8 m ramp with a 1 m rise or fall. Each case also rejects
the adjacent slab and a destination 5 m above the road.

## Approaching a marker on tracks

A vehicle approaching a terrain marker can be on course to enter the
arrival circle while the bearing to its centre already calls for a pivot.
The follower projects the displacement onto the horizontal forward and
side axes. If the target is ahead and the absolute lateral offset is less
than the radius, the belts keep rolling. A lateral miss still requires
the usual heading check. The driver recomputes this decision each tick
because pitch and yaw move the centre target of a model-origin marker.

At a centre destination without a marker, a tall hull can rebound out of
the circle under braking. This affects both belts and articulated feet
that allow the torso to pitch. During the final approach the driver checks
the remaining distance along the body axis. If the hull is still closing
outside the inner half radius at a horizontal speed above 0.15 m/s, the
driver reduces demand towards that half radius. The command cannot
exceed the measured closing speed. A stopped vehicle stays stopped.
Upright walkers retain their separate check for residual foot motion.
The final support and speed checks still apply.

`WalkerStop` in `GroundNavigationAdmission.cpp` drives a synthetic
five-tonne walker 24 m on grades of −10%, 0% and +10%. It checks
`AtDestination()` on every tick for four seconds after arrival. Testing
only the tick that reports arrival misses the rebound.

Two different support checks handle uneven approaches.

* **Hollow in the terrain.** A wide vehicle can span the hollow with its
  centre well above the sampled ground. The fallback is limited to the
  authored terrain height and the normal ride offset of every axle.
  The loaded polygon must carry the centre of mass. Every loaded roller
  needs upward terrain contact. The mean vertical component of those
  normals and the vehicle's own up vector must both meet the slope limit.
  Equal spring stiffness allows the driver to compare the mean loaded
  suspension length with its neutral value using the marker's vertical
  tolerance. `TrackInHollow` checks a 45° bank and a raised target.
* **Deck joint.** A driver straddling two surfaces can continue straight
  inside the circle until the centre crosses to the required one. Where
  no roller has reached it yet, the required surface must be present at
  the marker within the loaded height range, with a 2 cm tolerance.
  Once rollers on the target deck carry weight, their lever arms indicate
  which way to advance. The bias is half of the remaining longitudinal
  half-chord of the circle. `TrackedDeckJoint` tests both a reachable
  joint and an offset that prevents the centre from crossing.

## Point orders near a wall

A ground vehicle can stop inside the ordered circle even when the mesh
has no polygon near its centre. For a fixed point order the runtime
first tries the usual 2 m projection. Before pathfinding, only
`NoPolygon` with a larger order radius triggers a wider projection. `ArrivalArea` uses the
vehicle's transit rules with the radius capped at one tile and the
existing limit of 256 polygon references. It intersects the support
band with the order's height tolerance and keeps the terrain or deck
restriction. A capacity failure propagates to the route planner.

The nearest qualifying projection becomes a transit corner. The original
order stays last and retains its arrival checks, including physical
support. A successful query alone cannot complete an order. If the
nearest polygon cannot be reached, the [divided order search](#reaching-the-accessible-side-of-an-order)
can select a different polygon. When the normal endpoint search returns
`NoPolygon` at departure or arrival, an initial fixed point order can
still check the physical lane below. Patrols, fitted parking approaches,
following a moving unit and pedestrian placement keep their own rules.

To repeat the 03N comparison, run `tools/physics/check_point_orders.py`
with the retail directory, placement pack, movement lab and a fresh log
directory. Select `--case 03N-jeep-wall --case 03N-jeep-wall-approach
--case 03N-jeep-wall-moving --case 03N-jeep-pocket`. The three wall
orders use the same actor and centre. They check rejection at 0.10 m,
a four-second hold at 8 m and a moving save with fresh-process reload
at 10 m. The pocket checks a valid placement without an accessible path.

### A short lane outside the eroded mesh

Erosion shrinks a road by the half-width of the chassis, rounded up to
a whole number of cells. A body resting across adjacent slabs can be
more than a projection radius away from a polygon. A wall can also put
the centre of an order out of reach while leaving room to park just
inside the requested circle.

For an initial fixed vehicle order with a missing polygon, the client can
ask `GroundVehicleFollower::CanApproachOffMesh` about one short straight
lane. The fleet test calls the same query, logs both original endpoint
reasons and marks a successful proposal with `physical_lane=1`. Neither
caller widens the arrival circle. A failed proposal leaves normal recovery
and reporting intact. A live obstruction, a fitted approach, following a
moving leader or a retry does not use this fallback. It cannot resolve
missing ground, an ambiguous layer or an exhausted search budget.

The probe reads the current body and its loaded wheels without submitting
motor commands. It requires a wheeled or tracked vehicle at rest, an
identified road layer and the same short-lane checks as a planned stop.
Where wheels straddle a joint, at least one projected contact and the
support under the mass centre must belong to the requested road. The
remaining lanes still need continuous sampled support at compatible heights.
The ordinary arrival test checks actual contacts when the vehicle stops.

On a crossfall the stop height describes the centre of the hull. When
an individual loaded roller of a tracked chassis with three or more axles
would miss the height band, a body-centre stop has one more check. Every
loaded lane must reach the end on the same layer. Its height change and
horizontal offset give one sample for the same supporting plane used on
changing grades. The contact polygon must contain the projected mass
centre. The fitted rise at that centre must meet the original height
tolerance, and the predicted slope must be driveable. A marker or a
mixed-layer stop still requires the per-contact check.

A stopped belt drive facing a static wall can try the near edge of the
circle. The displacement from the heading correction at the outer hull
must fit the normal 0.35 m braking reserve. The approach retains the
0.25 m margin until 0.25 m before the circle. The last sweep checks
the original, intermediate and final headings to 0.05 m inside the circle
with a 0.05 m clearance. The normal driver still checks traffic, support,
stopping distance and motor response every tick. For direct and planned
body-centre stops the close braking allowance applies only if the swept
translation can enter the circle. A vehicle ahead retains the normal
braking reserve.

[Ground navigation admission](../../../src/movement_lab/GroundNavigationAdmission.cpp)
checks a stationary start, moving starts, a post, a gap, another
vehicle, adjacent decks and both signs of a crossfall. The crossfall
case rejects an order 22 cm too high and verifies the real stop again
after another 80 physics ticks.

## Reaching the accessible side of an order

A vehicle can have a valid destination polygon on the far side of a
barrier. The original search could then return a partial path even with
a suitable stop on the near side. The fixed ground order supplies its
surface, height band and radius to each query slice. The search retains
no pointer to the live world across calls.

If A* exhausts its frontier without reaching the destination polygon,
`QueryEndpoint` restricts the area projection to polygons in Detour's
closed list. It uses a separate query for projection within the remaining
allocation budget. A qualifying polygon supplies a parent chain to
`finalizeSlicedFindPathPartial`. The corridor must end on that exact
polygon and the funnel must succeed. This reuses the original search.
A missing candidate preserves the partial result. Node, work, buffer
and allocation failures still reject the search.

For a vehicle, the nearest valid projection defines the approach.
The last steering corner keeps at least the ordinary 0.35 m tolerance.
Additional clearance comes from the order radius minus the offset of
that corner from the centre. A vehicle can brake inside the circle without
having to touch a guide point on the edge of the road. The original
order still checks its own radius, height and contacts. During a traffic
replan the local mesh can lose an earlier detour. On the final attempt
a partial route at an unloaded edge can widen the rectangle once within
the existing tile limit. The new search retains the traffic obstacles.

`DividedGroundOrder` separates two mapped roads with a continuous
barrier. For pedestrians, wheels, tracks and drums the approach must
have the same expansion count as the original partial search.
Slices of one and 256 expansions must agree. A small radius, another
surface or another height must leave the route partial. Exhausting the
node pool or work limit must still report the corresponding error.

### Walking to a point beside a wall

A fixed pedestrian order has two positions when a wall clips its circle.
The script owns the centre and the arrival radius. The pedestrian heads
towards a stance that fits its capsule on the chosen terrain or deck. An occupied
centre or a missing polygon can trigger an `ArrivalArea` query. It checks
each projected stance with `CheckPlacement` in the requested height band.
When the initial stance is unreachable, the [same search](#reaching-the-accessible-side-of-an-order)
can return a stance on a polygon already visited by A*.
The final steering position can change without moving the script marker.
Only a stopped, grounded actor in the original circle on the requested
layer can finish the order.

In [GroundCharacterFollower](../../../src/navigation/GroundCharacterFollower.cpp)
a zero radius keeps the exact target check. A positive radius requires
either terrain or an explicit surface. The [fleet run](../../../src/movement_lab/RetailFleetMobility.cpp)
passes the same 1 m radius it uses to score the stop. It checks the support
again after 80 braking ticks. Spawning a character still requires a valid
stance at the spawn position.

## Steering through a marker beside a post

Driving straight at the centre of an authored marker can put a vehicle
into the side of an arch. A detour can also leave the chassis broadside
to the opening. The driver needs room to enter the marker and leave
towards the next point.

On departure, a non-amphibious tracked chassis without articulated pads
checks a through marker with a required support surface. The next point must also be
a marker. The probe extends twice the horizontal turning clearance on
each side. Both legs must be that long, and the complete cast must fit
the physics owner's 100 m limit. Traffic and terrain hits do not trigger
the search.

If a structure obstructs the nominal lane, `ThroughLane` tests both sides
at 1/2, 3/4, 7/8 and 15/16 of the original radius, in that order. Each
trial offsets the steering target perpendicular to the incoming leg.
It accounts for the model origin moving around the centre of mass as
the chassis turns. The hull must clear the approach, rotation and departure
with a 2 cm margin in the horizontal probe. A [placement query](PhysicsOwner.md#дорога-и-балка-в-одной-модели)
must fit the chassis on the required surface within the marker's height
tolerance. If no trial passes, normal steering and recovery remain in charge.

The cursor keeps the first valid fraction until the marker changes.
It affects steering only. Braking, collision and loaded support checks
still run during the drive. Arrival uses the original model origin,
radius, height and surface. The archive stores the fraction in the signed
steering slot, which was zero for tracks and still carries shunt steering
for wheeled vehicles. Older tracked saves therefore resume with zero bias.

`TrackThroughMarker` checks each side of two clear openings, a blocked
marker from both sides and a replay mid-approach. Each successful run
must pass inside the authored disc and reach a separate destination
beyond it. The replay must reproduce the final physical state.

## Passing on tracks

A tracked driver can be blocked on the side while trying to pivot. In
that case the forward sweeps need not see each other. The runtime checks
whether the specific neighbour actually obstructs the pivot. A neighbour
already trying a detour must be below 0.15 m/s in the horizontal plane
before this one-sided observation can trigger a passing manoeuvre.

A straight retreat takes priority. For a conventional tracked vehicle
that still obstructs the other lane, the planner probes both sides at
offsets of 0.32, 0.16, 0.12 and 0.08 radians. A planar test rejects
directions that cannot clear the opposing course. The remaining candidates
require a supported placement and clear hull sweep at each half metre.
Both the last step and the proposed stop must clear the other lane.
The driver steers to the selected position with the usual forward and
reverse controls. The speed cap is 3 m/s when yielding to the detected
bumper and 2 m/s for a side obstruction. `TrackShoulder` tests mirrored
meetings and checks the physical footprint after braking.

## Yielding to a stopped vehicle

A walker can meet a vehicle which is already waiting for that same walker.
On the walker's first stall, `LegacyPeopleMovement::Retry` records the live
body handle of the unit in its way. After retiring the stalled path it
checks the other driver's current order. The driver must have previously
stalled against this walker, including its handle generation. A driver
waiting for passage qualifies. A driver that has just started a detour
qualifies only if its follower still reports this walker as the obstacle
and its horizontal speed is below 0.15 m/s. The earlier stall alone is
not evidence that the detour failed. A finished order, another walker
or a driver already giving way cannot start this manoeuvre.

The walker offers a passing place using the existing checks for shoulder
support and clearance along the driver's lane. A successful offer starts
the usual step and wait sequence. Without a usable shoulder the walker
keeps its normal detour budget. A route preparation failure alone cannot
trigger the early offer. No new state survives the tick beyond the normal
passing order and the two units' existing traffic records.

The Win32 G0 check exercises this case. In the 1.21.0 quarry build the
walker tried three detours while the driver waited at marker 32. With
the earlier offer it yielded on the first stall, then resumed its own
route. The driver still had to resolve its own approach to the meeting.
See [the campaign check](CampaignOpenings.md#шагатель-уступает-остановившейся-машине).

## Giving a player room to pass

A player can hold a drive or strafe control while another chassis blocks the
motion. Measured velocity can then be zero for both bodies. A waiting allied
walker or pedestrian reads the mounted player's commanded translation and
sweeps the driver's hull along one second of that command. The first blocking
unit can give way. A stopped player issues no such request.

The yielding unit projects both footprints across the direction of travel.
It checks support and clearance along a path to the shoulder, including the
player's actual width during a sideways step. The walker keeps its heading
and uses the ordinary vehicle follower. On reaching the shoulder it resumes
its original order. The player keeps control throughout the manoeuvre.

In the 04D G0 escort, the allied walker gave way and the pusher passed the
previously blocked fifteenth marker. Win32 build `62c0d53c` reached the
mission's success screen at escort tick 12000. A later snapshot from the
earlier, unsuccessful build explains the timing. Once the pusher had joined
the queue, the middle walker's greatest hull clearance in 360 sampled
directions was 0.749 m. Before the pusher arrived, the same walker could
step 3.92 m in 104 ticks with continuous support and zero unit contacts.

To check this state through the Win32 save system, run the 04D client with
`--new-movement --actek-escort-smoke --save-slot 1` and a dedicated save
directory. The client saves when a physical ally is giving way. Start a fresh
client on 04D with the same package and directory, replacing `--save-slot 1`
with `--load-slot 1`. Both clients must use the same executable. Compare the
unit and driver in the `G0 saving yield` and `G0 restored yield` rows of
`actek-escort.log`. Both runs must show `Mission Complete`, leave the pusher
alive, and record a clean shutdown. The fresh client must also report one
completed load and matching expected and restored world fingerprints.

On Win32 build `54b365d1`, walker 134 yielded to the player's walker 132 at
physics tick 3722. The save command completed a frame. A fresh process loaded
tick 3723 with the same two participants and active order. Both runs
reached the success screen with the pusher at full health. The uninterrupted
run took 12400 escort ticks and the loaded run took 10600 more ticks. The
saved and restored world fingerprints both read `16832812398213266463`.
The physics-and-controls p95/p99 times were 9.84/14.90 ms and 9.92/15.56 ms,
above the 6.25/12.5 ms targets.

## Short walks around a stationary body

A traffic rectangle can cover a sheltered spot beside a parked wing or
between landing skids. On a pedestrian's first retry after physical contact,
`FindWalkingBypass` checks the live collision shapes before requesting a
new mesh. The blocker must still exist and move below 0.15 m/s and 0.05 rad/s.
The walker must stand on the target terrain or the specified deck. The
original steering point must fit, and a direct walk must be obstructed.

The search tries left and right at successive capsule diameters, capped
at 2 m per increment. It stops at six increments per side and skips goals
farther away than twice that reach. At most twelve candidates go through
`FitWalkingLeg`. Both legs must fit on the selected layer, with capsule
sweeps, dry support, step checks and a final height within tolerance. The
first valid turn becomes a transit point for the current visit. A moving
blocker, a failed local search or another stall leaves the regular mesh
planner in charge. Real movement still uses the character controller.

The transit point has no script node. The existing route archive stores
the point and the current target index. Only arrival at the original
marker advances the script. `WalkingAroundParkedBody` exercises opposite
turns on terrain and a deck, an impulse applied to the blocker, an occupied
goal, a height mismatch, flooding, a missing shoulder and a narrow gap.
`RR2NW_ROUTE_TRACE` emits `Movement walking bypass` on selection and
`Movement walking patrol` on actual arrival.

## Walking up to a missing patrol marker

A pedestrian projects upcoming patrol markers onto walkable surfaces. If a
later projection fails, the pedestrian can still walk the supported part of
the order. After reaching its last marker the controller retries the next
authored leg from the new position. The script advances only when the
character reaches a marker on foot with ground support.

An object patrol can straddle two terrain triangles. If the centre ray
misses walkable ground, `SelectWalkingPatrolFloor` checks which surface the
ray actually hit. Only bare terrain qualifies for the fallback. The existing
capsule placement search must find a stance inside the original disc on
that terrain, with the same grade, water and collision checks. The steep
face supplies no support. Steering can aim at the nearby stance, while
arrival still uses the authored horizontal position, radius, vertical
tolerance and live foot contact. This rule does not change point orders.

`WalkingMarkerOnBank` checks both orientations of a 45° bank with a 40°
walking limit. Moving the marker farther up the bank, narrowing its radius
or flooding the adjacent stance must prevent the fit. To check a live
patrol set `RR2NW_ROUTE_TRACE` to its route name. The `Movement walking
patrol` records include the actual position, contact height, supporting
surface and distance to the original marker at each arrival.

On retail 04D the script assigns `Route/man29.rt` to `Route.man28`. The
27-point route crosses a plateau. At index 5 the authored height is 138.61 m,
the original terrain height is 114.40 m, and no original static object face
crosses that column. The collision mesh gives 114.3999 m with an upward normal
component of 0.5946, a slope of about 53.5 degrees. The pedestrian limit is
40 degrees. None of the 32 samples on each of the 0.10, 0.25, 0.35 and 1 m
rings found a walkable floor. The other 26 markers have terrain between
136.13 and 137.65 m.

On the populated map, `Patrol.Peop.28` previously stayed at marker 0 for
10000 ticks. In build `611d7d6e` the same order reached markers 1 through
4, then waited for support at 5. All 117 other actor rows matched the
previous audit, including progress, stationary time and blocker identity.
The map, authored order and character slope limit are identical in both runs.

The same change is visible in a Win32 campaign slot made while the player
escorts the pusher. At physics tick 3723 the previous build's People record
still placed the pedestrian at (1645.780, 136.274, −2296.390), targeting
marker 1. The new record places it at (1529.773, 136.274, −2324.869) beside
marker 4, targeting 5 with the original health of 0.010.

The fresh Win32 process restored the saved world fingerprint
`8511632912045439146`. Both runs ended with the G0 completion message and
full escort health. Physics and controls took 9.71/14.88 ms at p95/p99 on
the uninterrupted run and 9.97/15.54 ms after loading.

To repeat the population comparison, run
`rr2nw_retail_unit_movement_admission <level> --runtime-route-audit=10000 --mod-dir <pack>`
on 04D with placement pack 1.12.0. At 1600 ticks the full rows also matched
on 03N (77 actors) and 06N (96 actors). A separate 04D process saved physics
at tick 1780, before arrival at marker 4. A fresh process reproduced the
following 100 ticks through the stop, including all 109 routes and 131 bodies
present at the end. The source geometry can be inspected with
`rr2nw_scene_geometry_admission <level> --source-columns`. For marker 5
pass `1503.2 -2405.6 0 200` on stdin (X, Z, minimum Y, maximum Y).

## Reaching both issued jeeps on 03N

The S25 boarding check walks from the original player start to each issued
jeep in a separate attempt from the same checkpoint. For the jeep on the
upper platform, the first 165-tile rectangle cut off the approach from the
street. A partial path that reaches an unloaded edge triggers one wider
search even when the initial rectangle fits the tile budget. It keeps the
fine grid if it fits. Otherwise a 0.25 m grid is available to pedestrians
whose diameter still spans at least four cells. On 03N the wider search
used 120 tiles. Destinations and arrival checks come from the same live
vehicles in both searches.

In `ea0381fb` the player reached the upper platform with 44 m left when
the boarding check ended at tick 2400. The check now allows travel time
from the length of the planned path and the pedestrian's speed, as in the
recruitment walk. With `eda70862`, both boarding attempts passed in the
Win32 client with new movement and placement pack 1.12.0. The shorter of
the two forward drives covered 10.216 m in 80 ticks. Both checkpoint
restores reproduced the captured bytes. Run `--mission-smoke --mission-center
Marauders.Recruit.0` on Level.03N and inspect `mission_smoke_vehicle_target`
and `mission_smoke_vehicle_drive`.

## Driving from the street to the S25 arena approach

The original S25 map overlay marks the road from the town to the elevated
arena. The jeep can stand on the approach at (2888.8, 75, −2683.2).
Build `540d699c` stopped 123.63 m short with `UnknownCoverage`. Its
first two searches loaded the same 15 tiles. On a chassis point order,
retries now expand the search margin in whole tiles. The covered area
can grow at a coarser resolution when the finer grid exceeds its existing
tile budget and the hull is wide enough. On 03N the second search used
54 tiles, covering the road around the block.

The guide's spawn also schedules a patrol departure 35 seconds later.
On `aa2adb83` that event cancelled the jeep's newer order on tick 1400.
The private departure callback now respects an existing individual order.
A script that explicitly starts a new patrol still replaces that order.
The acceptance check sends one script event and reads the order state
without sending further commands.

To reproduce in the Win32 client, use the standard placement pack 1.12.0
on Level.03N with `--new-movement --skip-level-briefing
--walk-to-centre-smoke Marauders.Recruit.0 --check-unit-order
"m.unit.ms25.jp00 2888.8 75 -2683.2 1"`. On `e8f40430` the player
walked from the retail start to the recruiter in 1616 ticks. The jeep
then reached the approach in 3684 ticks, held for another 40 and ended
0.861 m from the target with a 1 m tolerance. The client shut down cleanly.
In the separate populated retail simulation the same order took 3696 ticks
and ended 0.823 m from the target. Orders into a wall and into an isolated
pocket still returned `NoPathInRepresentation`. On this build all 20 cases
in `tools/physics/check_point_orders.py` passed, including the long walk
across the port on 04D, along with five reloads in fresh processes.
With the original mission and no injected point order, the client's guide
waited for its 35 s departure and then drove 1.076 m by tick 1419.
The player boarded and drove each issued jeep for 80 ticks. The shorter
drive covered 10.216 m, and both restores reproduced the checkpoint bytes.
The last map symbol lies farther on at (2902.4, 75, −2679.2). None of
32 sampled headings admitted the full stationary jeep at that exact point.
The three enemy jeeps named by the S25 victory script remain a separate
campaign encounter.

## Pedestrian point orders in traffic

A pedestrian who stops making progress checks the contacts from its last
physics step. A contact can identify a rigid vehicle or another walking
character. Its normal must oppose the intended horizontal movement, and
the body index and generation must still match the live unit. The
pedestrian passes the strongest opposing contact to the existing detour
planner, which uses the obstacle's current footprint.

On populated 03N, the infantryman `i.unit.ms25.mn00` received an order to
descend from the upper platform to (2783, 61.25, −2670), radius 0.85 m. On
`eda70862` two runs stopped at (2926.12, 76.05, −2657.90), beside the
parked jeep, with 143.63 m left. With contact identification, the native
simulation identified unit 96 there, planned a five-corner detour and
arrived on foot after 2935 ticks with 0.746 m of horizontal error. To repeat,
use `--runtime-point-order=s25:i.unit.ms25.mn00` on Level.03N with the
standard placement pack and pass `2783 61.25 -2670 0.85` on stdin.

The Win32 client also exercised the order through the mission script.
Build a separate pack with `tools/physics/build_campaign_placement_pack.py
<retail-root> <fixture-dir> --pedestrian-traffic`. Set
`RR2NW_ROUTE_TRACE=i.unit.ms25.mn00` and run the 03N boarding check above
with `--mod-dir <fixture-dir>`. In build `540d699c` the actor arrived on
surface 6564 at (2783.833, 62.300, −2669.941), 0.835 m horizontally from
the commanded point. Both boarding attempts reproduced the arrival.
No blocking contact was recorded on these two walks. The native simulation
above exercises contact recovery on the same map.

## Walking around a distant ridge

The pedestrian planner first searches a strip between the two endpoints. When the
strip exceeds its tile budget it reduces the lateral padding. If the connected
polygons reach an unloaded boundary, an outdoor route can guide the next bake.
Player approaches and individual pedestrian orders share this fallback.

`FindTerrainRoute` runs A* across the two triangles in each source height-map
cell. Neighbours share an edge. A face must meet the character's slope limit and
the raster's step limit across two cells on each horizontal axis. For a swimmer,
submerged samples can contribute a path along the water surface. The guide selects
tiles for Recast. Detour must still connect the actual departure and destination
using scene geometry, body clearance and the selected support layers. This also
allows a bridge or doorway to differ from the terrain underneath it.

For these long legs the bake may use 256 or 512 cells per tile, preserving the
chosen cell size, tile count cap and native allocation limits. A cold bake of
large tiles can take seconds. NPC point orders advance the bake one tile at a
time. The synchronous approach probe can load previously cooked tiles.

A pedestrian's last terrain-guided retry starts with 128-cell tiles. A smaller
tile can fit a dense piece of port geometry under Detour's polygon limit at the
same voxel resolution. If that search touches an unloaded tile, an individual
order may use the connected portion when its endpoint is more than one tile
plus one metre closer to the ordered destination. This margin exceeds the
walking waypoint tolerance. The actor follows the resulting corners using
ordinary foot contacts. On reaching the last corner, it searches again from
its physical position. Only the original destination can complete the order.
A save in transit retains both the corners and that destination.

The `04D-port-hill` case in `tools/physics/check_point_orders.py` orders
`Patrol.Peop.37` from its retail spawn to (3793.35, 73.75, −3708.01),
792 m away horizontally and 31 m above the quay. The previous build stopped
at the start when a 32 m tile needed 4,482 polygons against a limit of 4,096.
The smaller tiles and intermediate legs let the pedestrian reach the requested
one-metre radius in 18,180 physics ticks, with 0.864 m horizontal error.
The optional `record-moving` word after the radius captures a continuation
after the actor has moved two metres. Replay it with `--movement-archive-read`.

On this order the test saved at tick 710. A fresh process restored the moving
pedestrian and reproduced the next 100 simulation ticks (96 routes, 120 bodies
at tick 810). The packaged Win32 client at `16fc35f6` also accepted
`--start-level Level.04D --skip-level-briefing --check-unit-order
"Patrol.Peop.37 3793.35 73.75 -3708.01 1"` with new movement and
`campaign-placement 1.13.0`. It entered the goal radius on order tick 21,865
and remained inside it 40 ticks later, 0.567 m from the destination. Its
walking controller twice rejected the approach near (4216, 46, −3356) and
returned to nearly the same intermediate position before finding a way past.

At that bend the two ground triangles both slope 38.3° and the pedestrian
can walk on either face (limit 40°). Its capsule can still touch the uphill
face while its centre has crossed the shared edge. Extrapolating the contact
plane then overestimates the drop ahead. The walking controller measures
the floor under the centre on the current support layer before checking its
braking distance. The height band is limited by the horizontal offset of
the contact and the allowed grade. Where the centre overhangs a lip, the
existing contact plane provides the reference. In nine isolated retail
walks across this bend, changing the starting position by at most 0.35 m
previously made four of them stop. All nine now reach the far side.

A walking character can step across the bevel of a slab even if the bevel
itself is steeper than the walking limit. When the braking check meets a steep
face, it samples the landing across the bevel within one capsule radius,
on the side toward which the character is travelling. This measures the
width of the bevel even when the route crosses a joint diagonally.
If that sample hits another steep face, the horizontal normals must be
closer to perpendicular than parallel. The controller tries one diagonal
sample toward travel at the same radius. A parallel ridge fails this check.
The landing must be walkable and within the step-up and step-down limits.
Both a transverse seam and a recessed joint need a walkable bottom within
reach of both sides. Non-swimmers need dry footing there.

At a shallow angle, the side probe may see the lower floor several samples
before the forward probe leaves the bevel. During descent the braking check
keeps the upper reference height until the forward probe finds walkable
ground. Only this local test uses the reference. The live capsule still
moves under contact control. Patrols and point orders use the same check.
[Retail paving cross-sections](CampaignOpenings.md#пешеходы-на-стыках-мостовой-02n)
and [oblique descent](CampaignOpenings.md#косой-спуск-и-стык-четырёх-плит).

### Stepping off a narrow static edge

A capsule can balance on the side of its lower hemisphere while the
vertical ray under its centre passes through empty space. The contact can
also fall on a strip narrower than a navigation cell. The ordinary
centre and contact queries run first. If the centre returned `NoSupport`,
the contact failed to yield a usable anchor and the walker is grounded on
a model, `WalkingEdgeExit` can test nearby landings. It needs a horizontal
contact offset between 1 mm and one radius plus the contact padding.

The first probe points away from the contact in the horizontal plane.
Two alternatives turn 45° either way. Each probe consumes three quarters
of the allowed snap distance, leaving one quarter for projection onto a
polygon. The search accepts the first direction with a reachable landing.
Within a direction, candidates are ranked by distance from the live body.
The height band extends from one step down below the capsule bottom up to
the contact height, with 25 mm tolerance at each end.

A placement must fit on the projected floor. A blocked centre segment
rejects obvious walls early. `PreviewWalkingApproach` then walks a local
copy of the character with its current velocity. All three probes share
256 simulation steps. The preview requires continuous dry support, and
the floor under the final stance must match the polygon height. The
query cannot advance game time, move the live body or authorize a spawn.
Traffic can still change before the walker actually takes the step.

This finite search can miss narrow exits. A drop, wall or wet landing
can still leave the original `NoSupport` result. Missing tiles and
exhausted simulation work are reported separately. See the
[02N contact section](CampaignOpenings.md#сход-с-узкой-кромки-на-02n).

### Descending to a lower walking waypoint

`HasWalkingApproach` still checks continuous support through the stopping
distance. If that test fails and the waypoint is below the capsule centre,
`WalkingRouteSpeed` can request a single descent. A vertical snap would
also change stair handling. Instead, the only command is a horizontal
velocity. Its magnitude is limited to `sqrt(g * radius)`, the speed at
which the capsule covers one radius while falling half a radius. Once
airborne toward a lower target, a walking character keeps the previous
command speed as a ceiling even before vertical velocity becomes negative.
A runner leaving the ground at full speed thus keeps the running pace.
Swimming uses its own controller.

`PhysicsWorld::PreviewWalkingDescent` advances a private Jolt character
from the current pose and velocity using the same `StepCharacter` as the
live actor. Both walking previews ignore the owner's proxy, retain other
units and disable impulses from the copy. The preview has at most 96
substeps (1.2 s). It must leave support and regain it on a lower stationary
surface. The allowed drop is the smaller of the remaining height difference
and three quarters of standing height. This is a gameplay limit per landing.
The automatic step-down distance is unchanged.

At touchdown the capsule needs room for a reaction tick, braking at its
configured acceleration and a radius of clearance. The brake distance must
fit before the goal and cannot exceed four radii. The test fits up to six
standing poses along that strip. Water, an occupied stance or a moving
support disqualifies the landing. Traffic predictions use the current scene.
A moving unit may enter the strip later. Each supported tick repeats the
decision and a second edge needs its own landing. The preview never writes
a position or advances game time.

`WalkDownTerraces` exercises both directions, two distinct flights and
landings, a drop without a shelf, a short shelf, flooding, another character,
a level destination and a target too close to stop. See the
[retail descent](Progress.md#спуск-пешего-патруля-с-площадки).

### Continuing a point order after a descent

A patrol can already be steering toward a lower marker when it encounters
an edge. A point order first needs a plan. `PlanWalkingDescent` runs after
an ordinary partial search on the current mesh with no error, no traffic
obstacle and no retreat. A missing tile, a failed search or an exhausted
budget retains the normal recovery policy.

1. Prefer a safe descent from the live stance. Otherwise fit the last
   reachable corner to the physical floor within 10 cm and preview from
   rest toward the goal. Keep every intermediate corner on the approach.
2. If the corridor is a single convex polygon, its exposed edges are also
   candidates. Project the goal onto each unconnected edge, leaving one
   capsule radius at both ends. The preview moves along the outward normal.
   Portals and tile seams are excluded. A longer corridor would require a
   new path to a side exit to avoid cutting corners.
3. Prefer the shortest sum of approach, descent and remaining horizontal
   distance. A side exit that gains less than one radius must prove a full
   onward walk on the loaded mesh. Use the fitted landing floor and the
   original goal polygon. Each such query is limited to 512 nodes, 256
   path entries and 256 expansions. Score it with the actual corner lengths.

A future stance uses a stationary copy of the same motor. One settling
substep consumes the spawn clearance and counts against the 96-substep
preview budget. The approach ends within a quarter of a capsule radius
on the fitted support. The walker brakes there, then repeats the descent
check from its actual pose. A changed or occupied landing causes a retry.

The landing point is the far end of the verified braking strip, at the
predicted settled height. Reusing the spawn clearance as the minimum
landing height could reject the same step on its next check. The arrival
disc has one capsule radius and a 10 cm vertical tolerance. The controller
still requires physical contact.

Neither transit point carries a mission marker. `WalkingPrefix` discards
this leg after landing and starts the next search from the new support.
The original order retains its destination and radius. The existing route
archive stores the transit points, the required departure surface and the
order. The solver stores the previous movement command.

This local search cannot plan a climb back up or prove that a series of
drops will reach the destination. `PlanSideDescent` covers mirrored
platforms with one safe shelf, a wall with a way around it and a sealed
wall. See the [straight and diagonal orders](Progress.md#приказ-на-улицу-с-верхней-площадки)
and [side exits](Progress.md#выбор-края-для-спуска).

### Stopping on the selected floor at an edge

A ray can reach grass beside a raised slab while the character capsule at
the same coordinates still rests on the slab. For a walking waypoint with
a specified floor, `FitWalkingMarker` first tests the standing capsule at
the waypoint. If it does not fit there, the controller samples eight
directions at one half and seven eighths of the arrival radius, beginning
on the approach side. Candidates must fit on the requested floor, within
its height band. A character without a swimming profile needs dry footing.
This costs at most 17 static placement queries on the requested layer.
A narrower opening between samples can be missed.

An `ON_OBJ` patrol may infer terrain through a seam. If the centre is
occupied and all 16 alternatives on that layer fail, `ObjectPatrol` can
retry the same positions on nearby paving (at most 34 placements in total).
The rise must fit both directions of a step and the marker's vertical
tolerance. The capsule must fit on that specific surface. The chosen
layer and height survive saving and revisiting the marker. Explicit
orders, terrain-only patrols and markers already bound to an object keep
their layer. Route planning and live movement check the approach to the
selected stance. Traffic uses live contacts.

The fitted X/Z guides steering. The original centre and radius still
govern the script event, and the live capsule must be grounded on the
requested surface. On a final point order the character brakes according
to its acceleration and waits for horizontal speed relative to its support
to fall to 0.01 m/s or less. Patrols can pass through intermediate markers
at their normal pace. The generated slab-edge test also covers two storeys
of the same static mesh with a low ceiling over the upper floor.

On the retail `01N` and `06N` maps the former straight-strip search reported
`ground tile corridor exceeds budget` from the player start. With the terrain
guide, the paths measured 1,735 m and 3,052 m horizontally. In both movement-only
checks the player entered the empty portal and walked back out using normal
controls. The checks took 8,752 and 14,190 physics ticks respectively. They
advance movement after level startup, leaving mission events and weapon fire to
the full-client check.

To reproduce, pass the retail level directory, `--movement-only-portal-walk`
and `--mod-dir <campaign-placement-1.13.0>` to `rr2nw_retail_unit_movement_admission`.
Use `--runtime-portal-approach` in its place to measure just the planned route.

## A physical walk from the medieval portal

On the populated `02N` map a separate off-route order sends the infantry
knight `KP.02` to (2403.501, 62.5, −2458.8). On `f52dc2cb` he finished
the first leg at tick 1340, then his new route returned `NoPolygon` with
91.7 m still to go. The terrain under him was walkable. The edge of the
navigable polygon was on the same hillside at a different elevation.
For a departing pedestrian on terrain, the height range at a projected
point now includes the horizontal offset multiplied by the maximum walkable
grade. Physical placement and a continuous walking approach must still fit.
With this change the retail movement lab reached the one-metre goal in 3019
ticks, 0.868 m from its centre. The `02N-knight-hillside` case repeats the order.

The Win32 campaign driver starts the pedestrian at the original portal,
requests a ground approach, and feeds strafe and forward input to the game.
The centre's ordinary collision event must open a briefing, commit its
assignment and release the player. The driver reads the project selected by
the retail script. It also records the start, tick count and screen after
the visit. To repeat a visit from a fresh start, pass
`--start-level Level.02N --skip-level-briefing --walk-to-centre-smoke Magician.Recruit.0`
or substitute `Kingdom.Recruit.0`, with retail data, pack 1.12.0 and a
separate diagnostics directory for each run.

Both centres are over 430 m from the portal in a straight line. Their full
bounding rectangles exceeded the 256-tile pedestrian budget at the original
0.125 m cell size. A distant approach now uses the same tile-strip selection
as a scripted point order. If an open edge leaves the path incomplete, a
walker can search a wider area with 0.25 m cells, provided its diameter
still spans at least four cells. Each search retains the same tile count
limit, columns per tile and memory limits. Both endpoints must fit the
physical body and a full path must connect them. The controller may stop
early on blocked motion. Its travel timeout accounts for path length and
walking speed.

Build `eb37f953` made both visits in separate Win32 processes from
(2865.98, 131.107, −3158.18). The magicians' centre offered `Project2G03`
after 3230 walking ticks. The kingdom offered `Project2G04` after 2334.
Each visit registered one admission, one briefing and one exit. The
laboratory comparison explains why the second resolution matters here.
The kingdom's 200-tile fine strip ended at an uncovered boundary. The
grid with 32 m tiles covered the wider valley in 12 × 17 tiles and connected to the
destination. The same physical character then walked through it.

Two uninterrupted Win32 missions exercised the same movement and briefing
code. On 03N the player defeated all four S22 targets in the Roller and
returned for the Artifact in 1813 walking ticks. On 04D the G0 escort
finished after 12000 escort ticks with full pusher health and player health
0.101568. Physics plus controls measured 9.93/53.09 ms at p95/p99 in S22
and 9.77/14.12 ms in G0. Both exceeded the 6.25/12.5 ms targets.
The previous build `611d7d6e` repeated S22 with the same uninterrupted
inputs. All 103 non-timing report lines and the final PNG matched exactly.
Across the same 8668 samples the previous p95/p99 were 9.98/53.26 ms.
Both runs had their longest tick at sample 4381.

### The magicians' issued helicopter

The original `Brief/br2g03.sc` issues `Taxi.Attr.vhl_hel` for «Битва на воде».
Build `5831f439` revisited the centre from the same start. To reproduce
the departure, add `--fly-issued-rotor Taxi.Attr.vhl_hel` to the magicians'
walk command. The driver records the parked vehicle IDs before the briefing,
walks until the newly issued aircraft can be boarded, and sends the ordinary
vehicle-change control. The occupied vehicle must retain the parked body's
ID and generation and match its linked vehicle attribute.

The post-briefing walk took 176 ticks. The rotorcraft (physical unit 208)
had ground support at takeoff. After 64 ticks of climb input and 120 ticks
with climb released, it hovered 23.54 m above its starting position with
0.0016 m/s vertical speed. The physics owner reported it airborne throughout
those last 120 ticks. The Win32 frame shows the original cockpit above the
valley.

To fly the round trip, use `--land-issued-rotor Taxi.Attr.vhl_hel` in place of
`--fly-issued-rotor`. After the hover the driver holds descent, waits for
20 consecutive supported ticks, releases descent and sends F1. It checks that
the pilot has footing and the original airframe stays parked for another
second. The campaign and parking tests share this landing sequence.

In Win32 build `a15c4500` the magicians issued unit 208. It touched down at
1.44 m/s on the 14.04° hillside, 0.25 m from its original position. The pilot
exited on foot as unit 218 and retained support from surface 7143. The parked
aircraft moved less than 0.001 m after touchdown. The client captured the
on-foot view and closed cleanly. The shared sequence also passed on the
02D rotorcraft at stand 11 after an airborne turn and on the 04D helicopter
at stand 0 after forward flight and braking. The five ship objectives still
need a combat playthrough.

## Braking a track at an edge

A multi-axle tracked vehicle can keep moving after one road wheel loses the
deck. The driver probes ahead of each loaded roller through its suspension
height band. Where a lane runs out of road, its support extends only to the
last supported sample. At those distances the driver tests whether the
remaining load arms enclose the projected centre of mass, using the same
support polygon as the chassis. An excessive surface grade or an obstruction
still limits the whole chassis. The rule applies to tracks with at least three
axles. Walkers use their own foot and balance limits.

The `ground-navigation-admission` test uses the same eight-roller chassis
on two variants of a deck ending at x = 12 m. Beside a notch the vehicle
arrived at x = 12.15 m with four loaded rollers. At a full drop it braked
at x = 11.18 m. The previous driver stopped at x = 9.89 m in both cases.

The native movement lab ran straight courses on the installed geometry of
all nine maps, comparing direct and AI input from identical starts.
The counts below are cases in which direct input arrived but the AI did not.
Each attribute and input is counted separately, including shared meshes
and day/night versions of the same city.

| Course seed | Before | After |
| --- | ---: | ---: |
| 6047 | 23 | 11 |
| 2711 | 4 | 4 |
| 7439 | 1 | 1 |
| 1987 (additional sample) | 32 | 12 |

All 32 changes in result were stalled-to-arrived on built surfaces in 01D
and 01N, across heavy tank, medium tank and bulldozer meshes. Other course
outcomes, including remaining failures, stayed in the same result category.
To reproduce a map/seed pair, run `rr2nw_retail_unit_movement_admission <Level directory> --fleet-mobility=1987`.

## Wheeled vehicles on the edge of a deck

The authored height window applies throughout the horizontal arrival disc.
For a terrain marker a second valid position is the same ride height above
the terrain under the parked chassis. This lets a vehicle arrive on the
uphill or downhill edge while retaining positions already inside the
authored window. Both height checks use the same vertical tolerance.
The follower still requires the correct bearing surface and a supported
chassis. The parking planner uses the same height test for fitted poses.
Rigid roads and bridges retain their specified world height.

For a wheeled patrol, the planner can use the supported part of a mission
marker near a road edge. When preparing the next through marker, it fits
the chassis at the incoming heading, the outgoing heading and their
bisector. If all three fit at the centre, the driver uses the ordinary
route. Otherwise the planner samples eight directions on three rings
inside the arrival disc and selects an offset that fits more headings.
Subtracting the offset distance from the steering radius keeps the whole
steering disc inside the mission disc. The original marker checks the
vehicle's position, height and support before advancing the script.
The game's suspension and steering take the vehicle through both checks.

For a marker tied to a particular road section, the planner first casts
down from each tyre centre in the proposed heading, within the selected
height band. This rejects wheel paths over a void before a suspension
solve. The fitted pose must still leave room for the tread, 0.25 m of
lateral tracking error and 0.35 m of forward travel. Adjacent sections
can carry different axles.

Inside a destination disc, a wheeled vehicle can straddle the joint
before its centre reaches the requested section. If the height fits,
the support polygon covers the centre and a loaded wheel already bears
on that section, the driver can approach the closest point on its
current heading. The remaining longitudinal distance limits speed in
either gear. The usual braking and clearance checks apply. This applies
only to destination markers without a prescribed arc. The driver
rechecks support before advancing the route.

After a patrol advances to another through marker, the driver keeps moving
towards the authored destination while checking the turn. The first probe
tests the incoming heading at the centre. If it fits, the search ends.
Otherwise the planner checks the remaining headings and offsets against
level geometry. Equal scores retain the nearer or earlier candidate. A point
is skipped once it cannot beat that score. A passing unit can affect braking
and detours, but its current pose cannot permanently move a steering point.

One moving patrol can refine a turn per fixed tick. The world tick selects
a pending unit in stable ID order. A held unit can leave its turn unused.
A turn on a level road can take fewer wheel casts than one pose straddling
a deck edge. The planner therefore yields after the first complete pose
that brings the total to at least 1536 suspension casts in that tick. The
counter includes failed fits and resets on each call. It never interrupts
the solver or uses elapsed time to decide where to steer. A whole search
examines at most 75 poses (25 points and three headings), even when layer
selection rejects every pose before a cast. The last pose may overshoot
the threshold. This is a work limit and gives no hard time guarantee.
The first leg of a new or resumed direct patrol uses the same queue and
checks all three centre headings. A stopped driver uses the separate
[detour search](#fitting-a-detour-over-several-ticks) before starting a corridor.

Only a completed search can insert a steering point. Entering the original
disc makes a late correction unnecessary. Changing the target, yielding or
retrying discards the pending work. An optional `MRK1` section in the route
archive stores the two leg headings, candidate and heading indices, partial
score and best result for each pending vehicle. Saves without this section
start with no pending marker searches. The mirrored quay test in
`FitThroughMarkerAtQuayEdge` restores before each probe and compares the
chosen point with the result of uninterrupted fitting.

The last segment of a detour can approach a marker from a different
heading than the direct road. `LegacyPeopleMovement::Prepare` chooses
how to request a corridor for a wheeled patrol.

| Entry | When | Goal used by the corridor |
| --- | --- | --- |
| `Marker` | The bumper and blocker identify the same live unit | Original marker, with the unit's footprint carved out |
| `MarkerRegion` | First detour with no blocking unit | A supported point within the marker, or the original marker if no better point was found |
| `FitTurn` | A failed corridor with a usable departure, subsequent detours without a live traffic match, or a point order | Also try a wheel-supported turning approach |

The departure is the end of a physically checked retreat if available,
otherwise the current position. A patrol trying the region keeps the
original marker for its mission event. Only the steering target moves.

If this departure has no polygon, moving the destination cannot put the
vehicle on the road. The driver skips the remaining arrival search for
this attempt. The usual retry still refreshes the footprint, checks the retreat
and widens the search. After three failures the driver waits for passage.
The distinction between a missing departure and a missing destination is
local to the query. No failure flag survives a tick or a save.

A missing destination or an incomplete corridor can trigger `FitTurn`
during the same retry. Both attempts in one `Prepare` call use the same
pose and marker. They share the region fit, including a failed fit.
If a fitted turn requires additional tiles, the deferred bake covers
both the marker region and the new entry. On the
next tick that finishes a bake, preparation starts at the marker again.
Keeping both endpoints in the same sector avoids alternating requests
for incompatible coverage. No new search state is saved. The driver
still checks tyre support, clearance and physical arrival on every
accepted corridor. From the second attempt it can also fit a steering
arc to a nearby corner after completing the retreat.

### Fitting a detour over several ticks

A stopped wheeled driver spends up to 768 suspension casts before
starting another heading or approach. The current trial always finishes.
One trial can exceed the allowance, especially when a long arc must be
driven backwards and then checked forwards. The threshold counts failed
casts too. It does not bound milliseconds. The moving patrol's 1536-cast
allowance is separate.

The marker and the arrival share this allowance. A heading contributes
to the score only after its support check. After the region is known,
try the incoming heading first. If the car cannot enter head-on, try twelve
exit headings, each at the centre and at two lateral offsets. The order
and the test for a supported turn match the single-call version.
No partial turn is exposed to the follower.

A deferred driver brakes and joins the ground queue. On its turn it
rebuilds waypoints, reads the live pose and retries the corridor if needed.
The marker search retains its headings and scores. A completed search
recovers the selected offset on the current goal without repeating the
suspension solves. Each remaining approach uses the current departure.
An already completed sector can stay with the driver until the entry is
known. The usual coverage and traffic validation still applies. Cancelling
the leg drops both searches and the sector.

The optional `DTR1` section stores the candidate index and the marker
search, if any, for each pending driver. An approach can only follow a
finished marker search or a goal without one. A completed sector can appear
in a route checkpoint only with a deferred entry. Loading rebuilds it
from its bake inputs, including the original traffic cuts. No native mesh,
clock time or provisional path is serialized. The quay tests compare the
chosen region and complete turn after loading against uninterrupted fits.
Use `check_shared_patrol.py --detour-replay` with the usual arguments
to exercise both the completed sector and pending entry on retail 04D.

### Widening the corridor

When one patrol leg exceeds the rectangular tile budget, the deferred
search uses the same strip along the leg as a point order. For a dense
rectangle, a partial path reaching an unloaded edge (`UnknownCoverage`)
can trigger one wider bake on the third attempt. Try two extra tiles per
side, then one if the larger area exceeds the budget. The completed mesh
already covers the original request. Its extra tiles prevent another
expansion. This rule leaves multi-marker drum courses and traffic bakes
alone. A partial path by itself never advances the patrol marker.

At tick 10000 on the populated 04D map, both builds had observed the same
118 route owners. From `e3746017` to `62c0d53c`, the number blocked at that
tick fell from 13 to 9. Two cars that previously stopped on `Route.car9`
and `Route.car10` were driving after 25 and 23 marker changes respectively
(previously 11 and 22). One `Route.car22` driver was moving and another
was yielding. No additional owner became blocked. One active `Route.car18`
driver had passed two fewer markers at the sample.

Fresh processes restored the 04D patrol from disk at ticks 280 and 3750.
The next 100 scheduled ticks reproduced the continuous run in each case.
The later comparison included 118 routes and 139 bodies.

While rolling past a mesh seam, the ray from a wheel's previous contact
can hit the steep face while part of the tyre still bears on the road.
The braking probe checks the physical tyre width and the slope of its
contact before rejecting that lane. The ground-navigation admission
drives both sides of a convex bank and both mirrored quay approaches,
and checks that a marker on another deck cannot be reached from below.

On 06N a jeep under direct input crossed a 24 m deck with four loaded
tyres. The driver stopped at 7.84 m. Projecting one contact point forward
had put it over air while part of the tread was still on the deck.

The driver keeps the point probe for ordinary road. When that probe
finds no surface within suspension travel and the permitted grade, it
casts the wheel cylinder down at its projected centre. Both the contact
normal and the struck face must support the vehicle at its permitted
grade. The live probe uses the steered axle and suspension position.
Checking an authored destination uses the tyre positions at the intended
heading. The rule uses the vehicle profile and world collision geometry.

In `ground-navigation-admission` the tyre centres are 1.8 m apart and
each tyre is 0.8 m wide. The vehicle crosses a 1.5 m deck with all four
tyres loaded at arrival. It brakes before a 0.6 m deck that fits entirely
between its tyres. With an authored destination it rejects the latter
at departure.

The fleet comparison used identical starts for 4,353 direct or AI drives
on the nine installed levels with seeds 6047, 2711, 7439, 1987 and 8179.
Four outcomes changed from stalled to arrived, all on 06N built surfaces
with the People and Taxi jeep profiles. The other 4,349 result categories
matched. There were 25 remaining cases where direct input arrived and
the AI did not, including horse wagons on a grade.

## A horse wagon on uneven ground

The 02D wagon mesh has a carriage, wheels, shafts and torso. Three flat
panels extend from the torso to the ground across the space between the
horse's feet. On seed 1987 the crest contacted these panels about halfway
between the two hoof axles. The body moved less than 0.1 m/s with a 4 m/s
command while the loaded wheels spun. The hull now ends at the original
torso. The four hoof supports and the carriage wheels retain their native
traction, steering, suspension and collision with other units.

All three wagon attributes reached the goal under AI control on 02D and
02N. The king's wagon stopped 0.46 m from the goal on 02D. Across the five
seeds above and two additional seeds on 02D/02N (4721 and 9521), these six
timeouts were the only result changes in 4,703 drives. At that revision the
original five seeds had 19 direct-pass / AI-fail cases. Six reached the
goal but exceeded the 0.2 m/s stopping-speed limit after braking.

A new 02D movement checkpoint replayed through tick 160 with 200 bodies
and 161 routes in a separate process. A checkpoint containing the previous
wagon hull was rejected on upgrade. Physical slots validate the shape
fingerprint before restore. [Physical campaign sessions](../../LevelContinuation.md#physical-campaign-sessions-versions-2-and-3)

## Grounded starts for the medieval mounts

The dinosaur and chicken mount assets specify 0.30 m of suspension travel and a
0.80 m step. Their toes and heels supply four physical contacts. The mount rig
uses the larger step as the combined leg travel and places the level stance at
mid-travel. Each foot can compress or extend by 0.40 m. The new attachment and
shell clearance are derived from that rest length. Parked, mounted and scripted
actors share the rig when their foot geometry matches.

On a continuous 25% grade the chicken still refused one start with the larger
travel. Its wheel load and moment residual stopped decreasing just above the
solver tolerance. The second initial pose lifted the body by one preload length
and left almost no spring load. If both estimates fail, the spring-only solver
also tries half the preload. Every accepted pose must still balance the loads,
contain the projected mass centre within the supports, respect travel, and
clear the hull and tyres against the level and its occupants.

At a change of cross slope the passive loads can tip a tall mount onto
one foot even though both feet reach the ground. A parked mount with paired
heel and toe springs first tries passive equilibrium. If the loads cannot
balance, it can brace by sharing the vertical reaction between its four
stations. The projection of the mass centre must lie inside the loaded
support polygon. The original spring travel and hull clearance still apply.
The running controller applies the same load distribution while standing
and keeps the passive springs during a stride. Corrections below the
native contact-cast tolerance leave a parked mount's springs at their
original settings.

Run `--mount-footing` on `Level.02D` or `Level.02N` to check the 15 authored
starts and a reference ramp. For each of the two original rigs the ramp test
spawns at 16 headings on a 25% grade, waits 100 ticks and commands 3 m/s for
120 ticks. The mount must advance over 5 m along the original heading and
finish upright with a loaded foot. In the 24 m fleet drive on 02D (seed 7439),
the chicken under AI control stopped 0.82 m from the target. With a constant
forward command it deviated laterally by 33.88 m. Straight-line steering on
a cross slope remains open.

For the fleet comparison, run `--fleet-mobility=<seed>` with 2711 and 7439 on
all nine levels, and with 1987, 3907, 6047 and 6301 on both medieval levels.
Comparing the same course, model, attribute and input on 5f45d04d and 6ede0777
gave 2,022 passes across 2,518 powered drives, up from 1,920. All previous
passes repeated. The two medieval levels accounted for 92 of the new passes.
Of the 496 remaining failures, 258 declined the start, 82 timed out, 74 left
the lane, 72 stalled under controller input and 10 missed the stopping point.
The survey listed another 24 unpowered cases separately.

## Braking on sprung feet

The medium biped on 01D (seed 6047) originally moved 0.56 m horizontally
in the first two seconds after arrival. A body point at sole height moved
0.002 m while pitch rose from 3.6 to 14.4 degrees. Increasing tyre grip
would leave that rotation free.

When the track drivetrain receives a stop order on sprung feet, the legs
can shift load towards the foot that opposes pitch or roll. The available
angular impulse is the difference between the current moment of the upward
loads and their moment at that foot. The brake uses at most this impulse
and at most the impulse needed to cancel tilt relative to the support.
It adds no lift. A disconnected foot contributes zero load. A dynamic
support leaves the response to the contact solver. The brake engages only
when rocking at a loaded foot exceeds Jolt's point-velocity rest threshold.
On the flat start of seed 6301, reacting to smaller motion changed the
02D mount's heading during its subsequent straight drive.

The physics regression drives a tall biped off a flat approach onto +12%
and -12% grades, brakes, and checks every tick from two to four seconds
after the order. Uphill peak horizontal speed fell from 0.959 to 0.149 m/s.
Both grades kept a loaded foot and replayed exactly from a mid-braking save.

Across all nine installed maps and seven seeds (the original five plus 6301
and 3907), 34 of 6,142 direct or follower drives changed to a pass. The
remaining 6,108 retained their previous result category. There were 65
direct-pass / follower-fail pairs, including 40 on a level built surface
shared by 01D and 01N for seed 6301.

Two populated campaign checks use the scripted point order and observe 160
more ticks after arrival. On 01D the medium patrol stayed within 0.890 m of
its goal with peak speed 0.028 m/s during seconds two to four. On 06N the
robot stayed within 0.886 m with peak speed 0.033 m/s. Each kept a loaded
foot on every observed tick. The orders used a one-metre arrival radius.

## Road normals on a double-sided deck

On seed 6301 a heavy tank and a medium walker had loaded contacts on a
flat structure at 115.75 m. The fast mesh ray hit the underside of the
deck even when an upward triangle occupied the same plane. The follower
therefore reported zero supported distance at departure.

When a caller needs the road normal and the fast ray selects a downward
face, the physics query repeats the ray with back-face culling. It accepts
the front face only within the 1 mm collision skin of the first hit, with
the same layer filter and slope requirement. A roof above a lower road
still blocks the probe. The regression covers both triangle orders and
a road 0.25 m below a single downward face. [Jolt mesh ray overloads](https://github.com/jrouwe/JoltPhysics/blob/cf16769bb0ede9c45d57d06068ff0689e9702f5c/Jolt/Physics/Collision/Shape/MeshShape.cpp#L744-L871)

Of the same 6,142 drives, 40 more reached the destination and 6,102
kept their previous category. This leaves 25 direct-pass / follower-fail
pairs. For seed 6301 the count on 01D and 01N together fell from 40 to
two. The long trailer still stops about 1.12 m from the goal near a real
drop. In the populated game the medium robot on 01D crossed the deck and
returned in 508 ticks. The heavy tank on 01N did so in 489 ticks.
Reproduce these with `build_fleet_route_pack.py`, seed 6301 and course
`structure`. Use `Route/Pwr_Def/rbt_p00a.rt` with patrol `rbt_p00a` on
01D and `Route/Pwr_Def/tnk_p01.rt` with patrol `tnk_p01` on 01N.

To repeat the matrix against an installed copy, supply the built movement
lab and placement pack to the standard runner. Compare the `*-survey-*.log`
files by map, seed, course, model, attribute and input. The reference, shore
and rail logs are separate checks. The runner returns a failure while any
survey cases are outstanding and retains all per-map logs.

```powershell
& ./tools/physics/Test-FleetMobility.ps1 -DataRoot 'E:/Games/The Next Worlds' `
    -PlacementPack 'build/physics-admission/distribution/rr2nw.campaign-placement-1.12.0' `
    -Seed @(6047, 2711, 7439, 1987, 8179, 6301, 3907)
```

## Replaying a surveyed course with a campaign actor

`build_fleet_route_pack.py` runs the survey and places the two endpoints in
an existing patrol's route file in a test mod. The scripted actor spawns
through the normal campaign path. Its model origin, steering and arrival
radius come from the game. Other patrols continue running.

For the jeep on 06N, the rendered patrol reached the far marker at tick
240 and the starting marker at tick 487. For the wagon on 02D the same
checks took 230 and 480 ticks. Each vehicle retained a loaded wheel on
every observed tick. Both runs used campaign placement pack 1.12.0.

```powershell
$lab = '.\build\windows-msvc-x86\src\movement_lab\RelWithDebInfo\rr2nw_retail_unit_movement_admission.exe'
$pack = 'build/physics-admission/distribution/rr2nw.campaign-placement-1.12.0'
$out = 'build/physics-admission/jeep-deck-check'
$level = 'E:/Games/The Next Worlds/Level.06N'
python tools/physics/build_fleet_route_pack.py $lab $level 'Route/CIVIL/jeep0.rt' 6047 structure $pack $out
& ./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    $level, '--runtime-ground-patrol=m1.route.e.jeep0', '--mod-dir', $out, '--preview', "$out.png")
```

To repeat the wagon test, use `Level.02D`, `Route/tank8.rt`, seed 1987,
course `incline`, patrol `ma.route.tank8` and a separate output directory.

For the fast highway car, use `Level.01D`, `Route/Pwr_Def/hway_01i.rt`,
seed 20261130, course `incline` and patrol `hway_01i`. Append
`--max-ticks 3600` after the preview path. A complete loop records arrival
at node 1, then node 0, and ends with `patrol PASS legs=2`. The preview
captures the last observed pose, including on timeout. For the regular car
use `Route/Pwr_Def/hway_01.rt` and patrol `hway_01`. Its script starts at
marker 50. Copy the installed `Level.01D/SCINC/set_people.sci` into the
two-marker test mod as `scripts/grade-01d-start.sci`. In that copy change
the last argument of the `CreateCarDef` call for `HiwayRace.01` from 50 to 0.
Add the copy to the mod manifest's `files` with the installed relative path
as its `target` and the mod-relative path as its `source`. Both cars use tracked
drives despite the original script's `People.NO_LAND` flag.

Pass `--reverse` to the pack builder and provide a new output directory
to start at the other end of the same course. On 01D this starts the
road cars at the foot of the incline. Use `--preview uphill.png --max-ticks 186`
on the patrol to inspect the far marker. A bounded observation of
the outbound leg reports an incomplete loop even when that marker was reached.

For a parked stance check, create the test mod as above with the route,
seed and `incline` course from the table. Pass the order through standard
input. Coordinates are rounded to the nearest 1/16 m for the script.

| Level | Route file | Seed | Actor | Order (world X Y Z, radius, check) |
| --- | --- | --- | --- | --- |
| 01D | `Route/Pwr_Def/rbt_p00a.rt` | 6047 | `Rbt_Patrol.01a` | `2331.4375 151.0625 -3880.125 1 hold` |
| 06N | `Route/PART1/robt0.rt` | 8179 | `E.Unit.01G.robt0` | `2736.1875 122.5 -971.5 1 hold` |

```powershell
& ./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    $level, "--runtime-point-order=$actor", '--mod-dir', $out) -StandardInput $order
```

## Route markers and ground contact

For a walking actor the route importer casts down from the mission marker
plus the character's step height. A low canopy over a sidewalk therefore
leaves the sidewalk available as a destination. A grounded departure uses
the native foot contact and its slope-dependent height band. Small characters
use 16 m tiles at 0.125 m resolution. The 128 columns along each side keep
dense building geometry inside the per-tile polygon limit. Cache lookup
checks the horizontal and vertical cell sizes and the tile width before
interpreting tile coordinates. [04D pedestrian patrol](LegacyIntegration.md#пеший-патруль-под-навесом-на-04d)

The ground follower checkpoints its original departure, path, active waypoint,
braking and reversing state, and detected obstruction. On load it resolves the
stable body ID in the staged world and rebuilds corner speeds from the original
departure. A cyclic vehicle ran another 1,200 ticks from a saved turn, crossed
at least three markers, and reproduced the original physics and cursor bytes.
The water follower retains its intermediate berths and requested immersion.
If distant traffic occupies an otherwise navigable channel, the ship can
start the approach. The planner sweeps the hull and its keel clearance
against level geometry along the whole course. It checks all bodies along
the departure turn and within braking and turning distance. The pilot
repeats this traffic check every 16 physics ticks, including intermediate
headings over the drift distance implied by its velocity and braking. An
occupied berth close enough to affect the next manoeuvre triggers a fresh
passage search.
It first checks the straight leg and the turn at departure. When a long leg
crosses land, it searches with a grid spacing of up to 64 m, decreasing the
spacing to the local hull scale if necessary. Every accepted edge uses the
same physical hull and keel-clearance sweep as the direct leg. The helm also
checks the intervening headings before turning beside a bank.
Hover saves also retain the next pose and the search frontier for a narrow
opening. In the waterway and inclined-flight checks, the restored pilot
reached the goal on the same tick with the same physical state.

A mission marker refers to the model origin. To steer the physical body to it,
the follower rotates the local offset to the centre of mass by the current body
orientation. Arrival is measured at the model origin on the requested layer.
For terrain markers the follower samples the ground under the planned and
actual centre positions. Their elevation difference carries the planned ride
height over to the arriving heading. This matters when a long vehicle backs
down a slope. Its centre can be several metres beyond the marker while its
model origin is already inside the arrival radius.

When both axles span a hollow, neither centre sample describes the floor
carrying the vehicle. A wheeled or tracked chassis can then enter the disc
with every tyre loaded and brake until the driver reports a stall. For a
terrain marker at the model's neutral ride height, the follower can verify
the parked height against the same static equilibrium used at spawn.
The query uses the actual horizontal position and yaw. It discards the
fitted pose after comparing heights and never writes a transform.

This extra query runs only after the normal height checks fail and the
loaded contacts support the projected centre of mass. The marker offset,
the planned clearance over the terrain and the neutral height of every
axle must agree within the contact skin. The original arrival radius and
vertical tolerance still apply. Explicit centre goals, deck surfaces,
steering points, drums and articulated feet retain their own checks.
`StraddleTerrainHollow` exercises both steering types on a one-metre
depression. It also checks a raised goal, a different ride height, a road
marker, an absolute centre goal and a marker outside the arrival disc.

On a bank, the tyres can carry a stable chassis across two slopes even
when the static fit rejects one face. For ordinary and planned wheeled
destinations, `FitsLoadedTyres` first checks the live stance. The chassis
must stay within its slope limit. Every loaded tyre must touch upward-facing
terrain at the neutral ride height within the goal tolerance, measured
along the suspension axis. Both the force arms and the contact patches
must surround the projected centre of mass. Only ordinary destinations
can fall back to the static fit. `WheeledBankArrival` drives onto mirrored
banks and checks arrival, height, tolerance and radius without changing
the spawn rules.

At the fifth target of the 04D Actek escort, the floor at the planned centre
was 45.49 m high. The vehicle backed into the marker with the floor under its
centre at 43.66 m. Sampling the arriving footprint allowed the ordinary route
event to advance with a measured model-origin error of 0.98 m.
During a pivot, a sustained reduction in heading error counts as progress.

The driver normally keeps 0.35 m plus one tick of travel in reserve.
Within one wheelbase of a destination it can use a 0.05 m reserve plus the
same tick of travel. The hull sweep and loaded-support probes bound the
available distance. For an order addressed to the body centre, the commanded
travel segment must still intersect the horizontal arrival disc after
subtracting the smaller reserve. A model-origin marker uses the remaining
radial distance because turning the chassis can also carry its offset origin
into the disc. A blocking unit or an active shunting manoeuvre keeps the usual
reserve. The arrival radius, height tolerance and stopping speed still apply.

When a wheeled driver follows another wheeled vehicle into occupied space,
it allows an extra turning radius for the leader to back out. The driver
projects both footprints onto the course to measure the bumper gap. It also
projects them across the course. When the lateral intervals are more than
0.25 m apart, a driver turning out of the lane keeps the usual braking
distance without reserving space for the other vehicle to reverse. On a
rise a straight sweep can pass below the leader, so the driver also checks
the destination hull at its actual height. A free parking spot short of
the queue needs no extra room. `QueueBeforeTurn` exercises both exits of
a T junction, a close parking order and the height filter.

A short path segment can end before the leading car while the route
continues into its footprint. At an unmarked transit point the driver
uses the steering preview up to one wheelbase beyond the projected bumper
gap. An additional straight vertex does not cancel the reversing space.
A stop before the gap or a turn that increases lateral separation from
the leader by more than 0.25 m keeps the normal braking distance. A
turn towards the other car can still enter the queue.

For a bend before the gap (more than 0.25 m of lateral travel in the
preview), reserve space on the outgoing leg only when
the other vehicle's forward speed along the approach is at most 0.3 m/s
and its heading aligns with that leg (dot product at least 0.8).
Otherwise the driver reassesses the traffic as it turns. This rule affects
only the extra room. The normal hull sweep and braking remain active.
`QueueBeforeTurn` repeats each approach with 0, 1 and 12 intermediate
vertices, measures the gap and checks that the front car can drive out.
`QueueOnBend` tests both turning away from a parked car and turning into
its lane, with and without a short segment at the bend.

The projected boxes can overlap when there is still a lane beside the
leader. For a forward order beyond the leader, `FitsTrafficLane` checks
the chassis along the sloping chord with 0.25 m tracking allowance.
It tests the initial and aligned headings. Only a unit beyond both the
turning radius and the departure clearance can be discounted in the
initial sweep, and then the half-turn heading must also fit. This test
can release the extra reversing space. The braking sweep still runs
on each tick. Cancelling a detour also requires continuous support to
the correct level. `CrossingBesideTruck` exercises both sides, including a
blocked lane and two clear lanes with different initial headings.

Near a wheeled vehicle's destination the steering arc passes through its model
origin and the marker. The turn centre lies on the line of the fixed wheel axle.
In the horizontal vehicle frame, let `a` be the vector from the axle midpoint
to the model origin and `d` the vector from that origin to the marker. Equal
distances from the turn centre give signed curvature
`2 * d.side / (dot(d,d) + 2 * dot(a,d))`. A nose ahead of the axle can move
sideways as the vehicle backs out. The near-reverse regression exercises this
case. Intermediate navigation corners continue to guide the body centre.

Before committing to a straight mission leg, a wheeled or conventional
tracked vehicle checks for a continuous drivable surface between it and the
arrival disc. This gives the route planner a supported starting position
when the straight line crosses a river or a bank steeper than the vehicle
can climb. While driving, each loaded tyre or track probes its own lane over
the braking distance. The probe follows the current support height across
mesh joints, tests the face normal, and measures the last supported distance
to 5 cm. Each lane starts at the native tyre or foot contact. On a narrow
road bevel a tyre can touch a steep triangle while the vehicle travels almost
level along it. With a loaded partner on the same axle, the driver measures
pitch along the direction of travel from the triangle normal and bank between
both tyre heights, correcting for longitudinal stagger. Both wheels must
have dry support, the partner must be on a legal face, and the resulting grade
must satisfy the chassis limit. The destination and braking probes use this
same rule. A loaded tyre on a steep face may also leave along a continuously
supported lane that regains legal grade within one wheelbase.

If a straight probe runs out of road during a slow forward turn, the driver
checks the Ackermann arc of each loaded tyre from its centre. This applies
below 1 m/s over at most one metre, outside precomputed arcs. The current
direction must still allow braking. Only a fully supported turn permits
creeping at up to 0.85 m/s. The hull sweep and stopping reserve still apply.
The [deck test](../../../src/movement_lab/GroundNavigationAdmission.cpp)
checks both edges, two tread widths, stationary and moving starts, and
distinguishes an inward turn from a turn too shallow to clear the drop.

If the opposite tyre has unloaded, a wheeled driver moving below 1 m/s
can probe the road at the projected axle width within suspension reach.
The braking probe then covers at most 0.5 m and checks both lanes again
on the next tick. The opposite surface must satisfy the slope limit,
and the combined pitch and bank test still applies at the bevel.
This estimate cannot supply physical load or certify a shortcut to the
destination. `CrossingBank` checks progress on a shallow crossing and
refusal on a steep one, mirrored left and right. Tyre and chassis clearance
still apply. A vehicle with a swim drive can enter water when its surface
is within suspension and grade reach from the previous sample.

When wheel support cuts the permitted travel to the final stopping
reserve, steering at zero speed cannot extend the supported lane.
A wheeled driver requesting forward motion can ask for a new approach
after more than 0.25 s without progress if the measured support distance
is positive and horizontal and vertical speeds are both below 0.1 m/s.
The normal arrival allowance is applied first. A vehicle obstruction,
shunt, fitted arc or explicit pull-forward retains the usual controller.
The slope threshold, braking model and wheel contacts remain unchanged.
`DriveAlongBevel` checks refusal on the narrow slope limit and bounds
the final wait at half a second.

The wheeled follower samples elevations ahead of the leading axle over
the braking distance. For a raised road it follows the ramp and deck at
axle height. At a convex crest, horizontal speed squared times
the downward second derivative of elevation gives the required downward
acceleration. The controller limits approach speed for 1.5 m/s² and leaves the
remaining distance available to brake. Suspension contacts determine whether
the chassis actually keeps its footing.

A wheeled driver's braking sweep can meet the steep bevel at the edge of a
road slab. At a tyre hit, a local shape query finds drivable faces of the
same solid. The bevel must meet an edge or corner of the upper face within
one tread width and one tyre diameter, ahead of the contact. The rise must
fit both suspension travel and the grade across the footprint. The test
compares both face planes at the joint so a floor extending under the ramp
or another storey cannot supply its crest. Hull hits and vertical walls
retain their clearance checks. The driver crosses a 15 cm bevel and stops
before an 85 cm ramp under another deck. A second test grazes the corner
of a 16 cm slab at an angle and checks the same sweep with its top detached.

When a stationary tyre touches the crest of a bevel, the downward cylinder
cast can hit the bevel first even though the tread also touches the top face.
Ground placement checks the cylinder at that travel against the same solid.
The tread must touch both an upward bevel and a face inside the slope limit
at the original contact height, within the 1 mm contact skin. An open quay
edge has no such bevel. The first hit still supplies the normal and
spring length for load balance. The four-wheel regression drives onto the
edge at an angle, parks, then spawns again at the observed heading and
position. Moving just the top surface two metres up must reject the pose.

### Choosing a gear at a cross street

A destination almost at right angles can be just behind the car when the
preceding marker is accepted. Choosing reverse from the sign of that offset
alone can send the rear axle into a wall on the way to an open road.

`GroundVehicleFollower` chooses the gear once per leg. The extra check runs
only for an ordinary wheeled destination within one wheelbase behind the
vehicle in longitudinal projection, at least 2.5 minimum turn radii away.
The forward speed allowed by cruise control must exceed reverse speed.
The existing straight checks for the hull and loaded tyres still apply.
A blocked reverse departure retains its original forward fallback.

When both straight exits are open, `FitsLevelForwardTurn` previews the fixed
axle at full steering lock towards the bearing of the destination. It uses
the same arc geometry as `WheeledTurnaround`. This preview requires an
upright chassis with every wheel loaded and contact heights within 2 cm of
the first wheel. The arc covers at most 32 m, with samples at most 1 m
apart. Each sample checks the floor under the centre and each tyre centre,
the swept hull between poses and the bumper clearance at the new heading.
A change in grade or a blocked preview leaves reverse selected.

This is a gear preference. The steering controller follows the current
target, checks road support and braking space every tick and must still
reach the original marker. The preview adds no route vertex or saved state.
`LongCrossingTurn` checks both directions with a blocked rear turn, a
blocked front turn and a missing outer shoulder. It covers model markers,
body-centre orders, low speed caps and planned destinations.

### Turning back along a long road

A patrol can retrace its approach after reaching a marker. Driving in
reverse for several legs places the wheels on different ground at each
subsequent model-origin marker. On the [02D descent](LegacyIntegration.md#спуск-после-общего-старта)
this left the centre of mass outside the loaded support polygon throughout
one visit to the arrival disc.

`WheeledTurnaround` runs at a change of authored marker. Let R be the
minimum turning radius. The incoming leg must exceed 2R. Project the
outgoing leg onto the line back towards the **actual** previous marker.
It must extend more than 2R along that line. At a loop entrance the
incoming marker can differ between visits. This test excludes an ordinary
cross street even if a detour left the vehicle facing away from its goal.

Use the current heading to test the departure. In the vehicle's horizontal
frame let b be the distance behind the fixed axle and s the lateral offset
of the next marker. Require b > 2R and 2|s| < b. Equivalently, the ray
toward the marker crosses the plane 2R behind the axle within R of the
centreline. This keeps short reverses available and gives a bent approach
the same angular tolerance whether the next marker is 20 or 200 m away.

Brake to at most 0.15 m/s in the horizontal plane. Aim from the fixed
axle at the next marker, accounting for the lateral offset of the model
origin. For a heading change of magnitude A radians, use three arcs of
common radius r with angles

```text
middle = 2 asin(sin(A / 2) / 2)
outer  = (A - middle) / 2
```

Reverse both steering and travel for the middle arc. The heading keeps
changing in the same direction. On level ground the displacement of a
single arc would be a chord of length 2r sin(A/2). Reversing the middle
arc subtracts twice its chord along the same bisector. The lengths
cancel, returning the fixed axle to its start. The body centre moves
around it. Start with r = R + 0.25 m. The extra radius lets the follower
tighten its line by one axle tracking tolerance if the wheels drift on
a grade. At full steering lock that correction was unavailable. Try
forward first, then reverse first. If neither sequence fits, try both
again at r = R. Every attempt starts from the original pose with the
same clearance, support and arrival checks.

The steering queue admits one search at a time per tick. Each turn
slice advances at most 4 m, with suspension fits at intervals of at most
0.5 m. `WheelArc` checks support, bumper clearance and swept hull.
Stop after 64 slices including braking, or if translation plus the axle
offset from yaw exceeds 0.25 m. A rejected plan leaves normal route
following available. A successful plan adds three temporary targets
before the repeating part of the route. The mission retains the same
next marker. The driver checks live obstacles while executing the arcs.

The optional `TRN2` section stores the pending search, including elapsed
slices, the full-lock flag, origin, current pose, first gear, distance
along the current arc and completed targets. A `TRN1` search resumes at
full lock so a saved partial arc keeps its original radius. The reader
accepts only one turn section. Once the driver takes over, the existing
path archive carries the arcs.

`WheeledTurn` in `ground-navigation-admission` covers both directions
at three headings on three wheelbases, a wall requiring reverse first,
a corridor requiring full lock and one too narrow to turn. It tests
grades of ±8% and bent approaches on ±20% grades at four headings.
It reloads the search between slices and the driver on the middle arc,
and checks the curvature of a search loaded from the legacy format.
That last check exercises the route decoder in isolation. A complete
physics snapshot still requires the same executable fingerprint.

### Manoeuvring around a blocked corner

The asymmetric-wall regression drives two corridors from the same saved pose.
The first run leaves both sides open to the normal planner. The second closes
the shorter side for navigation only. The physical wall, tyres, driver and
destination are identical. Both routes must reach the marker. The comparison
records actual horizontal travel, simulated time, and stops followed by motion.

Recast chooses a road corridor around the obstacle. If a wheeled driver stalls
on the detour, it can search from its stopped pose to a later point on that
corridor. The search stops at the next mission marker. Each candidate advances
the fixed axle along a straight line or a circular arc in one gear. Its search
cell records position, heading, support surface and gear. Actual poses retain
continuous coordinates. A change of gear adds cost. This is a bounded use of
the kinematic search described by [Dolgov et al.](https://ai.stanford.edu/~ddolgov/papers/dolgov_gpp_stair08.pdf).

An expansion tries a direct connection and up to six manoeuvres. The campaign
shares three of these operations per tick among waiting vehicles. A local
search can expand 64 poses for a corridor corner or 256 for an original
mission marker. On level roads it can estimate ride height while
exploring. Before issuing controls it fits the suspension along the chosen
path from the current vehicle pose at intervals of at most 0.5 m, sweeps the
hull and checks the tyre lanes. If the bumper is touching a wall and the
driver must back up, the search starts after the retreat from its measured
stopped pose. `WheeledApproachTarget` prefers the first corner when it
lies behind the fixed axle in the yaw plane. A vertex beside the chassis
can lie behind the body centre but ahead of the axle. In this case the
search can connect to a later point on the same leg. A connection never
skips an authored marker, retreat or fitted arc. `WheeledReentry` checks
this decision from both sides at three chassis scales and three headings.
If a shortcut fails, the driver can try the first pending
transit corner once using the same queue and per-tick budget. A failed
retry returns control to the corridor follower. Saving during a search
retains the selected corner, candidate poses, costs, parent links and
next operation.

The local search, speed planner and driver use the same
`ChassisProfile::MinimumTurnRadius()`. It is the larger of the nominal
fixed-axle radius and the outermost tread offset. The normalised steering
command uses the corresponding virtual front-wheel angle. The physics
controller then turns each tyre about the same centre. This distinction
matters on short, wide chassis even when the body fits in the corridor.

When the next planned arc changes gear, the driver brakes at the end of
the current curve using the fixed axle's remaining distance projected
onto the final tangent. Entering the arrival disc early would leave a
heading error for the return leg. The radius still bounds lateral error.
Straight legs keep their original stopping rule.

A free reversing manoeuvre can back against a wall with a second post
beside the steering axle. Before changing lock at rest, the driver checks
the lateral swing over one wheelbase. If a different static obstacle
blocks that swing and a supported straight exit of one wheelbase is open,
the driver reports the stall with its original obstruction. The route
planner can then pull forward before the chassis is wedged.
`TurningBetweenPosts` covers the same manoeuvre with the post removed.

The search uses horizontal coordinates for both ends of the fixed axle.
Projecting a pitched axle at only one end would introduce a position error
on every subdivision of a straight grade. An aligned reverse remains valid
even when both body centres are equally far from the initial axle. On uneven
ground the search tries full lock and adds the turning radius times the
heading error in radians to the distance estimate, using the closer of the
forward and reverse headings. The level-road estimate keeps its original
steering range and distance ranking.

The driver tracks a fitted arc from the fixed axle in the selected gear.
It brakes ahead of a downhill stop or gear change. `StraightArcOnGrade`
checks both gears and a full second of rest after arrival.

On a forward transit leg the driver starts looking into the bend one
wheelbase before the vertex. The preview extends beyond that vertex by
at most the chassis half-width and stops at a marker or before a planned
manoeuvre. A long wheelbase otherwise lets the vehicle cut the corner so
far that it never straddles the vertex. On a short reverse leg, steering
stays straight if the current line crosses the target disc. Otherwise
the fixed-axle solution can replace centre pursuit when it needs less
steering and is within lock. The preview affects steering only. The
current waypoint still owns arrival and its height and support checks.
`CloseTransitTurns` exercises both sides and two speeds for each gear.

For an unmarked interior turn behind the car, the driver compares
centre pursuit and fixed-axle curvature with the steering limit. If
both demand too much lock and a supported forward lane is clear, it
selects a forward approach. It may first have to back up to make room.
Preview into the next segment stays off during that shunt. Otherwise
crossing the local axle plane can cancel the manoeuvre before the
steering fits. When backing through an interior turn, the driver
checks lateral alignment before ending a shunt. Planned arcs, authored
markers and stops keep their approach and braking rules.

`SideEntryTurns` covers mirrored entries on long and wide chassis on
flat ground, uphill and downhill. Each run must reach a supported stop
in 40 seconds, cover at most twice the route length and enter no more
shunts than there are points in the path. These are limits for the
unobstructed test course only.

If the full arc would touch a wall near a mission marker, the search also
tries stopping 0.8 marker radii earlier along that arc. The original
horizontal tolerance, height and support layer govern the script event.
Within one call, the two attempts share the last accepted sample at or
before the shorter endpoint. An obstruction on the common part rules out
both attempts. A stop between samples needs one more fit from the shared
pose, including the hull sweep in the exact pass. Both passes measure
distance from the original axle pose. Each pass discards its samples on
return. Nothing crosses a change of gear, arc or simulation tick.
`CheckArrivalClearance` covers both gears, an unobstructed centre, stops
on and between the 1 m estimate and 0.5 m exact grids, and a blocked approach.

The physics solver supplies every pose. The tracking geometry follows the
pure pursuit method. [Coulter, CMU-RI-TR-92-01](https://www.ri.cmu.edu/publication_view.html?pub_id=278)

On nearly straight runs, successive funnel vertices can be closer together
than the wheelbase. A wheeled vehicle aligned with the incoming lane tracks
its fixed axle along that lane through an intermediate vertex if extending
the lane by one wheelbase stays within the outgoing segment's lateral
tolerance. This avoids steering harder as the body centre passes a vertex.
The same geometry works in reverse. The driver still checks physical arrival
at the destination. The wheeled follower admission drives a narrow lane with
two closely spaced vertices in both gears and on both mirrored layouts.

A long vehicle can fit a quay marker side-on while its front wheels would
overhang the quay on a straight approach. Before departure the driver checks
support below each axle at the incoming heading. On a detour the planner
tries arrival headings around the outgoing leg, keeping the original
arrival disc, height and support. From a supported endpoint it traces a
straight exit from the bend, a constant-radius bend and a tangent lead-in
backwards. It fits all three forward from the resulting entry, including the
tyre widths and tracking clearance. Recast supplies the road to the entry.
Only arrival at the authored marker advances the mission. A local recovery
turn stops at the first fitted arc to preserve its entry heading.

For a long obstructed leg, the second sector search can double the cell and
tile sizes together if the chassis is at least six original cells wide.
Its margin covers one quarter of the leg on either side. The maximum number
of tiles at each scale limits the interior raster to 1,048,576 columns.
On 04D a 160-tile bypass around the ridge occupied 2.82 MB. Loading it
from the tile archive took 35 ms in one run, already longer than the 25 ms
simulation tick. Sector loading and baking remain part of the frame-budget work.

A walker checks each loaded foot along its braking distance. Each sample must
lie within suspension travel and the allowed grade of the previous sample.
This lets a foot cross a joint between road meshes or leave a slab for terrain.
At arrival the requested layer must bear weight. If other feet stand on a
different surface, the centre must also lie over the requested layer at foot
height. A test crosses two level slabs and stops at the same joint when the
second slab is 3 m lower. On populated 03N the `--runtime-deck-patrol` check
follows `r.unit.rb51.1` from its original start through all 24 legs in 7,556
ticks. The greatest measured horizontal miss at a marker is 0.957 m.

Sprung feet on a biped brace the body according to the measured support normal
and the distance from its centre of mass to the edge of its stance. For the
segmented 06N crawler, five pairs of independently loaded contact stations
provide thrust along each contact plane. The controller distributes a bounded
acceleration and yaw demand in proportion to the normal impulses, accounting
for support velocity and friction in both tangent directions. An unloaded
station contributes zero force. The body pose comes from the native simulation.
Wheeled machines and conventional tracks keep their respective drivetrains.

## Contract

`GroundBake` builds a sector in row order. Its scratch allocator, transformed
placement bounds and Detour mesh belong to the job. Advancing one tile releases
that tile's Recast buffers before returning to gameplay. Only a completed
sector can be queried. The synchronous tools use the same builder.

Ground patrols, squad orders and individual destinations share one
[ground queue turn](#preparing-navigation-for-the-first-visit) per game tick
in stable unit-ID order with round-robin turns. The body
brakes while waiting. [Temporary detours around traffic](#scheduling-a-traffic-detour)
use the same queue. The driver checks the completed sector against the
current body profile, requested area, traffic and moving surfaces
before the follower starts. Both a local hit and a pack hit consume the same
turn as building the tile. A save taken during
planning stores the grid, selected tile coordinates, cursor, obstacle
footprints and observed moving-surface bounds. Loading reconstructs the
completed prefix before resuming the simulation. The mesh and
native pointers stay out of the save.

When a mechanism moves during a sliced build, a completed route can still be
used if every polygon in its corridor clears the newly occupied space. The
check bounds the polygon and its detail vertices, allowing for body height,
chassis reach, slope and the raster border. A mechanism only carves the ground
mesh, so removing an old footprint cannot close a previously open route.
A partial path or a corridor intersecting a new footprint triggers a fresh
build. Whole-sector cache reuse still requires the original mechanism bounds.
The stacked-road regression closes a gate on the upper deck while the lower
road remains usable, then closes a second gate across the ground-level route.

On retail `01N`, the same 8752-tick on-foot portal crossing with live traffic
completed before and after this change. Across the vehicles sharing
`hway_02`, completed sector builds fell from 894 to 35. The cost recorded by
the builder for those jobs went from 8.23 s to 0.49 s in the two runs. These
figures measure navigation work over the crossing. Unit 42 still stalled
while steering towards marker 124 with its hull in contact with a road model.

With mission events and combat enabled in the Win32 client, `hway_02` completed
26 sector builds, down from 852 in the previous run. The player died on tick
8514 in both runs, about 83 m short of the portal. A later [client run](CampaignOpenings.md#ночной-портал-на-01n-и-сохранение-позиции)
reached the portal and loaded `07N` with the four cells filled by the test.

The small traffic car on this patrol uses the tracked controller with three
pairs of support pads. Isolated `--chassis-order=Peop.Attr.Car.Small` checks
from (930.228, 175.708, −701.318) reached targets on the same road in 299 and
367 ticks on opposing initial headings. The grounded placement query at the
patrol's stalled coordinates (938.164, 175.658, −692.739), with yaw 0.717
and support band 173–176 m, returned `NoSupport`. These isolated runs did
not reproduce the patrol's entry into that pose.

An individual destination whose bounding rectangle exceeds the tile budget
first selects the tiles crossed by the line between the endpoint tile centres,
plus one ring of neighbours. Exact corner crossings include both adjoining
edges. This line selects geometry to load. Detour still has to find a connected
walkable corridor and the controller still has to traverse it. A reachable
portal into an unloaded tile reports `UnknownCoverage`; another attempt can
widen the band within the same tile budget. A closed island inside the
represented area and exhaustion of the work budget have separate outcomes.
Only moving surfaces intersecting a selected tile or its bake border can
invalidate the in-progress sector.

For these orders, a tile with a contour exceeding 48 vertices keeps Recast's
triangles when their upper bound fits the configured polygon slots. The usual
convex merge repeatedly compares polygon pairs and dominated the port's cold
build. Both recipes keep the same walkable spans, body erosion, zero contour
deviation and layer checks. Their disk keys differ. The diagonal-quay regression
exercises both recipes across a tile boundary and checks the unsupported side.
The gate regression resumes a partial build after a moving door has opened and
verifies that the old sector is rejected before use.

Both recipes refine the height mesh the same way. At each insertion Recast
chooses the first sample with the largest error. For a sample inside several
triangles the smallest vertical error counts. One triangle at or below the
current best therefore rules that sample out. A hint from the previous pass
selects a current triangle to check first. Every potential winner still gets
the full scan in the original order. The hint table is local to one iteration
and never enters a save or a tile key. See the [Recast patch](../../../third_party/patches/README.md#recast-detail-sampling)
and [comparison with upstream](../../../src/movement_lab/RecastDetailAdmission.cpp).

`GroundNavMesh` owns one immutable, tiled Recast/Detour mesh for one body
profile and one shared `WorldDefinition`. `GroundPathSearch`
owns one sliced query and retains its mesh. The operations are bake, resolve an
endpoint, begin a path and advance a path by a bounded number of expansions.
No generic planner interface, crowd controller or second physics solver is added.

Geometry comes from the same decoded models, placement transforms and
`BuildTerrainMesh` used by physics. Every triangle influencing a tile's padded
bounds is rasterized, including unwalkable obstacle faces and geometry outside a
selected sector. Span layers preserve bridges. For kinematic placements
and resizing boxes, the bake carves the current physical bounds out of
affected spans. A changed footprint invalidates the cached sector.
Ground navigation excludes submerged support. Amphibious shoreline
transitions are handled by the vehicle controller.

Endpoint resolution first checks the actual capsule with
`PhysicsWorld::CheckPlacement` and the explicit support band/optional surface in
`SpawnRequest`. It enumerates nearby polygons, checks their height and bounded
horizontal projection, then checks the projected physical placement. An ambiguous
layer is rejected. Physics must use the same `WorldDefinition` pointer. Native
polygon references and physical surface IDs are process-local, not save identity.
The capsule COM minus its half-height is not the support height on a slope.
The caller's support interval must cover the center ray and the actual sphere
contact, which is higher by `r*(1/cos(slope)-cos(slope))+skin/cos(slope)`.
Voxel height tolerance is applied only to candidate navigation heights; physical
placement never expands the caller's original support interval.

For a pedestrian already standing at the foot of a ramp, the capsule may touch
the ramp uphill while the vertical ray through its centre still hits the road.
`ResolveWalkingDeparture` first tries the normal placement query. If the
support or polygon is missing, it uses the measured foot contact on that
surface within the capsule radius. The additional height allowance is limited
by the horizontal offset and the profile's maximum walkable grade. A fitted
capsule and a clear sweep from the live pose are required before using the
projected start. The controller walks to a displaced first corner. Spawn and
destination queries retain their own requested support and height bounds.

On the 03N station street, starting at `Init=2160.5 66.4 -2608.3 0 0` in
a local copy of the 1.12.0 placement pack reproduces the case. With
`--runtime-walk-to-centre=Inhabitants.Recruit.0` the original query reported
`NoSupport` on ramp 2051. The same route with the contact-based departure
reached the original briefing in 612 ticks. The analytical admission also
places an obstruction in front of a supported ramp contact and checks that
the blocked start is refused.

### Scheduling a traffic detour

Patrols and point orders share the ground bake queue. Each simulation step
advances one job. Traffic detours get one tile per turn. A driver holds the unit while
its job owns the incomplete mesh. The job captures the observed blockers
on this leg, including a small surface at the bumper. A rolling patrol
keeps this cut local to its first leg so later laps can use the whole road.
The full rolling course and direct approach queries can still call the
synchronous mesh builder. A single cold tile can exceed the step budget.

The footprint cut reserves half the smaller of cell size and cell height
along both local horizontal axes and above and below the body. On completion
the driver reads the current pose, goals and obstructions again. Compare
each corner's horizontal displacement, its change in height and the change
in top height with the original reservation. Comparing consecutive samples
instead could let a slow vehicle drift across the road.

If a blocker leaves its reservation, a complete path can still be used
when the bounds of all newly occupied obstacles miss every corridor polygon
expanded for the moving body and its support. A partial path cannot prove
this. Failed validation with traffic uses the ordinary occupied-route
retry limit. Changes in coverage or obstacle count require a fresh job.
The route checkpoint saves inputs and the cursor. Loading rebuilds the
completed prefix from those inputs before issuing another control tick.

### Reusing a traffic tile

The builder rasterizes the terrain and static geometry and marks the spans
occupied by vehicles and mechanisms. Each span is a floor in a column, so a bridge
and a road below it have distinct entries. A tile can reuse its Detour
data only when its scene, tile coordinates, cooking profile and all area
bytes match before erosion. The comparison uses the entire padded tile.
Even a very small translation can change a boundary cell. A job with
traffic cannot serve as a clear static sector.

The level's tile archive keeps the last 16 eligible results in memory.
Each slot holds up to 128 KiB of area bytes and tile data combined.
The cache copies the data before Detour attaches inter-tile links and
gives each new mesh a private copy. Oversized tiles and dense-contour
triangulation use the full build. Traffic tiles never enter the disk
archive or saves. The cache only saves work after rasterization. Cold
tiles can still exceed the fixed-step budget.

`TrafficOnTwoDecks` moves a roadblock between levels, shifts it within
a cell and across a raster boundary, then removes it. It compares the
mesh content hash, polygon count, route status, corridor and every
corner against a fresh build and queries the first mesh again. Run
`ground-navigation-admission` to repeat it. Set `RR2NW_PROFILE_ROUTES=1`
to see separate counts for disk reads and traffic reuse in the game log.
For a completed job, `time_ms` sums work over its slices and `max_tile_ms`
reports the most expensive tile. Neither measures the time spent waiting
for other drivers in the queue.

For the optional terrain comparison, pass the directory containing
the nine `Level.*` folders. The laboratory loads each height map directly.
It uses synthetic bodies and a rectangular obstacle. This isolates the
tile builder from buildings, mission scripts and live drivers.

```powershell
& "$build/src/movement_lab/RelWithDebInfo/rr2nw_ground_navigation_admission.exe" --traffic-terrain $retail
```

Each of the three profiles visits six sites and returns to the first.
At each site the test places a blocker across four tiles, repeats the
placement, moves it by 0.1 mm, rotates it, raises it by 15 m, then removes
it. A full bake precedes each test bake. The reports must agree on tile
counts, empty tiles, polygon counts, maximum polygons in one tile and a
hash of the Detour data. Native allocation counters must return to zero.

On the first Win32 run all 1134 comparisons passed. 420 reused at least
one traffic tile and 361 reused all four. Six sub-cell shifts changed the
mesh hash. In each case three tiles were reused and one rebuilt. The
table shows median milliseconds for the cases with four hits. Repeated
placements are deliberate, so these proportions do not estimate a live
mission's hit rate.

| Profile | Cell size (m) | Four hits | Full bake (ms) | With reuse (ms) |
|---|---:|---:|---:|---:|
| 0 · pedestrian | 0.125 | 109 | 24.03 | 10.26 |
| 1 · wheeled | 0.25 | 136 | 20.88 | 8.24 |
| 2 · tracked | 0.5 | 116 | 4.22 | 1.46 |

### Walking out of a parked vehicle's navigation footprint

The saved S22 sortie (`build/physics-admission/station-exit-20261128001151/save/rr2nw-startup.log`)
records a grounded player on surface 1490 whose centre
was 0.536 m inside the nearest edge of the parked vehicle's horizontal
outline. The original station fixture baked an empty road. A parked vehicle
cuts its outline out of Recast at every overlapping walking height, then
Recast removes an additional band for the pedestrian's radius. A person can
therefore stand beside a drum or under an overhang and have no polygon at
their feet.

If the usual departure fails beside such an outline, the planner queries
small patches outside its four faces, nearest first. The clearance comes
from the erosion radius and cell size used for that mesh. For each candidate
it first fits the walking body at successive points up to one radius apart
and sweeps between them. The patch covers at least one pedestrian radius
along the face, including when the normal start query uses a tighter snap.

If a corner obstructs that straight sweep, the planner drives a temporary
Jolt character toward the fitted endpoint. It uses the live gait, capsule,
velocity and collision substep. The preview has no proxy body, applies no
impulses and queries the other units at their current poses. Each substep
must retain walkable world support above water. The endpoint must match
the fitted height and the polygon's floor. All candidates share 1024 native
substeps. A stalled candidate gives way to the next one. The simulation
continues with normal walking input after planning.

The navigation admission covers an open shoulder, a side wall with an open
end and an enclosed platform. The retail 03N `--station-departure` regression
places both bodies at the recorded dismount, walks the passenger to the
previously failing position and settles the vehicle. It verifies that planning
preserves the physics snapshot, then issues a walking order. At this station
the available polygon is 2.07 m away and the pedestrian reaches it on surface
1490 in 18 ticks. The campaign sortie separately checks the scripted battle,
return and reward. Its dismount position can vary.

Full requires the requested final polygon and no native partial, node-limit or
buffer-limit detail flags. Partial preserves a reachable prefix; it never means
Arrived or physically Unreachable. Capacity, work budget, unsupported geometry,
invalid endpoint and incomplete sector coverage have explicit reasons. An
in-progress search is never finalized early as a successful route. Queries have
separate native query objects; endpoint queries cannot corrupt sliced work.

## Initial settings and hard limits

For a drive drum the raster uses the width and height of the prepared vehicle
hull. The single-cell climb allowance accounts for the rise of a continuous
incline within a voxel. The ledge filter compares opposite neighbours, which
can be two cell widths apart. Using the single-cell limit there disconnected
the two sides of the 1 m embankment on the ProjectS22 route. Positive clearance
in the mesh is provisional until the oriented vehicle actually traverses it.

An authored terrain transit point uses the terrain surface hit in the chosen
height band. Passing that point requires measured drive contact at both drums,
the requested vertical layer, and horizontal arrival within the waypoint disk.
Spawning a stationary vehicle still requires the full equilibrium check.
`GroundVehicleFollower` shares route progress and restore between wheeled,
tracked and two-drum vehicles. Tracks and drums can pivot before driving forward.
When a drum vehicle pivots near another unit, the motor reserves the part of
the turn it can enter before braking. It derives the clearance from measured
yaw speed, angular braking and the hull radius. The straight-road test puts
a light unit beside the rear drum: the roller starts turning, then stops
before displacing the neighbour. Linear commands retain their independent
front and rear clearance checks.
At a crest, the drum follower reduces commanded speed using the angle between
the chassis and its active contact normals, scaled by drum radius. It reads
the existing solver callbacks on each fixed tick. A sweep below a drum axle
checks the actual road face before classifying a triangle edge as a wall.

### Recovering a stalled tracked turn

A differential drive watches both distance to its waypoint and heading error
during a pivot. After the normal progress timeout, a nearly stationary
vehicle that still needs to turn can try one physical departure per waypoint.
It probes both gears along its current heading for up to one turning diameter.
If another unit occupies its turning circle, it looks for the nearest position
where the circle will clear. If the circle is already clear, it tries moving
at least half a wheelbase to shift the ground contacts before turning again.

The search sweeps the hull against obstacles, checks the loaded track lanes
against the road and tests the native collision shape against other units.
Sites are half a metre apart. The nearest reachable site wins, with ties
resolved toward the waypoint. The driver holds the selected gear under the
ordinary brakes and traffic interlock. At the site it checks the turning
circle at its actual pose and aims toward the waypoint before driving on.
The saved follower state includes the site, gear and progress. On a shelf
too short for either departure the route planner receives the original
stall. Only supported arrival at an authored waypoint advances the patrol.

### Articulated walkers and oncoming traffic

A short step inside a walker's turning footprint can use forward and lateral
traction together. The walker holds its heading and checks the deck beneath
each loaded foot over the braking distance. If the hull encounters a
wall before an authored marker, the local planner checks the current heading
and sixteen orientations relative to the wall. It can place an intermediate
turn site away from the wall. For each candidate the physics owner fits the
feet on the requested layer and sweeps the solid hull between the fitted
poses. Foot samples are at most half a metre apart along the planned movement.
The follower drives to the site, turns with traction from the loaded pads,
and steps into the original marker disk. Only physical arrival advances the
mission cursor.

[WalkerWallSearch](../../../src/navigation/WalkerWallApproach.cpp) first
checks whether the destination and the current wall justify a search.
Once queued, the walker holds position. Each fixed tick selects one waiting
route by tick number modulo queue length in unit ID order. That route can
test up to eight poses. Before fitting the feet for a pivot it sweeps the
hull along the proposed exit at the final yaw. This preview uses estimated
heights and can clip a rise that the walker can climb. A failed preview
defers that site. If this first pass finds no solution and deferred any
site, the planner repeats the full search without the preview. Both passes
require foot support and a hull sweep between successive fitted poses.
The time per test depends on the geometry.
An exhausted search releases the route to its normal corridor planner.

The optional `WAL1` route archive section records the starting position,
heading, wall normal, available retreat, heading index, marker inset, retreat
step, pass, sample index and last fitted pose when a sweep is pending. The original
waypoints stay in the route. The body profile supplies the turning radius
on load. `WalkerTurnNearWall` compares the result with an uninterrupted
search and restores before each sample for an accessible destination,
a low marker whose preview hits the floor, and a sealed destination.
Both reachable cases also drive the physical walker to the marker.

A body-centre `MoveTo` order can also require a lateral step. When the turn
would sweep into a wall or a neighbouring unit occupies the turning circle,
the walker holds its heading and steps toward the target on supported feet.
With room to turn, the driver keeps its normal approach and braking speed.
The admission runs a 15 m crossing between walls 2.7 m apart with both a
transit waypoint and a final destination. A separate case places a stationary
pedestrian beside the walker and limits the pedestrian's displacement to 2 cm.

A pedestrian whose destination is occupied can identify the blocking unit.
When that unit is following a chassis route, the pedestrian can move to the
side and wait for it to pass. The local search uses the current chassis
footprint and direction of travel. If the vehicle takes a new heading
before it clears the pedestrian and encounters it again, the pedestrian
checks for a new passing place with turn clearance. Candidate walking
segments use the pedestrian's full capsule, support height, slope, and
current deck. A passing place has its own
temporary progress and leaves the mission's next waypoint pending.

Before choosing a shoulder, `FindWalkerPassingPlace` checks whether
the driver can take the first step. A clear hull path can still pass
too close to a neighbour for the drive to engage. The planner sends
the proposed direction in body space to `PhysicsWorld::CanStartChassisTravel`.
Both planning and driving call `ChassisMotion::TravelClear`, which sweeps
the current compound shape with a 5 cm margin over 40 cm plus two
stopping distances. If that step is blocked, the search can try the
other side or an intermediate point. The check applies only at the
actual pose. The planner still fits the feet and checks the swept hull
along each segment.

`WalkerShoulderClearance` puts a third vehicle beside the preferred
exit, leaving a 25 mm gap. In both mirror cases the walker must pick
the clear side.

Two walkers that identify each other as blockers agree which chassis will
step aside. If only one driver sees the other, a pivoting chassis can still
need lateral clearance. Both must be stopped and the physics query must
find that neighbour in the area swept by the turning chassis. After a
driver accepts a passing place, the waiting vehicle watches that driver's
footprint and retries when it moves. The
planner projects both footprints onto the incoming lane and
checks the next original segments through the intersection. On 03N the first
straight leads directly to a right-angle turn. A berth that clears the
straight can cover the next marker. Each proposed side step keeps the
walker's heading, fits its feet to the deck, and sweeps its hull. The priority
walker waits during the step. The yielding walker can resume when the other
body has passed or its new course leads away. Unit IDs give the drivers a
stable evaluation order across a level reload.

### Cost of a shoulder search

The two shoulders at a given distance share the same approach along the
lane. For pedestrians and articulated walkers, test whether the destination
is allowed and try the direct path first. Fit the shared approach only
when the first legal destination needs it. Reuse success or failure for
the other side at this distance. The search keeps its original order
of destinations and still tries a bend before giving up on a side.

At the end of the ordinary search, count how many shoulders lie clear
of the priority vehicle's course. A wall can make one side unreachable
while a turn sweeps across the other. If fewer than two sides are clear,
continue sampling the course at the same spacing for up to one projected
length of the incoming vehicle or two strides of the yielding body,
whichever is longer. Only the first pair with **more** clear sides than
at the original limit gets a physical search. Stop there even if neither
path fits. A wall or a missing floor alone cannot extend the search.
Pedestrians have no priority course to test and keep their original range.

A walker may meet a different wall on the way back. On a stall, measure
the horizontal distance to the original marker. Keep this baseline across
replans. If the distance has decreased by more than the diagonal of the
walker's collision and suspension envelope, retain at most one prior
attempt before counting the new stall. This allows a fresh wall approach.
A changing detour waypoint, a sideways shuffle or returning to the same
distance cannot replenish the attempts. A fresh leg clears the baseline.
The existing route archive stores it in `bestDistance`. Wheeled vehicles
keep their wheelbase threshold.

For a walker, fit the first sample and the end of each leg from scratch.
At intermediate samples the planner supplies the last height and the
world-space up direction (`previousWalkerUp`). The request sets the new
heading. Select the ground layer again and skip the trial when the
support rays show a grade or the fit uses water.

An upright torso keeps zero tilt. Its trial height must agree with the
support estimate to within 0.1 mm. A passive chassis may tilt even on
a flat deck when the centre of mass is off centre. Resolve the previous
up direction in the new heading frame and check both spring moments and
vertical force using the usual equilibrium tolerances.

Recast every foot. Each must carry load on a horizontal face within
0.1 mm of the selected surface height. Check stability, runtime
suspension casts and occupancy. If the trial fails, solve for height
and tilt from scratch. The planner still sweeps the hull between
poses. No contacts are cached across samples or ticks.

`WalkerStepHeight` checks the upright case, a drop, a higher deck and
an occupied spot. `WalkerStepBalance` compares a passive chassis with
the full solution at two headings. It checks fewer casts on level ground,
rejects unbalanced moments and stale tilt after a turn, and requires
the same pose and cast count as a full fit on a 10% cross slope.
`WalkerPassingCorner` checks a two-leg path around a wall on either side.
`WalkerPassingBend` drives to the far side of a junction with left and
right turns. Removing the deck past the bend must block that manoeuvre.

### Rechecking a walker at the start of a patrol loop

A planned approach can include a one-time retreat and intermediate
turns. The repeated suffix starts at the original route marker. Once
the last marker wraps to that index, the walker faces a different leg.
The old `PlannedDestination` flag describes the original approach only.

At that boundary `GroundVehicleFollower` applies the normal departure
sweep for an authored leg. It waits for alignment and uses the current
attitude only when the height difference fits the suspension stroke.
A blocking wall returns control to the planner with its surface ID.
Other planned legs keep their existing checks. The cursor already saves
the current index, repeat state and pending departure check.

`WalkerChecksDeparture` exercises the distinction with the same marker
and wall. The follower accepts the initial planned leg. A follower
starting at the last marker wraps to that target and reports the wall
before driving into the strip excluded from the mesh.

### A walker patrol that doubles back

When the entrance and exit of a lane share a fork, an incoming walker
can trap the returning one before a shoulder becomes available.
`WalkerSpurExit` examines the ordered markers ahead of an articulated
chassis. It follows the axis of the first leg as long as the markers stay
within one turning radius of that line. Here the radius is the distance
from the centre to the furthest corner of the chassis bounds. A return
must cover more than a diameter back toward the fork and end within a
diameter along the axis, at the entrance height within marker tolerance.
The search respects the authored repeat boundary.

The preceding marker must lie outside that strip by at least another
radius. The outgoing leg must point away from the approach or form a
right angle with it. A simple bend traversed in both directions fails this
test. Waiting at that bend could obstruct both directions.

At each tick `WaitAtWalkerSpur` checks drivers on the same patrol before
any of them advance. The section is occupied from the first target after
the entrance through the return marker. On the approach, distance to the
entrance orders the queue, with unit ID breaking exact ties. A walker
leaves both turning radii, 0.35 m clearance and the larger of its own
turning radius and its stopping distance at the current speed. It uses
the usual hold command and keeps its pending marker. The next walker
can close the gap as the front one moves. No queue is stored in a save.
The restored course, cursor and physical states determine the next hold.

This rule applies to direct patrol legs. A detour, a vehicle giving way
and traffic on other routes still use the existing obstruction checks.
`WalkerSpurQueue` covers repeating and open patrols, a separate return
lane, an elevated return and a bend with no separate exit. The
[03N check](../../../tools/physics/check_walker_patrol.py) loads a queue
in a new process and checks each walker into the next lap in S22.

### Giving way before a bend

A tracked unit with forward and reverse drive can yield to a wheeled patrol
even when it has no lateral drive. When two chassis identify each other as
blockers, the drivers inspect the other vehicle's upcoming course, including
its turn. If the wheeled driver can steer onto a shoulder, it uses the
existing steering manoeuvre. A chassis without a side step can also drive
straight away from the obstruction until its whole footprint clears that
course. The other driver holds position during the manoeuvre.

The search samples the straight lane every 0.5 m within four diagonals of
the priority vehicle's footprint. Each step fits the running gear to the
support below it, limits changes of height and sweeps the solid hull. Two
consecutive clear samples provide room to brake inside the 0.25 m arrival
radius. The follower drives there using the ordinary ahead or reverse gear.
The temporary berth leaves the next mission waypoint pending.

The ground navigation admission covers both gears on an elevated road with
a turn. It also checks a road that continues straight through the proposed
waiting area and an upper deck that ends above a lower road.

### Backing a tracked vehicle into a passing place

Before fitting a straight or diagonal path, project the hull onto the
other driver's course in 0.5 m steps. The ground fit changes height
and tilt while preserving the requested horizontal position. The first
pair of consecutive clear samples gives the stopping point and room
to brake. If no such pair exists, skip the suspension solves for that
heading. For a candidate that clears the lane, check the ground layer,
placement, vertical step and swept hull at every step from the start.

When two tracked vehicles meet, estimate which has room to yield.
Follow the ground under the centre in a height band from the previous
sample. At the stopping point check for support under both tracks.
When only one estimate succeeds, try that driver first. Ties use the
existing unit ID order. If the full manoeuvre fails, try the other
driver even when its estimate failed. The estimate creates no motion
command or persistent state. Walkers keep their own sidestep rules.

`TrackedShoulderOnBridge` mirrors the meeting on an elevated road.
The narrow end has another road underneath it. At the wide end the
driver has to reach a supported berth. Adding a wall leaves the support
estimate positive but must prevent a route through the wall.

A long chassis can reach the parking disc with its nose still in the
oncoming lane. For a diagonal retreat, try the shallow 0.16 rad turn
before the shorter 0.32 rad turn. Keep the two smaller angles for
narrow approaches. Each candidate still needs support and swept hull
clearance along the entire manoeuvre.

On an initial reverse leg to a body-centre destination, project the
current centre onto the line from the start to the berth. Aim half a
wheelbase further along that line, capped at the berth. This corrects
cross-track error early enough to straighten before stopping. The
controller still measures arrival at the original destination. It uses
the existing start pose and cursor across save and load.

When the other driver parks, a tracked patrol waiting for that unit
can still have a suspended traffic search based on the earlier pose.
Discard that search at handover. If the bumper identified the same
unit as the only blocker, test the **actual** parked hull against the
priority course, including nearby turns. When clear, let the ordinary
driver try its pending marker with all road and traffic checks enabled.
Otherwise rebuild the detour with the current obstacle. Neither path
advances the script marker on behalf of the driver.

`TrackedRetreatOnDeck` exercises both directions on four deck widths.
It checks physical arrival and projects the stopped hull onto the
opposing lane. For campaign results see the
[city patrol comparison](Progress.md#разъезд-на-городских-эстакадах).

### Two stopped wheeled drivers

`TryEarlyPassage` runs when the first retry becomes due. Both drivers
must be waiting for their first detour, travelling below 0.15 m/s in the
horizontal plane and naming each other as both bumper obstruction and
current blocker. The blocker must still have the same body generation.
Neither driver may have a route ready or a tile job in progress.

The higher unit ID offers to pull over. If no manoeuvre fits, both
drivers keep their usual detour attempts. On success the priority driver
defers its search for at least one tick. This covers the case where both
drivers entered the same update with a retry due. The existing passing
state holds the lane while the other driver moves.

When the other vehicle parks during that first wait, the priority driver
still remembers the original bumper contact. Before requesting a detour,
a wheeled patrol checks the parked footprint against the approaching
lane and its bends. This check uses the final pose of the other wheeled
vehicle. The planned berth can differ from where it actually stopped.

The driver resumes the authored leg only for the same marker and body
generation, with a front obstruction and no other recorded blockers.
If the parked footprint still overlaps the course, the first retry remains
available. The regular controller checks support, steering and collisions
as it moves. All inputs to this decision already travel in the route
archive. [The 02N replay](../../../tools/physics/check_shared_patrol.py)
saves during parking and checks that both the waiting driver and its
follower move forward after loading.

A shoulder outside the original lane can still block the priority
driver when reversing or turning. If that driver exhausts its detours
against the parked car, it asks for a new berth from the current poses.
If the car is still parked and the driver remains blocked against it,
the car releases the agreement and retries its own order. This lets the
pair meet again from different positions. The normal route archive
already stores the temporary path, priority driver and pending marker.

### Wheeled queues at a reversing bend

A bypass can take a car around the far side of an ordinary patrol marker.
If the last transit segment turns at least 120° at that marker, the next
car can occupy the space the leader needs to back out. The route alone
does not reveal the bend. `TurnbackSpeedLimit` reads the active bypass up to
the first marker and the following patrol leg. Ignore a corner or exit
inside the arrival disc, a completed bypass and an approach from the exit
side. Holding a car on that side could close the lane.

Only active wheeled patrols on the same authored route take turns.
On the same leg, the nearer car leads. Equal distances use the lower
unit ID. A car already departing the marker takes precedence until its
centre clears the turning area. The area extends one minimum turn radius
and two body corner radii from the marker. The approaching driver slows
to a stop outside that area. Other drivers on that
leg brake behind a queued car if the previous forward sweep identified
it as their obstacle. An existing agreement to pull over takes precedence.

The runtime collects [approach speed limits](#braking-for-an-occupied-turn)
before updating controls. `Hold` preserves the path and refreshes
the progress timer. A stopped
queue therefore does not consume a detour retry. The path, current
obstruction, marker indices and world poses already round-trip in the
archive. There is no persistent reservation to expire or restore.

`QueueAtTurnback` mirrors the bypass, checks arrival and departure
priority, excludes distant and outgoing traffic and releases a driver
after a wait longer than the normal stall timeout. In
[the shared patrol replay](../../../tools/physics/check_shared_patrol.py)
the fourth driver waits through a reload while the first three move.
The long replay checks order at the next two markers and measures
each vehicle after a second save. The G0 client additionally requires
all four to clear marker 26 without parking. Use `--legacy-encounters`
to check the earlier two-berth and two-encounter fixtures on a control build.

### Merging after a detour

Two wheeled patrols approaching the same through marker may reach it
on different sides of a bypass. The ordinary forward hull sweep sees
the other body only once their paths overlap. The first vehicle may
already need to reverse across the approach to line up for the exit.

[QueueWheeledTurn](../../../src/runtime/LegacyPeopleMovement.cpp)
visits active wheeled patrols on a shared route. A driver can reserve
the approach during a detour and while leaving the marker it reached
by that detour. The other driver
must be approaching the same marker on the same leg or following the
leader into the marker it just passed. An agreement to pull over takes
precedence. Both the reversing bend and merge tests rank cars on one
leg by horizontal distance to the **authored** marker, then by unit ID.
The individually fitted turns can put that marker at different distances
for the two vehicles. Ranking by those would let both drivers yield.

Arrival resets the route retry counter. The completed `PlannedDestination`
identifies the handoff to the exit. The stop can belong to the authored
marker or to a fitted approach immediately before it. While a driver
rebuilds its path, the physical body still occupies space. Read the
leader's position, velocity, bounds and steering radius using its live
body handle even when the old path follower has been discarded.

[MergeSpeedLimit](../../../src/navigation/GroundVehicleFollower.cpp)
applies when the incoming and outgoing legs have a positive dot product
in the horizontal plane. A driver already across the marker plane stays
free to leave. The turning area extends one minimum steering radius of
the leader plus the two body corner radii around the marker.

A departing leader can reverse out of the circle towards the waiting
car. If the leader is still behind the exit plane, measure its distance
to the segment between the following car and the marker. Keep the lane
clear while this distance is within the turning radius plus body radii.
A wide bypass clear of that segment releases the queue. On the exit side,
check the leader's velocity towards the marker. If it would cover the
remaining gap to the circle during its response and braking distance,
keep the approach reserved. A stationary or departing car outside the
circle leaves the approach free.

[MergeAfterDetour](../../../src/movement_lab/WheeledPathFollowerAdmission.cpp)
mirrors the approach, checks reversing and lateral clearance, removes a
vehicle and drives both cars through the merge. It tests physical contact
each tick. [QueueAtTurnback](../../../src/movement_lab/GroundNavigationAdmission.cpp)
also checks that an offset in a fitted turn cannot invert priority.

Use `--merge-replay` with [the shared patrol replay](../../../tools/physics/check_shared_patrol.py)
to reload the 02N queue during a reversing turn. It compares the wait
and motion samples from the same 100 ticks in separate processes. The
original run must also show continuous waiting. Add `--merge-client`
to run the 8400-tick 02N audit in the game. The leader must replan
during the hold and both wagons must proceed past the climb. When
`RR2NW_ROUTE_TRACE` selects the route, log each tick of the turn hold.
The usual 20-tick driving samples would miss a one-tick release.

### Braking for an occupied turn

A queue for a shared marker or a reversing bend uses the same speed
limit. A binary test against current stopping distance can alternate
between braking and full throttle as the tyres slow. Instead, measure
the remaining horizontal distance to the turning area on each tick.

* Above `brakingGap` (0.35 m), subtract `stopGap` (0.05 m) to get
  distance `d`. Cap the requested speed at `sqrt((aT)² + 2ad) − aT`.
  This allows one wheel response interval `T` before braking at `a`,
  the lower of the chassis brake rating and 3 m/s². Skip the limit
  if it already permits the normal cruising speed.
* Inside `brakingGap` the driver holds the brake. The two margins
  leave room to stop without requiring the centre to settle exactly
  on the boundary.
* Use the lowest limit across all conflicting vehicles. Apply it in
  either gear, keeping steering, tyre support and hull sweeps active
  during the approach. Only a stopped queue propagates the hold to a
  following driver that has detected it in the same lane.

The runtime derives the limits from route and chassis state, including
after a reload. No timer or persistent queue is needed.
`ApproachOccupiedTurn` checks the command at every tick on mirrored
approaches, holds longer than the stall timeout, exercises a returning
leader on the exit side and requires arrival once the leader is gone.

### Reversing out of a narrow lane

When a wheeled driver meets oncoming traffic, it first tries a short turn
or a straight move to a shoulder. If both fail, it traces the fixed axle
backwards and checks for a turning place at wheelbase intervals. The search
extends over four diagonals of the priority vehicle's footprint, the same
distance used to inspect its upcoming route. Starting at the farthest
supported station, the driver tests a reversing turn on each side. The
wheel fits and hull sweeps must succeed throughout both legs.

For a parking arc, the axle can stop anywhere in its 0.25 m arrival
disc. At the planned heading, the planner adds this radius to the
0.15 m separation on each axis of every lane segment. Before letting
traffic through, the driver checks the actual parked hull and heading
with the original 0.15 m separation. `OncomingWheeledTraffic` checks
the near edge of the disc on offset courses and the final parked pose.

A wheeled driver reserves a lane for a reverse that takes the body
centre beyond its initial turning envelope. The radius is the distance
from the centre to the farthest corner of the bounds. For shorter
single moves the usual hull sweeps and braking apply. Otherwise a small
adjustment near the entrance can stop an entire queue.

A straight or a turn can each be the entire manoeuvre. For a turn,
expand the body radius by the sagitta of the arc between the two centre
positions. The centre rotates about the same point as the fixed axle
and the arc spans less than half a circle. Approaching drivers account
for braking distance and leave enough room for the priority vehicle
to exit. The height intervals must overlap, so traffic on another deck
can continue.

A single reverse releases the lane when the car parks. The next
driver can then approach and negotiate another berth. A two-leg
retreat still holds the narrow lane until the priority vehicle passes.
The parked body remains an obstacle in both cases.

On the final turn, the driver brakes as soon as its actual footprint
clears the priority course on supported wheels. Once it stops, the
oncoming vehicle can pass. A wheeled patrol may already be detouring around
the old footprint. It can discard that approach if the same neighbour has
parked for the same leg and the original marker lies ahead within steering
lock. The driver casts its hull and tyres toward the marker with 0.25 m
clearance, first at its current heading and then aligned with the road.
Both casts use the same chord in the chassis plane. The rear axle can
swing into the gap as the body lines up. The driver also checks the road
under the current wheel tracks. Each loaded tyre must reach the expected
rise within the marker's vertical tolerance. If the marker specifies
a surface or terrain, the surface at the projected contact has to match.
On stacked roads the lower lane may be clear all the way under the goal.
In that case the existing detour must survive. Swimming provides no wheel
support for this shortcut. The first check runs on parking.
If there was too little room to turn, the original manoeuvre remains in
force. The next opportunity is the end of a straight retreat or pull-forward.
The driver retains the mission leg and any other known obstacles. This
pair of sweeps tests a shortcut. Actual steering, traction and braking
still run every tick and can encounter new obstructions.
After its rear clears the waiting vehicle,
both drivers continue their original orders. A saved passing manoeuvre
uses the normal follower path, cursor and traffic owner to reconstruct
the lane after loading.

The navigation admission runs this manoeuvre with a shoulder on either
side of a raised road. It checks an approaching vehicle, a departing one
and a vehicle on the road underneath. `PassingOnStackedRoads` repeats
the approach on each of two decks 10 m apart at grades of −20%, 0% and
+20%. It checks a height mismatch and a surface mismatch independently,
then drives to the marker on the current deck and checks the stop again
after 40 ticks.

`RejoinAfterRetreat` places a wide vehicle on either side, facing either way,
and a third vehicle behind the driver. It checks that the retreat is kept
when the turn is still obstructed, then drives to the original marker and
checks for contact with other units after every step. A missing section of
road in either direction must prevent the shortcut. `RearAxleAtExit`
checks both turns past a narrow post. A wide rear axle on the outside
needs more space after steering. Moving the post out by 0.5 m must let
the vehicle take the shortcut.

### Soldier and walker navigation mesh settings

| Setting | Soldier | Walker |
|---|---:|---:|
| Source radius / full height | .35 / 2.10 m | 1.95 / 6.00 m |
| Cell width / height | .125 / .05 m | .25 / .05 m |
| Padded radius voxels | 3 (.375 m) | 8 (2 m) |
| Padded height voxels | 43 (2.15 m) | 121 (6.05 m) |
| Step-up voxels / slope | 6 / 40 degrees | 11 / 35 degrees |
| Tile / border | 64 m / 6 cells | 64 m / 11 cells |

The .001 m physical padding is included before rounding. Contour simplification
starts at zero; tiny regions are not silently deleted. Voxel erosion can exclude
a physically possible narrow route. Refinement requires evidence, not collider
shrinkage. Step-down is not a declared maximum fall height: Recast's symmetric
climb edges still require a later physical descent test.

The first RelWithDebInfo run passed the allocator proof (236 checks, 48 failed
bakes, 47 failed queries and 36 reclaimed native orphan blocks). Its geometry
matrix passed the soldier cases but exposed a coarse walker bake: `.5 m` cells
made the valid 30-degree ramp Partial. `rcFilterLedgeSpans` compares maximum
minus minimum accessible neighbour height; `2*.5*tan(30)=.57735 m` already exceeds
the unchanged `.55 m` step before height quantization. Walker cells are therefore
refined to `.25 m`: even at its 35-degree limit, `.3501 m + 2*.05 m < .55 m`.
The original 30-degree geometry and expected Full result remain unchanged; the
coarse Partial case is retained as a diagnostic regression, with actual ledge
filter counts, and a 34-degree case is added. The complete analytical matrix
then passed 378 checks with 32-bit native references, including both slopes.
The Win32 build also passes the allocator and geometry checks with 64-bit polygon references.

One tile is built at a time. Recast/Detour allocations have real pre-allocation
budgets: 64 MiB scratch, 64 MiB aggregate resident mesh data, and 8 MiB aggregate
query storage per process; caller limits may lower them. Allocation bookkeeping
is included. Hooks are installed once, remain valid for all mesh/query lifetimes,
and reject native allocations outside an admitted operation. This subsystem
exclusively owns Recast/Detour allocation in its process: there must be no earlier
live native allocations or other custom hooks. The existing tiny admission is a
separate executable. Each allocation has an aligned accounting header; freeing
is constant time. No callback retains a stack budget after its allocations are
freed. API objects are used on one simulation thread.
Pinned Recast vector growth and Detour node-pool constructors dereference failed
allocations, so these callbacks throw a controlled C++ budget exception instead
of returning null. Generated MSVC projects enable synchronous C++ unwinding for
both libraries in all configurations; no C/noexcept boundary intervenes. An
intrusive per-budget list reclaims constructor/local orphan blocks only after
legitimate owners unwind. `dtNavMesh::init` is specifically guarded before it
owns a valid initialized tile array, because its destructor cannot handle a
failed array initialization. The standalone `--allocator-proof` cap sweep must
pass first, with every live byte/block counter restored after every failure.
Terrain vertex/index vectors and query result buffers are charged before their
allocations as well; input `WorldDefinition` storage is borrowed, never copied.

Additional work limits bound tiles, input triangle visits, spans, polygons and
search expansions. Default query limits: 16,384 nodes, 4,096 corridor/corner
entries, 256 expansions per advance, 65,536 total expansions. Native references
use the pinned library's `RECASTNAVIGATION_DT_POLYREF64` option, propagated by
the Detour target. A compile-time check requires an 8-byte `dtPolyRef`; the
process remains Win32 with 4-byte pointers. One mesh can hold at most
8,192 tiles and 4,096 polygons/tile (hard limits), with the same
64 MiB resident limit. Larger reference capacity does not authorize a larger
allocation budget. Native vertex indices still require fewer than 65,535
vertices/tile. Public endpoint references are checked for native validity and
point membership; JSONL references are decimal strings to preserve every bit.
The local vertical range must fit 8,191 height cells before rasterization; it is
never allowed to clamp silently. Geometry and result buffers also have explicit
size limits. Overflow fails the whole bake/query, not an individual omitted tile.

The first fixed retail run established why the previous 32-bit reference layout
was insufficient: tile `(11,42)` contained 599 polygons and 739 vertices, above
the 512-poly cap imposed by 8,192 tiles plus the required 10 salt bits. That tile
had two overlapping placements, 390 rasterized triangles, 584,445 raw spans,
512,419 compact spans and 33 contours (773 simplified/14,068 raw vertices).
The bake's scratch peak was 11,816,531 bytes and resident usage at failure was
542,756 bytes. The new 4,096-poly cap is a bounded initial allowance with over
six times that measured count; it is not an established full-Level maximum.
The accepted change uses native 64-bit references, leaving the tile grid, cell
sizes, sector and zero contour simplification unchanged. It avoids inventing a
smaller world tile capacity or approximating contour geometry to fit reference
bits. Native reference width, elapsed bake time and memory are reported again;
the next run must measure their actual cost. Evidence:
`build/physics-admission/retail-nav-tile-diagnostic.{log,jsonl}`.

## Admission order

1. Analytical fixtures: floor and tile seam, capsule-width/headroom thresholds,
   slope and step limits, disconnected islands, bridge layers, occupied and
   invalid endpoints, identity mismatch, real allocation/node/path/work limits,
   deterministic repeated query and allocation release. Expected geometry is
   defined independently of Detour.
2. Fixed Level.03N sector X[640,896], Z[-2432,-2176], 16 tiles. Keep every
   influencing triangle. Positive pairs are fixed portions of the accepted
   `retail-source-capsules-06` wall approaches; do not reselect after failure.
   Print source/instanced/rasterized counts, settings, tile statistics, time,
   memory, coverage and native result flags. Check legacy state unchanged.
3. After sector acceptance: a separate physical corridor follower with fixed-tick
   motion/support/collision, braking and arrival assertions on fixed routes.
   Bake/query PASS does not complete this gate.
4. Then full03N bake with measured time/peak memory and repeated queries; it
   cannot establish full-world physical reachability. The 5120 m square
   terrain contains 524,288 triangles. The collision export has 115 shared models,
   6,527 placements, 12,899 shared triangles and 379,452 instanced triangles.
   The exporter reads the polygon prefix of each retail body. The subsequent
   three-point records define clipping planes. The fixed wall tests identify
   their original triangles by the three world vertices and winding in placement 0.
   Soldier full bake touches about 1.76 billion
   padded columns, so current settings are not a proved performance choice.

Delivery limits remain additional physics+navigation peak <=256 MiB and at least
512 MiB free x86 virtual address space, including fragmentation checks. They
require process measurements; allocator limits alone do not certify them.

References: pinned Recast `b4554541b658630816dba41466eb1cefb624519e`,
`RecastDemo/Source/Sample_TileMesh.cpp` (border and voxel conversion),
`Detour/Source/DetourNavMesh.cpp` (reference bit limits), and
`Detour/Source/DetourNavMeshQuery.cpp` (sliced-query and result semantics).

## Physical following

One `GroundCharacterFollower` controls one generation of a character in the
given world. The controller borrows the world and mesh for its lifetime.
Begin takes a monotonically increasing command number, target XZ and physical
support band, with an optional required surface. It obtains the live body
profile and resolves its own endpoints, so callers cannot substitute a route
for a smaller unit or edit its corners. Each fixed tick advances the private
search by at most 256 expansions. A full path drives the physics controller.
Partial and rejected searches stop the unit and expose their status.

Steering approaches each corner at a speed bounded by the available braking
distance. Arrival requires proximity in XZ, measured speed below the profile
threshold and native ground contact inside the requested band. Explicit
surface requests also check the support ID. Two seconds without measurable
progress stop the drive. The caller can retry the same command up to three
times within ten seconds. Grounded progress one body width past the blockage
ends recovery. World restore invalidates the old handle.

On the fixed 03N sector the soldier followed 7 m in 90 ticks and reached
0.011 m goal error. The walker followed 12 m in 86 ticks and reached
0.028 m error. These two approaches are straight. A second route for each
profile crosses the plane of an imported 20 m wall on placement 0. The direct
segment intersects the wall at X709.619228 and both profiles reject placement
there. The measured trajectories passed the west end at X707.568371 and
X705.896219, leaving 0.082 m soldier and 0.154 m walker capsule clearance.
They travelled 28.35 m in 346 ticks and 28.95 m in 218 ticks respectively,
on the witnessed 61.25 m floor. All four trajectories repeated exactly after
restore. CSV and JSONL label the routes `approach` and `wall_detour`.
A separate constructed scene tests stalling and recovery after removing a unit.

Run `rr2nw_retail_ground_navigation_admission.exe <Level.03N> <report.jsonl> <ticks.csv>`
to reproduce the physical routes. Omit the CSV for bake/query only. Add
`--full` after the CSV to measure one 6,400-tile bake per profile, repeating
the fixed query on each mesh. This run retains the process memory limits.

## Dense retail geometry and clearance

The full 03N soldier run stopped at tile (40,18). Its 64 m square contained
4,746 polygons, 6,186 vertices and 725,587 compact spans before adding the tile.
At refusal the mesh used 44,475,244 resident bytes. The full map and the second
profile were not completed. The original report is
`build/physics-admission/full03-20261122-211838/report.jsonl`.

Run the retail admission with `<Level.03N> <report.jsonl> --dense` to bake
that same square as four 32 m tiles with the original voxel size, erosion and
contours. The soldier produced 4,696 polygons (largest tile 1,653) and used
714,772 resident bytes. The walker produced 1,055 polygons (largest tile 444)
and used 160,616 bytes. Per-profile content hashes matched on both bakes.
This measures geometry construction only. The existing 16-tile sector still
exercises physical following.

Detour indexes a resident tile slot independently of its world coordinates.
Each sector now allocates exactly enough slots for its rectangle. World tile
indices along each axis remain bounded by 8,192. A 32 m grid over 03N has
25,600 possible tiles. Routes across unloaded sectors still need a world-level
planner and bounded loading. A query outside the resident rectangle returns
`UnknownCoverage`.

For a partial path between two resident endpoints, the exhausted Detour node
pool identifies the polygons reachable from the start. The result reports
`UnknownCoverage` if one of those polygons has a portal into an unloaded tile.
An isolated component can instead return a definitive partial route before
the entire level is resident. The test uses two corridors with an optional
connection beyond the sector and repeats the query with the missing tile loaded.

An isolated 64 m tile experiment allowed one cell of contour deviation and
included that allowance in the erosion radius. It reduced the dense soldier
tile to 633 polygons and the walker tile to 175. In an independent 30-degree
passage test, the smallest tested widths returning Full increased from 1.30
to 1.70 m for the soldier and from 4.90 to 5.40 m for the walker. These are
samples, not exact width thresholds. The production recipe keeps zero contour
deviation. The analytical suite checks direct physics placement and route
classification in wide and sub-diameter passages at that angle for both units.

### Local detail for narrow passages

Physics can drive the original .70 m soldier through a .76 m opening and the
3.90 m walker through a 4.10 m opening. The regular meshes return Partial in
these straight fixtures. A follower can now use a prebuilt local mesh for the
same world and capsule. It starts a new bounded search when the base mesh
omits an endpoint, lacks coverage or returns Partial. It resolves both endpoints
again from the live body and original target. The command number and recovery
deadline remain the same. No mesh is built during a simulation tick.

The analytical run reached both destinations across a 10 m route on native
ground contact. Detail used 4 m tiles, .01 m soldier cells and .03125 m walker
cells. The same profiles stayed at the start for .65 m and 3.85 m openings.
The caller currently supplies the detail mesh. Automatic detection and loading
of such passages across a retail level remain open.

The pinned Recast erosion distance and doubled-radius threshold are 8-bit.
The adapter rejects erosion radii above 127 cells before baking. This also
protects coarse-grid callers with oversized bodies. It prevents native integer
wraparound from admitting a corridor too narrow for the capsule.

### Long chassis approach queries

`GroundApproach` returns the complete corner list to a supported point on the
requested arrival ring. The departure layer comes from the live vehicle.
For the arrival ring, sample the support below the destination first. Its
support band covers the body footprint. Expand the band by the ring radius
times the tangent of the unit's slope limit. Reject a ring sample whose
support lies below this band, even if navigation can reach the lower road.
This also works when the destination is the centre of a parked vehicle above
its floor.
If a 64-tile region cuts off a detour, the query tries a wider corridor at
the original 0.25 m resolution with up to 128 tiles. A longer leg can use
0.5 m cells if the vehicle is at least three of those cells wide. Each bake
retains its memory and triangle visit limits. A dense resident mesh can
request a larger Detour node pool within the same query memory and work limits.

The night spaceport has stacked surfaces along the briefing flyover. At
(3700.619, −3220.102) a request for Y = 173.25 previously returned a path
ending at Y = 32.66. From the car's road position after leaving the parking
area, the upper query now reports `NoPolygon`. The lower query at the same
X/Z returns 23 corners. Reproduce the two-level check from the mission car
on its parking spot with `--runtime-spaceport-layers` on Level.01N and the
campaign placement pack. It checks the next stretch of the flyover, where
the ground lies at 32.50 m and the upper surface at 111.75 m. The check
requires a route to the lower road and rejects a lower endpoint for the upper
request. These checks measure the route returned by the planner.

On the coarse chassis retry, a long leg may use up to 256 tiles along its
selected strip. The bounding rectangle does not set the allocation. The
same selection applies to point orders and approach queries. The original
fine search, per-bake memory limits and triangle visit limits still apply.
The spaceport check also asks the parked car for the terrain approach to the
terminal portal. The previous strip cut off the exit from the lot. The new
strip selected 190 tiles, loaded 180 and occupied 7,232,920 bytes. The path
had 39 corners and ended at Y = 12.5, eight metres from the objective.

The ground driver samples the road ahead of the leading axle before a crest.
Wheeled vehicles and belt drives use the same curvature and braking-distance
calculation. In two 01N ridge drives starting at (4224, 117.5, −3456), the
issued car previously had no loaded stations for 48 and 26 ticks. The new
driver recorded 10 and 0 at the same starts and goals. The trips took 1,002
and 1,202 ticks, up from 616 and 684. Both cars stopped within 0.5 m of
the goal and held position for another 160 ticks. On short,
unmarked legs close to a belt drive's rear axis, the driver also compares
reverse travel time with the time to turn and drive forward. The narrow-deck
test requires it to back straight along the deck and stop on the original surface.

The reference and retail fleet courses (`--fleet-reference=32` and
`--fleet-mobility=6301`) returned the same result for each of the 1,780
matched runs before and after the change. Across 01D, 01N, 02D, 02N, 03N,
04D, 05D, 06N and 07N, 1,594 runs passed in both builds. The other 186
include refused starts, unsupported steering envelopes and incomplete drives.

Run `--runtime-s25-approach` on Level.03N with the campaign placement pack
to query both original issued jeeps against all three live patrol positions.
The check reads the six endpoints from the world. It requires each path
to reach the target radius on the upper level. Physical driving and collision
recovery use separate tests.

An individual `MoveTo` also selects tiles along its current physical leg.
If traffic blocks a long leg, the driver carves the observed footprint and
includes neighbouring streets at the original resolution. When the bounding
rectangle exceeds the tile budget, the rebuild uses the selected corridor
instead of allocating the rectangle. A query that exhausts its node pool
can retry using the resident polygon count within the existing limits.

On populated 03N, the Win32 client walked to the Marauders' recruiter in
1,616 ticks. One order sent the guide jeep from the lower street to a point
425 m away on the upper level. Its bumper encountered a parked vehicle. The
driver backed up 4.5 m and followed a new route with 35 vertices. It arrived
after 5,828 ticks and stayed inside the 6 m radius for another 40 ticks.
Final horizontal error was 5.379 m. Reproduce with the client command above
and `--check-unit-order "m.unit.ms25.jp00 3193.58 75 -2590.23 6"`.
The populated runtime check `03N-jeep-arena-traffic` originally measured
5.289 m after 5,816 ticks. On both `7c0add69` and `0b8a866e` the initial
search returned `UnknownCoverage` before the jeep could depart. See
[the current measurements](Progress.md#габариты-шасси-и-проезд-к-арене).

### Chassis width on a retry

A connected part of the road can touch the search boundary even if the
missing link is inside it. On 03N, growing the final search to 242 tiles
at 0.25 m still left the goal on a separate island. The jeep's wheel
envelope extends 2.055 m either side of centre at full steering lock.
Rounding up to nine 0.25 m cells consumes 2.25 m on each side.

`RefineChassisGrid` keeps the tile size T, the physical footprint and the
existing tile and allocation limits. Given the larger lateral extent plus
1 mm of clearance R and the original pitch C, Recast needs N = ceil(R / C)
cells per side. Fit up to floor(T × N / R) columns into the tile and
divide T by that integer for the retry. The column count can grow by at
most one eighth and the pitch stays at or above the baker's 1 cm minimum.
This bounds the extra raster work per tile. For a 32 m tile and the jeep,
the change from 128 to 140 columns brings nine cells to 2.057 m.
Cell size is already part of the tile cache key and pending job snapshot.

The initial search retains its original grid. `GroundApproach` refines
the wider retry after incomplete coverage. Chassis orders and patrols
refine detours on the fine grid, including the route around traffic.
The long-distance fallback still doubles the original pitch. Resolution
and raster alignment can still close a physically usable passage.

### First detour on a long patrol leg

On a first stall, wheels and tracks with no other unit at the bumper,
no remembered blocker and no traffic footprints brake and request a
route on the next physics tick. A later stall or an occupied lane keeps
the 40-tick wait. Walkers retain their existing wall and yielding rules.

A single patrol leg can exceed the rectangular tile budget. Build the
usual sparse band first. For the first unobstructed chassis detour
without a retreat, try its intersection with the convex hull of the two
endpoint tiles. Every straight segment between points in those tiles
lies inside this hull. A bent road can leave it.

`GroundTileSpan` tests the two grid axes and the normal to the line
between tile centres. With the first centre at the origin, the second
at (dx, dz) and a candidate tile at (x, z), the last test is
|dx z − dz x| ≤ |dx| + |dz| in tile units. Both half-widths contribute.
Closed intervals keep tiles touching at a corner. Filtering preserves
the original order, raster pitch, footprint and tile budget.

At completion, recheck the live pose and test coverage of the original
band first. A failed endpoint or incomplete search in the smaller set
queues the entire band before spending a retry. A wider bake can repeat
work. Its selected tiles already identify its coverage in the movement
archive, so no new saved flag is necessary. These chassis requests still
receive one tile per turn regardless of cache hits. Point orders, occupied
corridors and whole drum courses retain their existing coverage.

### Predicting traffic while turning

The controller checks the complete wheel travel against other units before
applying traction. A sweep of just the current tyres reported 3.29 m of
free road in the failed turn even as the drive withheld traction. For a
wheeled chassis, `ChassisHullClearance` now casts the same compound shape
against units with at least the controller's 5 cm margin. The other cast
tests the hull and individual tyre cylinders against the level. This keeps
the suspension envelope out of kerb and ramp contacts. Both casts report
to the same closest-hit collector, including for hypothetical steering poses.

The analytical fixtures in `GroundNavigationAdmission.cpp` exercise
two gate widths across a tile seam for wheeled and tracked chassis.
They also compare predicted clearance with permission to start driving
on both sides of a parked vehicle and verify that reversing stays possible.

## Walking and swimming between banks

Dry ground includes a load-bearing face flush with the waterline. The driver
and the pedestrian compare the measured floor with the water plane using the
physics contact skin (1 mm). This covers the precision of contact queries on
level terrain. For example, the soles of a stationary robot on the 50 m plain
of 03N reported 49.999985 m. At the same X/Z the original terrain is 50 m
and the waterline is 50 m.

For dry profiles the tile builder clips a triangle crossing the shoreline at
the same threshold before rasterization. The submerged portion still occupies
space but cannot support a path. This distinguishes a shallow bed from a dry
road when both quantize to the same Recast height. A changed tile key triggers
a fresh bake for the affected profiles. The admission tests exercise walking
and driving at zero depth, a 2 cm flooded road, and a chassis explicitly
capable of driving on the bed of a deeper channel.

A character with the retail swimming capability can use one Detour corridor
across land and surface water. Each terrain triangle is clipped at the height
of the swimmer's feet. The submerged part contributes a flat navigation face
at that height. Dry terrain, structures, headroom, capsule erosion and moving
obstacles go through the existing Recast pipeline. The height comes from the
physics controller's waterline, reference point, immersion threshold and
capsule dimensions. No collision body is added. The tile archive distinguishes
walking and swimming profiles and the depth they require.

A new order issued afloat locates a swimming polygon and sweeps the actual
capsule to its projected starting point. The follower uses its swimming speed
and acceleration in water and vertical input to recover the surface after a
fall. At a walkable bank the motor projects the requested swimming velocity
onto the measured support plane when the input points into it. A destination
on land still requires physical support in the requested height band.

`ground-navigation-admission` checks both banks of a channel, a turn around
an obstacle rising through the surface, a new order issued while swimming, a low ceiling and
the refusal of the same crossing for a non-swimmer. A separate character
approaches a bank with a 1.5:1 grade at 1 m/s. Before the motor correction it
stayed at the waterline under continuous input. The corrected motor takes it
onto dry terrain with a measured support contact.

On populated 05D the original Win32 client reached `Civilians.Recruit.0`
from the original player start in 2,413 ticks. Physics reported swimming
for 1,054 ticks. The centre presented ProjectA30. One point order sent its
surface turtle 25.2 m from its spawn. It arrived after 236 ticks and remained
within the 1 m radius for 40 more ticks. Final horizontal error was 0.762 m.
Use the standard campaign placement pack with the following client arguments.

```text
--start-level Level.05D --new-movement --skip-level-briefing --walk-to-centre-smoke Civilians.Recruit.0 --check-unit-order "r.unit.ma30.tr02 1544.8 37.5 -1551.2 1"
```

## Medium city walker

The baseline meshes of `sk.htk.robot.medium` and `sk.taxi.robot.medium`
have the same two soles. Parts 7 and 19 are the outer shoes. Parts 29–32
form the remaining contact surface on both feet. The chassis uses its
existing sprung supports and the common articulated foot drive. A sole
touching terrain that already supports a loaded foot preserves the driver's
straight heading. The body still responds to external contacts.
[Model projections](../../geometry-atlas/plates/sk.taxi.robot.medium.png)

The 24 m incline selected by seed `20261205` on 01D and 01N is the same
geometry in daylight and at night. The largest lateral excursion of the
stock People walker under straight input was 3.83 m with belt drive,
3.52 m with articulated drive alone and 0.47 m with the soles identified.
With the path follower it was 0.28 m. The drivable Taxi version measured
0.48 m and 0.28 m respectively. On a second incline (01D, seed `7439`)
both versions stayed below 0.38 m in either mode. Across all nine maps
16 of 886 powered runs changed from leaving the lane to passing. The
remaining outcomes matched the previous survey. Of the 61 failures, 26
were refused spawns, 13 timeouts, 10 stalled controllers, six lane
departures, four vessels aground at the stop and two missed stops.

In the Win32 client with the campaign placement pack, use the following
arguments for orders to actors already present at level start. The goal Y
is the surveyed ground elevation. Each actor held the destination for 40
additional ticks after arrival.

| Level | Client arguments | Arrival tick | Final horizontal error |
| --- | --- | ---: | ---: |
| Day | `--start-level Level.01D --check-unit-order "Rbt_Patrol.06 3370 32.5 -4195 2"` | 218 | 1.852 m |
| Night | `--start-level Level.01N --check-unit-order "Rbt_Patrol.04 2400.45 108.75 -3998.36 2"` | 256 | 1.851 m |

## Walking pace on grades and access to recruitment centres

The dry character motor takes its requested speed along the supporting
surface. It retains the compass direction of the input and gets the slope
from the face under the capsule. Adjacent bodies can contribute to Jolt's
averaged contact normal, so that average cannot define the walking plane.
The motor consumes the vertical part of a walking step once the solver
has advanced the position. A jump keeps its own vertical velocity.

On a grade rising 1.5 m per horizontal metre, two seconds of 4 m/s uphill
input previously covered 1.11 m horizontally and gained 1.66 m in height.
The corrected controller covers 4.41 m horizontally and gains 6.61 m.
`physics-world-admission` also checks stopping, descending in contact
and jumping from this slope.

The campaign test driver first asks for an approach within the recruitment
trigger's actual radius. If the ground search cannot resolve the interior,
it uses the mission's exterior ejection point to approach the doorway.
Ordinary player controls cover the route and the final metres. The centre's
admission counter and the project in the player's journal verify entry.

Starting a fresh offscreen Win32 process at the original player spawn for
each row, with the campaign placement pack and `--new-movement
--skip-level-briefing`, produced the following results. Use
`--start-level Level.<map> --walk-to-centre-smoke <centre>` to reproduce.

| Map | Centre | Project received | Walking and swimming ticks | Of which swimming |
| --- | --- | --- | ---: | ---: |
| 01D | `Recruit.Robots` | `Robot_01` | 2,141 | 0 |
| 03N | `Marauders.Recruit.0` | `ProjectS25` | 1,609 | 0 |
| 05D | `Civilians.Recruit.0` | `ProjectA30` | 2,050 | 1,196 |

## Straight travel on small articulated feet

The city's small robot uses two narrow triangular soles, mesh parts 1 and
5 of `sk.htk.robot.small`. The lowest joint of the shin (part 4) stands
0.128 m above the sole in the original mesh. Each leg can compress or
extend by that amount from its loaded position. The upright constraint
engages while the supporting feet surround the projected centre of mass.
While the driver requests a straight course, each
loaded foot pushes along the requested compass bearing on its own contact
plane. The torso can correct its yaw during that step. The same foot force
remains limited by normal load and by longitudinal and lateral friction in
the sole's own frame. A turn releases the held bearing. This uses the
existing differential steering and its saved heading.

On the 24 m incline selected on 01D by seed `20261205`, before this change
three small robot variants left the line by over 62 m and timed out. With
direct input their maximum lateral excursions were 0.38 m. On a different
incline (seed `7439`) all three stayed within 0.15 m. The greatest heading
deviations over a drive and stop were 10.8° and 16.7° respectively.

The original parade robot `Parade.Robot.05` appears during `Robot_01`
on a slope with a measured upward normal component of 0.936. On the
previous build the chassis refused to spawn with three different
initial headings. All three placements gained support with the new
leg travel. The survey and the mission use the same chassis profile.

The nine-map survey with seed `20261205` passed 831 of 886 powered runs.
Six former timeouts changed to passes on the shared daytime and nighttime
incline. Every other outcome matched the previous build. Four unpowered
variants were counted separately.

In the Win32 client, walk from the original 01D start to `Recruit.Robots`
and issue `--check-unit-order "R01.Friend.Robot.02 2858.010 108.750 -3140.711 2"`.
The player received `Robot_01` at tick 2141. The small parade unit spawned
and the simulation continued past its previous failure at tick 2184.
The order was still in progress when a different actor, medium walker
`Parade.Robot.03`, failed ground placement at tick 2222 on a 48.4° bank.
The first order's arrival and the mission result are open.

With `--mission-natural-combat-smoke --mission-center Recruit.Robots`,
the physical player exited on the authored X/Z and had ground contact
after a complete simulation frame. The same probe reproduced the medium
walker's refusal. On the frozen executable a separate day patrol order for
`Rbt_Patrol.06` still arrived at tick 218, 1.852 m from the 2 m target.

## Chassis support at the edge of an elevated deck

A wheel can overhang a deck and see a lower floor. A single plane through
the wheel ray hits then tilts the initial chassis pose toward that floor.
If the ordinary fit returns `NoSupport`, the placement solver can retry
from hits on the static body under the selected centre contact. The retry
requires hits on two different bodies and at least three noncollinear hits
on the centre body. Every suspension site then participates in equilibrium.
The support polygon, hull clearance and occupancy checks validate the
candidate at the original horizontal position and heading.

The independent regression fixture places wheeled and tracked six-site
chassis across a diagonal deck edge above a floor 3 m below. Five sites
bear load. The old fit refused the placement. Both variants now settle
for 80 ticks and reproduce their placement on replay.

In the original `Tank_04` opening on 01D, the eight-site tracked actor
`T04.Friend.01` spawns on the 111.75 m deck above terrain at 108.75 m.
With the placement pack and the original mission population, the route
audit completed 120 ticks and observed 62 route entries. In separate fresh
runs the tracked actor reached (2320.007, 111.750, -2814.590) in 495 ticks
at 1.936 m, and small walker `T04.Enemy.04` reached
(2503.894, 145.641, -3337.563) in 310 ticks at 1.872 m. Both orders
specified a 2 m radius. Use `--runtime-point-order=<actor> --mod-dir <pack>
--mission Recruit.Tanks Tank_04` and supply the destination and radius on
standard input. The Win32 reached-script smoke check passed rollback and
commit on the frozen build. Full mission playthrough remains open.

### Selecting a deck and leaving a bend

A transit endpoint must have a physical running face inside both the
requested height band and the polygon's raster tolerance. The vehicle's
maximum grade sets the minimum upward component of its normal. A bridge
underside can share a collision body with the road above. Two upward
decks on that same body still yield `AmbiguousLayer` if both match.

On departure, a belt-driven chassis checks the ground beneath its loaded
rollers along the current heading in the selected gear. A short chassis
can clear a full turning diameter and still run out of deck while braking.
The driver projects its approach speed onto that heading and uses the same
braking deceleration as the per-tick clearance check. Let R be the
horizontal distance from the centre to the farthest corner of the chassis
bounds. It probes the larger of 2R and the stopping distance plus R.
The latter term is capped at 100 m. The probe length is
also limited by the remaining horizontal distance minus the arrival radius.

If support runs out along this lane and the heading misses the goal, the
driver checks nearby traffic and aligns before accelerating. When backing
to a body-centre destination it aligns the tail and keeps reverse gear.
Authored patrol markers retain their forward approach. The departure check
runs once per leg after the suspension takes load. Each physics tick still
checks obstacles and the road under the tracks.

`FollowDeckBend` drives a six-station chassis into left and right bends
while moving. It aligns on the 8 m deck and continues turning while driving
on the 20 m deck. Both runs must stop at the requested destination. The
reverse-departure cases also check that the nose stays pointed away from
the goal throughout the turn.

`ground-navigation-admission` covers a downward face at street level, two
drivable floors on one collision body, and departures on a 4 m deck from
both initial headings. The deck test issues both a marker and a body-centre
order, checks the first drive command and verifies physical arrival.

To reproduce the city comparison, set `$lab` to the retail movement
admission executable and `$pack` to the campaign placement pack 1.12.0.
Run from the repository root with the original game installed on E:.

```powershell
& ./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    'E:/Games/The Next Worlds/Level.01D', '--runtime-route-audit=2400',
    '--mod-dir', $pack, '--mission', 'Recruit.Robots', 'Robot_01'
)
```

Compare each `route-audit actor=` record by actor name. Several actors
share the same route name. Unit IDs can differ between a mission launched
from the lab and one issued after walking to the recruitment centre.

## Loading and replacing an authored route

Both a legacy `IRouteObject::Load` call and the `ROUTE_LOAD` script event
publish the nodes, route length and interpolation data together. Previously
only the event calculated the length. Loading the same object again also
left its former nodes in the level-wide pool. A replacement now parses and
measures the candidate before reclaiming the old nodes. Other routes keep
their geometry when the shared storage is compacted. An invalid replacement
leaves the current route usable. The retail file reader still uses the header
count and accepts complete nodes preceding an early end of file.

The Win32 `legacy-context-route-smoke` case loads a two-segment 7 m path by
interface, samples it halfway, and replaces it while a second path is live.
It checks malformed text, a stationary archive replacement, valid replacement,
a single available node from a truncated file, and reclamation on teardown.
This covers the route service used by actors. Scripted train sections still
need their own motion, coupling and event handling.

## Standing and walking across a bank

The medium city walker uses the same four contact stations for parking,
player control and AI orders. The two ends of each shoe come from the model
mesh. The original `Vehicle.Attr.MRobot` / `TankGenn3` profile supplies a
1 m step, a 60° climbing limit and lateral movement. A foot can extend or
retract by one step from its rest position. The four casts and the hull
collide with the level at the authored X/Z.

For a standing spawn, the solver tries a level torso first. If the far
foot cannot reach, it tests inclinations toward the plane measured at the
feet. At each inclination it solves vertical equilibrium and checks the
pressure points around the centre of mass, the suspension limits, the
hull and the tyre volumes. A footprint over empty space can still fail.

With two paired heel/toe stations, Jolt's wheel collision callback supplies
the leg lengths for this substep. The required ground reaction passes through
the centre of mass in the direction of gravity compensation and commanded
acceleration. Its intersection with the sole plane determines how much of
the existing vertical spring load each station carries. Four contacts share
it over the two shoes. Three use the available triangle. A compressed uphill
leg can unload while the longer downhill leg takes pressure. The controller
recomputes these settings from measured contacts at every step. On a ledge
with only one side or only the heels in contact, the torso can tip.

For an upright walker, a contact within the standing slope limit can
share load. A steeper contact may carry a passive spring when there is
enough grip for an uphill step. The other feet can share load when at
least three remain within the standing limit. With fewer than three
the springs retain their passive settings for that substep.

`WheelCylinderTester` checks the nearest hit after correcting its normal.
As in `DrivePads`, the square of the friction coefficient μ is the product
of pad and surface coefficients. Let `u` be the normal's upward component
and `r = PadDriveAcceleration() / gravity`. The walker can change stride
without turning its torso. Test the direction that needs the most grip,
directly uphill. In units of weight the normal component of the required
reaction is `p = u − r √(1 − u²)`. The friction cone contains this reaction
when `p > 0` and `p² (1 + μ²) ≥ 1 + r²`. This is equivalent to testing
the bank angle plus the acceleration angle against `atan(μ)`.

Otherwise the foot reports no contact for that substep. This keeps
the spring from pushing the walker off a near-vertical riser. Casting
again could put the foot through the riser onto the floor underneath.
The hull still collides with the wall.

`BipedRampEdge` crosses a shallow ramp in both directions on a fixed
line and at low speed through Recast corners. It also checks a passive
contact on a bank and repeats the fixed line with a solid wall.
See the [night city order](Progress.md#приказ-шагателю-через-стык-на-01n)
and [contact measurements on 03N](CampaignOpenings.md#опора-двуногого-робота-на-поперечном-склоне).

The pads apply traction at loaded feet. The standing command continues to
counter downhill slip. An upright walker (`uprightOnFeet`) can step along
a route while its torso turns. A leg entering or leaving a `Transit` point
uses forward and lateral velocity in body space. Including the outgoing
leg keeps the controller consistent through the last bend. Without this
correction a narrow walker can overshoot, reverse its turn and repeatedly
interrupt forward travel.

An isolated destination leaves the approach open. Here the follower
retains continuous lateral correction only for walkers with a dedicated
`strafeSpeed`. Explicit foot placement and wall clearance still take
priority. When a sideways step has no dedicated speed,
`PhysicsWorld::Drive` uses the forward limit and normalizes combined input.

`BipedBend` checks both directions on a flat quarter circle of radius 64 m.
A narrow-footed chassis without a separate lateral speed must reach the
ninth point in 2400 ticks, stay within 1 m of the arc, accumulate less
than half a turn of absolute yaw motion and hold the destination for
another 160 ticks. A separate order to the same first point must start
with forward drive and steering, without forced lateral motion.
[Measured trajectories on 01N](CampaignOpenings.md#поворот-малого-робота)

Route arrival checks the support layer, body height and horizontal
tolerance. A braced walker also needs load across both feet and heel/toe
reach on walkable faces.

For a terrain patrol marker, the nominal ride height measures the distance
from the centre of mass down to the standing sole. On a bank, the follower
projects that distance along the torso's actual down axis and samples the
terrain at the sole's X/Z. On Robot_01 the previous vertical check rejected
a walker 0.922 m from its goal (1 m arrival radius) with all four stations
on the terrain. In the 2,400-tick route audit the corrected follower passed
three markers. Explicit
body-centre orders retain their requested altitude and tolerance.

For the isolated retail order, open `Level.01D` with
`--chassis-order=Parade.Attr.Robot.Medium` and send this line on standard
input. Repeat with starting yaws 0, 0.12965 and ±1.5707963 radians.

```text
4127.29 150.7 -3783.11 0 140 152 4127.29 147 -3767.11 4 1600 hold
```

The destination is a world-space **body centre** with a 0.5 m horizontal
radius and a 0.8 m height tolerance. The optional `hold` checks physical
support and position for another 160 ticks after arrival. Braking starts on
entry. Before releasing a terminal order, the follower checks whether the
distance to the edge covers the remaining motion of its sole velocity
controller (horizontal speed times the 0.25 s response time). All four
starting headings stayed within tolerance on all 160 ticks. The independent
physics-world test crosses a 48.4° plane in both directions with each sign
of slope, restores a moving snapshot and checks the replay. The one-foot
and heel-only ledge drops exercise loss of support.

### Turning back on foot pads

A walker can still be slowing down in the old direction as its next
destination moves behind it. The follower measures progress on a pivot
by the best absolute heading error so far. Only a further reduction
of more than 0.04 rad counts. Repeating the same swing cannot postpone
a timeout indefinitely.

For a distant destination outside a transit leg, a biped with lateral
drive shares the traction of its feet between translation and yaw.
A large turn or residual rotation faster than 0.15 m/s at the hull
radius calls for three limits.

* Brake while the velocity away from the target exceeds 0.15 m/s.
* Increase closing speed by at most one pad response interval times
  the available braking acceleration `a`.
* Bound the desired yaw rate by `sqrt(a * abs(error) / R)`, where `R`
  is the hull's turning clearance. This is the stopping-speed estimate
  at the outside of the turn with half the acceleration budget.

The usual clearance and foot support checks still run before the drive.
`BipedReturn` sends a tall chassis 100 m out and back on a flat floor.
It must stay within 25 cm of the centreline, overshoot the far end by
at most 25 cm and finish within 3600 ticks with less than 216° total
yaw motion.

## Choosing reverse in a confined turn

A tracked chassis can reach the same path corner facing either direction.
At departure the follower first uses the normal travel-time estimate. If
the forward choice requires a pivot, it sweeps the actual hull through the
turn. When only the reverse heading fits, the driver turns toward that
heading before applying reverse power and keeps the selected gear until
the corner. The physics controller still checks translation, support and
braking. The movement snapshot stores the gear decision during the turn.
Mirrored post fixtures exercise the same order to the left and right.

The 02D test exchanges the parking positions of a taxi and a mission
dinosaur. To repeat the order on a populated level, run the following from
the repository with the built movement lab in `$lab` and a new output
directory in `$fixture`.

```powershell
$data = 'E:/Games/The Next Worlds'
python tools/physics/build_campaign_placement_pack.py $data $fixture --mount-yard
& ./tools/physics/Invoke-GameCheck.ps1 -Game $lab -GameArguments @(
    "$data/Level.02D", '--runtime-point-order=k.unit.ma20.00', '--mod-dir', $fixture,
    '--mission', 'Magician.Recruit.0', 'ProjectDSCM'
) -StandardInput '1215 82.5 -3031 .8 hold'
```

To test the slab beyond the gate with the same setup, repeat the command
with `1217 82.65822 -3033 .8 hold`. The ground order selects its support
height within 0.125 m. At the same X/Z, `1217 82.5 -3033 .8 hold` selects
terrain under the slab. The first order reached the slab and held for 160
ticks. The second also crossed the gate but could not finish on the selected
floor. The [campaign check](CampaignOpenings.md) records the Win32 replay.

## Reversing into a marker beside an overhang

When a wheeled patrol or point order has a valid departure but its destination
returns `NoPolygon`, the driver can approach on a nearby street and back in.
This fallback uses a mesh without temporary obstacle cutouts. A vehicle waiting
on another driver's lane continues to use the traffic and yielding rules.

`FindWheeledParkingLane` fits the vehicle at the marker on the requested floor.
For each candidate heading it tests a straight lane with the actual hull and tyre
widths. The entrance is two wheelbases ahead of the parked pose. The driver must
be able to reach it on a connected corridor and enter within 0.35 radians of
the lane heading. For a distant order the search first tries a corridor to the
near side of the marker. The vehicle drives another two wheelbases along the lane,
stops for the gear change and reverses along the validated segment. Only the
original marker can advance the mission or finish the order. Its position, layer,
height tolerance and arrival radius are carried through the manoeuvre.

`WheeledReverseParking` drives a wide chassis into two mirrored bays. Each
target passes physical placement and returns `NoPolygon` with the normal 2 m
projection limit. Both runs check the gear change and final position. A target
inside the wall and a target above the road must both fail. The populated retail
case and reproduction commands are in [CampaignOpenings.md](CampaignOpenings.md).

## Choosing a floor for a ground patrol

Retail patrol coordinates locate the subject. The chassis centre can be several
metres away from it. A vertical probe at the chassis centre can therefore hit a
beam even when the subject's waypoint is on the road beside it.

Ground patrol spawn and wheeled or tracked destinations use
`SampleLegacyPatrolFloor`. It first looks for the drivable face beneath the
authored subject position. A marker can lie slightly inside a road mesh.
If the probe finds only terrain more than the patrol's vertical tolerance
(0.8 m) below the marker, it checks the same tolerance above the marker.
The upper road must pass the slope and seam checks. It is selected only
if the gap from terrain to road is smaller than the chassis height at rest
(ride height plus the top of the local collision envelope, with a 1 mm
margin for measurement error). A lower object deck, a usable underpass
or a marker close to terrain keeps its original support. Ground-only
patrols bypass this choice.

The query projects the chosen plane to the chassis centre. A matching face
there can belong to an adjoining mesh. Across a change of grade, the query
looks on the original surface or terrain within the rise permitted by the
chassis slope limit. When the route data provides no such pair of contacts,
the caller retains its existing floor probe. Explicit player orders still use
the floor height selected by the player.

### Keeping the chosen floor at spawn and departure

The chassis solver uses rays at suspension mounts to estimate the initial
support plane. With a long wheelbase or a high grade limit those rays can
start above a bridge. Even a perfectly balanced fit on the bridge is wrong
when the centre probe selected the road underneath.

In `ChassisGroundFit.cpp`, if every seed hit is above the selected floor by
more than the suspension travel, a ray looks up from that floor through the
range of hits. Without an overhead hit, raised wheel supports around a hollow
keep their original plane. With a hit, the solver samples once more below
both the crossing and the lowest initial hit, leaving one contact skin of
clearance. It fits the slope again. A rejected lower fit cannot fall back to
the roof plane. The full tyre casts, load balance and hull checks still apply.

For a new route, `SelectVehicleDeparture` casts down from the current vehicle
centre or a validated retreat pose. It checks grade and road joints and records
the height with the surface ID. On a mesh carrying multiple roads the allowed
height change to a projected polygon is the actual horizontal distance times
the maximum grade, plus one contact skin. A large search radius alone cannot
justify a jump between roads at the same horizontal position.

`physics-world-admission` checks the two road levels, grades of ±20%, a
blocked underpass, raised pads, idle and replay. `ground-navigation-admission`
checks departure above and below a slab, shared and separate meshes, and a
deck joint. Neither test requires game data.

### Patrol markers at road joints

A downward ray exactly between two road meshes can reach the ground
below a bridge. `SampleDeckJoint` looks one contact skin (1 mm) to
either side in X or Z. Two distinct walkable road faces must project
to the same height within that skin. At a four-way crossing both axes
can run along seams. The fallback checks both diagonal pairs at the
same radius and requires agreement in height. An open edge, two
opposite corners alone or a real step fail this check.

The same joint checks apply above and below a marker. A lower road that
can accommodate the chassis remains usable under the bridge.
The static collision mesh and the positions of the markers stay intact.

At arrival an upright walker may straddle the joint. A loaded foot must
already touch the requested surface. The body must span its supported
feet and meet the original slope, height and radius limits. Inside the
disc it may take another step until the requested surface reaches the
centre, including within the contact skin of a verified seam.
`WalkerAlongJoint` checks both sides at 0.25 and 2 mm. The existing
tracked joint test now covers reachable and unreachable body offsets
with feet as well as belts.

The patrol marker admission covers a lower road, sloped decks, separate meshes
meeting at a seam and a ledge that covers only the displaced chassis centre.
The spawn checks use both a lowered skin and one at the subject origin. The
retail case, including the remaining steering obstruction, is recorded in
[CampaignOpenings.md](CampaignOpenings.md#дорога-под-настилом-на-02n).

### Point orders at road joints

A point order names a floor elevation within 12.5 cm. The patrol rule
of taking the highest floor below a marker would allow the road below
an overpass. On a missed ray a wheeled or tracked chassis, including a
walker, checks the same joint within the order's original height band.
The projected navigation endpoint must also have support on the selected
surface within the polygon height tolerance. This test uses the same
contact skin and grade limit. It does not authorize placement.

A short chassis can reach the arrival circle while all its contacts
are still on the previous slab. A supported walker can finish the step
toward a verified exit. The normal clearance and footing checks still
apply. The final stance must load the requested surface. A point order
refers to the body centre and needs no model offset.

`WalkerAlongJoint` tests both marker and point destinations on either
side of the edge. `TrackedDeckJoint` includes a direct walker order
with a radius large enough to brake before the leading foot reaches
the joint. To check the actual city levels with a campaign overlay,
use the retail data root, placement directory and movement lab binary.

```powershell
python tools/physics/check_point_orders.py $retail $pack $lab build/joint-orders `
  --case 01D-walker-deck-joint --case 01N-walker-deck-joint
```

The day case watches a four-second stop. The night case checkpoints
the moving body and replays a branch in a separate process. For named
actors both the lab and the client allow up to 80 more simulation ticks
after the initial 40 for a scheduled spawn. No actor is created by
the test.
