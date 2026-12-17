# Pinned movement dependency corrections

The mesh bounds correction is documented in
[Dependencies.md](../../docs/design/physics-navigation/Dependencies.md#границы-сжатого-mesh).
It changes the freshly cooked bounds in `Jolt/Physics/Collision/Shape/MeshShape.cpp`.
The original SHA-256 is `6f2ac4774d069e436b05ac2fbf8362b4d99421bd070e33abd64c4df1b550c10b`.
The corrected SHA-256 is `aa937949608b247e2e416517f29f59528cfb2aef7d4b1eb2287ff5d540b2fd6c`.
The configure script checks both patch inputs before applying any change.

## Tracked-wheel radius

`jolt-tracked-radius.patch` targets Jolt commit
`cf16769bb0ede9c45d57d06068ff0689e9702f5c`, pinned by
`cmake/MovementDependencies.cmake`. Jolt remains covered by
[`../notices/Jolt-LICENSE.txt`](../notices/Jolt-LICENSE.txt).
`cmake/ApplyJoltPatch.cmake` applies the correction during configure, after
FetchContent extraction and before any compilation. It checks the input and
output hashes, accepts an already patched file, and refuses unknown source
without modifying it. Git applies only this file with LF preservation; inherited
repository/index variables are removed. The script, patch and affected source
are configure dependencies: a normal build reruns these checks when any changes,
including in a populated cache.

The affected file is `Jolt/Physics/Vehicle/TrackedVehicleController.cpp`.
Its exact SHA256 hashes, with upstream LF line endings, are:

| State | SHA256 |
|---|---|
| Original | `780ab68e1be031d6fbffa28ce1d1470b0959fd96c55642c3b1a26704c6743e43` |
| Patched | `9cafb484b3cdf485c0d0e0992bc3317894c691997587b7c679c2e5348fba0e06` |

`VehicleTrack::mAngularVelocity`, inertia and brake torque are expressed at the
driven wheel. Let its radius be `R`, track angular velocity `omega`, inertia `I`,
contact speed `v`, remaining brake torque `T`, and contacting wheel count `N`.

1. Rolling contact must use `omega_target=v/R`,
   `J=(omega-v/R)*I/R`, and `delta_omega=-delta_J*R/I`.
   The original uses the radius of each contact wheel with the shared driven
   wheel angular velocity, producing opposing forces for unequal radii.
2. Locked braking distributes driven-wheel force `T/R` over the contacts:
   `J_per_contact=T*dt/(N*R)`, capped by native contact friction.
   Dividing by the sum of contact-wheel radii instead changes total brake force
   when a non-driven wheel changes radius. The patch retains the existing equal
   force sharing; it does not introduce another controller or change steering.

Equal radii recover both original formulas. The patch adds no allocations,
passes over wheels, public settings or per-step state. The native visual wheel
speed conversion and left/right track synchronization remain unchanged.

Isolated evidence is under ignored
`build/physics-admission/native-mixed-radius/`: original, traction-only and fully
corrected translation units were linked against the existing Jolt.lib. All
equal-radius recorded observations, including powered forward/reverse/braking,
match exactly between variants. With engine disconnected and body/track damping
zero, mixed-radius coast originally slows from 6 to 3.77 m/s in one second; after
the patch it remains 6 m/s in both directions. All four contacts remain present.
At 1000 Nm per track, the original mixed-radius locked braking differs from the
driven-wheel torque budget by +25% or -25%; the patch matches the budget within
1e-6 relative impulse error. Momentum and mechanical-energy diagnostics agree
within float integration tolerances. Full CSVs and hashes are in
`correction-evidence.json`; no installed dependency was modified for this test.

`src/movement_lab/TrackedRadiusAdmission.cpp` is the compact regression:
four radius arrangements, both directions, engine-disconnected coast and locked
braking, 16 cases total. It checks actual contact impulses, chassis momentum and
mechanical-energy changes, not just reported wheel rotation. It produces one
PASS line by default; `--diagnostics` adds per-case measurements. The unpatched
library must fail the mixed-radius coast; the traction-only patch must fail the
mixed-radius brake budget. The `tracked-radius-admission` CTest is labelled
`movement`. All 16 cases pass against the configured dependency in Debug,
Release and RelWithDebInfo. This verifies the library correction, not a calibrated
retail chassis or gameplay integration.


## Recast contour triangulation

The first part of `recast-polygon-merge.patch` applies to both diagonal tests in
[RecastMesh.cpp](https://github.com/recastnavigation/recastnavigation/blob/b4554541b658630816dba41466eb1cefb624519e/Recast/Source/RecastMesh.cpp).
Each diagonal has fixed integer bounds in XZ. Skip edges strictly outside those
bounds before testing intersection. Equality still needs the original test.
For a segment that collapses to one point, the pinned `between()` function
tests only Z. Disjoint Z intervals are always safe to skip. Skip on X only
when both segments have nonzero length in XZ.

The scan visits the remaining edges in the original order. The change adds
four integers per active diagonal and no allocations. The existing
[comparison test](../../src/movement_lab/RecastMergeAdmission.cpp) includes
a repeated point across a notch that detects an incorrect rejection on X.

## Recast convex polygon merging

At pinned revision `b4554541b658630816dba41466eb1cefb624519e`, Recast searches every polygon pair in a contour after each convex merge. The score of a pair depends on its two polygons. The patch remembers each row's highest positive score and first winning partner in the triangle-index scratch that Recast has finished reading. A merge changes one polygon and may move the last polygon into a vacated slot. Rows whose winner changed are rescanned. The remaining rows need only score the changed slots. The original pair order breaks equal-score ties. Edge selection and vertex merging still use the upstream functions.

CMake verifies the pinned source and the patched result, then builds the patched file in the build directory. Multiple checkouts can use the same pristine Recast source. [Recast license](../notices/Recast-LICENSE.txt)

## Recast detail sampling

[RecastMeshDetail.cpp at the pinned revision](https://github.com/recastnavigation/recastnavigation/blob/b4554541b658630816dba41466eb1cefb624519e/Recast/Source/RecastMeshDetail.cpp) inserts the first sample with the largest height error, then rebuilds the triangulation. A sample's error is the minimum over its containing triangles. As soon as one error is at most the current winner's, the sample cannot win, even on a shared edge. The patch keeps the original order of samples and the full scan for every potential winner.

The sample flag now also records a hint derived from three vertex indices. Each iteration maps hints back to triangles in the current mesh using a local table of 513 pointers. A collision or a missing triangle can cost extra work. No height, error or pointer is carried across a rebuild. The upstream vertex limit, tolerances and interpolation stay unchanged. The `recast-detail-admission` test compares the resulting submeshes, vertices and triangle bytes against the unmodified source compiled under a separate name. [Recast license](../notices/Recast-LICENSE.txt)
