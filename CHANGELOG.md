# RR2NW changelog

This changelog records accepted work in the modern continuation. It does not
claim authorship of inherited Logos code or retail data.

## Unreleased

### Fixed

- Composed gameplay messages without a nested screen copy, restoring exactly
  one checked presentation per completed gameplay frame. The title and pause
  menus now cover underlying mission messages. Standalone briefing console
  drawing retains its presentation contract; headless and retail pixel probes
  cover the boundary.
- Restored the archived final-frame GameConsole overlay, so authored mission
  completion/result and Portal-status messages are visible during gameplay.
  Reward Artifacts now enter their source-owned `ARTEFACT_MOVE` gravity,
  collision and bounce lifecycle instead of remaining suspended at the
  RecruitCenter offset; pickup still cancels that lifecycle and `F2` resumes
  it for the existing Portal homing path.
- Removed the GDI full-client black clear that was exposed immediately before
  every software-frame copy. Complete 640x480 frames are now presented first
  and only real letterbox bars are cleared, eliminating the shared dark flash
  path in gameplay, FLICs, briefings and the live title scene.
- Separated the canonical campaign root from mutable installation state.
  Ordinary startup always plays the authored `Level.03N` opening and New Game
  always reconstructs catalog row zero even when the installed `game.cfg`
  points elsewhere. The disposable title background may reconstruct the Level
  named by the newest readable RR2SLOT1 save, while explicit `--start-level`,
  startup Save/Load and automation retain direct-entry behavior.

### Added

- Added the first player-facing startup front end. An ordinary launch presents
  the authored Level intro and then opens an in-frame `0.1.0` title menu over a
  live but disposable retail world; explicit `--start-level` automation keeps
  its direct-entry contract. New Game replaces the preview through the existing
  closed-frame restart coordinator, Continue chooses the newest compatible one
  of eight RR2SLOT1 saves, and Load/Controls/Video/Audio/Mods reuse the proven
  pause-shell owners. Escape cannot leak into the preview, Developer remains
  hidden, failed New Game/Load reopens the menu after exact rollback, and a
  two-process physical gate proves New Game, Save and fresh-process Continue in
  every maintained Windows configuration.
- Added the frozen M6 candidate verifier and exact archive-bound manual ledger.
  It consumes an existing ZIP without rebuilding, rejects dirty/debug/playtest,
  stale-revision, symbol/manifest, sidecar and expected-hash mismatches, reruns
  validator/runtime identity from the extracted tree and leaves all eighteen
  Windows 10/11 rows pending. The portable 0.1.0 distribution, recovery, privacy
  and known-limit boundary is now documented without claiming an installer or
  legacy-world converter.

- Added the first M6 portable RC boundary. Optimized Release now emits
  basename-only CodeView identity plus matching PDB/MAP files for both the game
  and standalone validator. Schema-2 package manifests bind every executable,
  symbol, document and example hash, distinguish clean Release eligibility,
  and retain deterministic ZIP/extraction/validator identity proof. Ordinary
  first launch can validate and atomically remember a legal retail data tree
  as bounded `RR2DATA1`; explicit `--data-dir` remains strict precedence,
  while cancellation, invalid/corrupt state and every smoke/CI path fail closed
  without copying retail media or constructing a world.
- Added bounded player-facing mod profiles and an in-frame Mods selector.
  `RR2MODPROFILE1` stores only explicit package IDs, reuses the production
  dependency/conflict/mount resolver and applies changes only after a process
  restart, never by mutating the live VFS. Missing or corrupt profiles recover
  to vanilla, safe mode disables all user mods and explicit CLI selection is a
  read-only override whose invalid stacks retain fail-closed startup. Atomic
  write-failure, fresh-restart and real-window `stack-core -> stack-addon`
  gates cover all maintained build configurations. Existing Developer-menu
  and CLI mod-stack acceptance now follow the inserted Mods row explicitly.
- Completed the bounded selector UX for the full 128-package contract. The
  640x480 shell exposes deterministic 17-row scrolling plus PageUp/PageDown,
  Home and End; existing profiles can be activated, while non-default deletion
  requires confirmation and remains staged until atomic Apply. Stable
  compatibility category keys cover manifest, dependency, conflict, cycle,
  unavailable-content and capacity failures without exposing paths. A real
  three-configuration gate reaches all 133 rows, proves fresh deletion, and
  the extracted Windows package now carries profile documentation and reports
  the same package identities, mount order and fingerprint as staging.
- Added a bounded ASCII text-entry owner for mod-profile creation and rename.
  Insert creates an empty staged profile and F2 renames a non-default staged
  profile; both retain the existing 133-row selector and require the normal
  atomic Apply before disk changes. The 64-byte editor lowercases Latin input,
  rejects duplicates/invalid names and the 16-profile overflow, cancels on Esc
  or focus loss, blocks IME/clipboard ambiguity and remains read-only under
  safe mode or CLI override. Unit and real-window gates prove create, rename,
  injected write failure, fresh restore, rejection and cancellation in every
  maintained configuration.
- Routed the primary archival `RTCHECK`/assert fatal owner into the maintained
  Windows diagnostic bundle. Fatal Debug assertions retain bounded assertion,
  source-basename, line and formatted message context; Release retains the
  formatted runtime message. Both terminate through a noncontinuable private
  exception, produce the existing local minidump/atomic manifest and retain
  the old immediate process-exit fallback if no maintained owner is installed.
  A hidden isolated three-configuration gate proves exact exit, privacy and no
  modal/console wait without exposing the trigger to ordinary or Developer UI.
- Restored source-owned flags-1 briefing/cinematic WAV playback through a
  bounded XAudio2 streaming owner. Long PCM media is inspected without full
  caching and fed through a four-buffer 64 KiB queue with stable no-steal
  registrations, exact one-shot/loop stop, focus/device-loss recovery and
  Level teardown. Sound ABI 4 and atomic settings schema 6 add an independent
  Cinematic volume; synthetic headless/listening gates and the real Marauders
  presentation loop prove admission, playback ownership and zero retained
  streams without copying retail media into tests.
- Restored the direct occupied Player Vehicle engine presentation path on the
  maintained Windows audio backend. The archival owner now selects its authored
  engine WAV, starts and stops it across enter/exit, death, rollback and Level
  teardown, and applies the recovered `1 + abs(speed) * 0.05` pitch law within
  both authored and XAudio2 frequency-ratio limits. Vehicle audio has its own
  schema-5 volume category, remains nonserialized and subordinate to simulation,
  and is covered by headless lifecycle/pitch tests plus a real Level.04D gate in
  Debug, Release and RelWithDebInfo.
- Added the first production Windows crash-diagnostic boundary. Unexpected
  unhandled SEH failures now create a unique local `RR2CRASH1` bundle with a
  `MiniDumpNormal` dump, atomic bounded manifest, exact build/PE/CodeView
  identity, active Level/content/mod identity, sanitized shell settings and a
  16-entry fixed breadcrumb ring. The reentrancy-guarded writer falls back to
  the previous Windows/WER owner only when it cannot commit either artifact;
  a hidden isolated subprocess gate proves predictable termination, dump and
  symbols in Debug, Release and RelWithDebInfo without exposing the trigger to
  ordinary or Developer UI.
- Completed the player-facing Controls slice with 26 context-aware
  Player/Vehicle/map actions, including the authored map scroll, follow,
  mission-selection and text-navigation commands. Gameplay and map contexts
  may reuse a physical key while conflicts inside one context still fail
  closed. Persisted mouse X/Y sensitivity and invert-Y now follow the retail
  `0.01..1.01`/`0.1`/`0.5` contract; schema-1 settings migrate atomically to
  schema 2, while capture, overlay and focus transitions neutralize held input.
- Added the first M2.5 in-game shell/settings slice. `Esc` now opens an
  in-frame pause menu with typed eight-slot Save/Load, restart and exit;
  conflict-checked rebinding for the initial Player/Vehicle/map actions;
  windowed/borderless 4:3 presentation at 640x480, 960x720 and 1280x960 with
  15-second automatic rollback; atomic versioned user settings and safe mode;
  and a fail-closed Developer page enabled only by an explicit process
  capability. The archival renderer still owns its original 640x480 buffer,
  held input is neutralized behind the shell and all world mutations retain
  their existing closed-frame rollback coordinators.

### Fixed

- Bounded large mission-guide obstacle sweeps by time instead of allowing an
  actor-sized collision radius to decay for several seconds. The recovered May
  minimum remains unchanged for small People; large occupied guides now leave
  one static hull within 0.35 seconds, keep real collision travel and authored
  route steering, and never teleport. The two complete Level.03N routes now
  expose worst-segment, consecutive-contact and pitch telemetry and retain
  exact progressed save/load plus baseline rollback.
- Closed the complete `ProjectS22 -> ProjectA39` presentation handoff. A
  successor briefing no longer erases the retail mission-result line, and its
  synchronous wall-clock dwell is discarded before fixed cadence resumes
  instead of being interpreted as an invalid/catch-up frame. The exact real
  chain proves status/result/restore publication, A39 briefing, a 61-second
  stale host sample, the next 25 ms tick, save/load and rollback; frame failure
  diagnostics now name their rejected boundary.
- Made authored Level-intro FLIC/flight briefings skippable with Escape or
  Enter while retaining the archival Space binding. The maintained presenter
  now pumps the real Win32 queue without recursively advancing Session,
  neutralizes held input at entry/exit and rebases fixed cadence before the
  first gameplay frame. The rebase now realigns the sampled legacy timer too,
  preventing the cinematic wall time from invalidating the next save or
  mission checkpoint. Palette changes no longer present an intermediate black
  framebuffer, eliminating the repeated dark flashes. A real Level.03N window
  gate proves both skip keys and natural completion return to live play with
  zero service/Vehicle fallback issues.
- Bound the synthetic Explosion trace draw proof to the authoritative Session
  frontier. The probe could create short-lived Smoke at a stale last-event
  `m_moment` and then let a loaded Debug host advance `m_viewTime` past its
  lifetime before the first captured draw. It now admits the object at
  `max(m_moment, m_viewTime)` before the existing three-frame draw proof;
  12/12 independent installed `Level.07N` processes pass without retry or any
  production Explosion/Smoke lifetime change.
- Aligned the physical-input acceptance helper with the authoritative Session
  clock already used by production Windows input. Wall-clock skew could leave
  synthetic F1 behind later physics and intermittently move a newly dropped
  Taxi beyond its authored 20-unit re-entry radius on Debug `Level.06N`.
  Predicate-local exit/handoff diagnostics, an explicit one-shot queue boundary
  and a 12/12 repeated installed-Level gate now cover the seam without retrying
  input or changing Vehicle/Taxi gameplay. The adjacent X check also accepts a
  Vehicle already stopped by authored geometry while retaining speed and
  stability bounds.
- Completed the persisted Level.04D Actek branch at terminal `ProjectA27`.
  Its real push-machine target now satisfies the guarded reached objective;
  destroying that same target remains the authored failure condition. The
  recovered `COM_FILED_SUCCESS` precedence now matches the archival source
  instead of swapping success and failure. A27 retires with no fabricated
  successor, Artifact or Portal, and its result survives pre-result rollback,
  committed reapply, same-slot-8 overwrite and exact fresh restore.
- Continued the persisted Level.04D Actek campaign through `ProjectS03` to
  exact `ProjectA27`. Mission transactions can now replace the four authored
  occupied Howitzer holders atomically: each old owner receives a bounded
  stable rollback record, while committed population still passes the full
  world serializer. The extended three-configuration chain proves all eight
  objectives, no-reward count sixteen, rollback/reapply and exact fresh restore
  through the reused public slot 8 without changing retail files or save ABI.
- Made the in-frame shell the sole ordinary player-facing menu. Ordinary and
  `--developer-mode` launches no longer install a Win32 menu bar; the old
  `Game`/`Debug` adapter is isolated behind `--native-diagnostic-menu`, with
  `--debug-menu` retained only as an automation compatibility alias. Native
  handlers fail closed without that capability, while terminal typed-command
  failures return to the in-frame shell instead of opening modal platform UI.
  A physical four-process gate proves root-menu counts `0/0/2/2` and preserves
  the existing Save/Load, restart and Debug rollback coordinators. The legacy
  native Save-slot UX acceptance now opts into that diagnostic capability
  explicitly instead of sending inert `WM_COMMAND` messages to an ordinary
  menu-less launch.
- Rebased the legacy simulation clock after synchronous native Save/Load
  dialogs so dialog dwell cannot become a later physics or continuation delta.
  The native fallback UX gate now waits for a stable post-intro loop, drives
  the real Save button notification and preserves diagnostics on timeout;
  Level-entry presentation can no longer consume a command staged before its
  session owner has finished publishing.
- Stopped normal Level.03N Marauders admission from replaying two extra center
  cinematics after the mission briefing. Synchronous presentation can leave
  collision events whose timestamps predate the completed admission; the old
  monotonic-only debounce admitted those stale events and called the center
  presenter again. RecruitCenter now owns a post-admission event boundary
  anchored to both the admission timestamp and simulation moment, while later
  genuine visits remain eligible. A process-wide presentation trace records
  ordered source/reason/outcome/asset events for center, Project and Level-entry
  owners, and the bounded retail loop proves one character FLC, one ProjectS25
  briefing, two stale collisions suppressed and zero repeats in all builds.
- Extended the persisted Level.04D Actek chain through `ProjectS06` and exact
  successor `ProjectAER04`. S06 executes its single retail antenna objective,
  complete 29-owner `MS06.SC` graph and cumulative mission count eight, then
  survives ordinary no-reward result rollback, committed reapply, slot-8 save
  and exact fresh load. The successor is not a guessed prior-Level branch:
  installed `BRIEF.SCI` explicitly defines `PRIOR_LEV = 2`, and AER04 is an
  Actek-owned six-kill Project using that exact eligibility value.
- Extended the persisted Level.04D Actek chain through `ProjectS09` and exact
  successor `ProjectS06`. S09 executes seven retail kill objectives, its
  complete 28-owner `MS09.SC` graph and four additional occupied ship cannons,
  then completes as an ordinary no-reward result with cumulative mission count
  seven across rollback, committed reapply, slot-7 save and exact fresh load.
  Its script-owned neutral `ms09.artf` is now explicitly distinguished from a
  command-35 RecruitCenter reward and must remain free at the authored position
  at every result boundary; the nearby handwritten `artefact` registration
  comment creates neither a carried Artifact nor a Portal.
- Extended the persisted Level.04D Actek chain through `ProjectA26` and exact
  successor `ProjectS09`. A26 now executes four retail kill/reached objective
  pairs, its complete 60-owner `MA26.SC` graph and 22 occupied Howitzers, then
  completes as an ordinary no-reward result with cumulative mission count six
  across rollback, committed reapply, slot-6 save and exact fresh load. The
  retained campaign graph exposed a legacy `CT_KILLINVISIBLE` overflow bug:
  retail's ten-slot TankGroup table could free `A.Group.m0g0` without removing
  its `SimulationContext` entry, causing a nondeterministic shutdown access
  violation after a successful result. Exact retail manifests now receive a
  bounded 64-slot TankGroup floor; source-only fixture capacities and old save
  layout remain unchanged, and the full chain shuts down cleanly.
- Extended the persisted Level.04D Actek chain through `ProjectS05` and exact
  successor `ProjectA26`. Installed S05 executes six retail kill objectives,
  its complete 26-owner `MS05.SC` graph and nine occupied Howitzers, then
  completes as an ordinary no-reward result with cumulative mission count
  five. The script-owned neutral `ms05.artf` is now distinct from command-35
  RecruitCenter rewards: it remains free at its authored position across
  result, rollback, committed reapply, slot-5 save and fresh load without
  creating a Portal. Script-created Artefacts enter a deterministic pending
  state through public interfaces, avoiding the archival OEM source rewrite
  and its uninitialised raw-dumped commander field. The bounded May Route floor
  is now 256 because valid retained population from four earlier Actek jobs can
  exhaust 128 before S05; old 128-floor slot saves still load unchanged.
- Extended the persisted Level.04D Actek chain through `ProjectS10` and exact
  successor `ProjectS05`. S10 now executes installed `MS10.SC`, creates its
  complete 32-owner graph, reclaims two authored Routes, binds seven ready
  Howitzers and completes the real antenna objective without synthesizing an
  Artifact or Portal. The result preserves cumulative mission count four,
  exact rollback/reapply and a slot-4 fresh fingerprint in all maintained
  configurations. The acceptance gate also pins S10's explicit Commander,
  MissionInfo, single kill and absent `p_GiveArtefact` command, plus S05's
  exact next eligibility instead of inferring campaign behavior from nearby
  handwritten comments.
- Extended the persisted Level.04D Actek chain through `ProjectS07` and exact
  successor `ProjectS10`. S07 now creates its complete 32-owner script graph,
  five occupied Howitzers and ten effective kill conditions, then survives
  result save, fresh load, pre-result rollback and committed reapply after two
  earlier completed missions. Its `BRIEF.SCI` contains 11 authored kill
  commands while the March/May `PlayerMission` set stores 10; the original
  unchecked insertion drops `c.unit.ms07.ap00`. The recovered decoder now
  preserves that bounded retail behavior with explicit condition/name
  telemetry instead of rejecting the whole Project or changing legacy raw
  save layout. The maintained Actek progression gate proves both slot-2 and
  slot-3 fresh fingerprints in all three configurations.
- Connected the next authored Actek campaign step across a real process and
  save boundary. A chained Level.04D proof now completes `ProjectG0`, loads
  its result, naturally admits `ProjectS04`, consumes all eight retail kill
  objectives and exposes exact successor `ProjectS07`; a third process proves
  the S04 tombstone and candidate from the second save. The original
  `MS04.SC` creates `a.unit.ms04.ap00` twice, so transactional Route reuse now
  holds a temporary reference across `CreateManName` replacement instead of
  leaving the replacement People owner with a dangling Route. Retail data is
  unchanged, rollback remains atomic and the new chain gate passes 3/3 across
  Debug, Release and Playtest.
- Restored the second Level.04D campaign owner from the installed retail
  graph. Actek `ProjectG0` now creates its complete 28-owner mission
  population, activates and moves the real delayed PushMachine
  `A.Unit.pm0` into the authored reached area while preserving its kill-failure
  guard, retires G0 and exposes exact successor `ProjectS04` without an
  Artifact or Portal. Result save, exact pre-result rollback, committed-state
  reapply and a fresh-process RR2SLOT1 load are maintained independently for
  both Level.04D centers. The ordinary no-reward matrix is now 21/21 and the
  Level.04D result/fresh-load gate is 6/6 across all configurations. Installed
  `BRIEF.SCI`, `BRIEFG0.SC` and retail-only `MS04.SC` are fingerprinted
  separately from the older archived source snapshot.
- Opened the first complete Level.04D campaign branch without preserving the
  June executable's silent partial-mission failure. The retail Colony center
  now accepts `ProjectG3`, creates its full Tank/People/Route graph, completes
  the real `A.Unit.3G.pm0` kill condition and advances to `ProjectG5` with no
  Artifact or Portal. Retail Route capacity is raised only from the authored
  100-slot declaration to a bounded May floor; zero-reference Routes
  are reclaimed transactionally and their exact geometry is restored on
  rollback. Tank death now detaches the owner from TankGroup immediately, and
  active-world restore replaces the complete Tank/Cannon roster so both
  pre-result and post-result directions remain atomic. The ordinary matrix is
  now 18/18 across three configurations, with a separate two-process
  RR2SLOT1/fresh-load gate for Level.04D. Populated-world effect probes now
  distinguish their exact synthetic light from an unrelated late Bullet light,
  so active combat cannot invalidate the fresh-continuation proof.
- Restored the terminal no-reward RecruitCenter branch for Level.01N
  Outsider. Its sole reached-objective `Mission` now completes, cleans the
  objective/map/check graph, repairs and refills the current Vehicle, grants
  no Artifact or Portal and remains a stable no-project center on later
  visits. MSH1 v4 now persists the complete deterministic ProjectTable roster,
  so project retirement and pre-result rollback survive RR2SLOT1 plus a fresh
  process instead of silently resurrecting a completed Project. A dedicated
  three-configuration result/fresh-load gate owns this no-successor boundary.
- Extended the ordinary no-reward progression gate beyond Level.01D without
  changing runtime selection policy. Level.02D Magician `ProjectDSCM` now
  advances to `ProjectA17`, while Kingdom `ProjectDSCK` advances to
  `Project2G04`; both execute real kill objectives, result cleanup,
  repair/refill and exact save/load/rollback without an Artifact or Portal.
  The maintained five-chain, three-configuration matrix passes 15/15. Retail
  Level.01N Outsider was explicitly excluded: its sole `Mission` has no
  authored successor, so a continuation must not be invented.
- Separated ordinary successful RecruitCenter results from the Artifact
  reward path. Project decoding now sets `m_giveArtefact` only for authored
  command 35 instead of every briefing/script command. Completed
  non-permanent projects become serialized selection tombstones, matching
  retail cleanup while allowing exact pre-result rollback. Level.01D
  `Robot_01`, `Tank_01` and `Flyer_01` now consume their real kill objectives,
  repair/refill without creating an Artifact, expose the exact `_02` project
  and preserve cumulative mission progress across save/load/rollback. The
  dedicated three-configuration matrix passes 9/9 without entering Portal.
- Extended the connected campaign proof beyond Level.03N. The maintained
  matrix now executes Level.02N Magician `Project2G02`, its six authored kill
  conditions, reward, exact result rollback, final Portal admission,
  `Level.05D` commit and fresh-process destination restore alongside the
  original Inhabitants chain. Repeated retail commander assignments now own
  one `FIND_ENEMY` event instead of accumulating competing AI ticks; this
  safely contains `br2g02.sc` reusing `K.Unit.2m02g2` for its magic tank.
- Reconnected the retail Level-entry briefing owner. Ordinary new arrivals now
  preflight and present the `LEVEL.CFG` camera/FLC script, while save restore,
  restart and rollback explicitly suppress replay. The nine-Level acceptance
  matrix owns 19 camera flights, 4 FLC actions and their nested VFS assets.
  Level.03N's authored one-point static cut now uses a duplicate spline-storage
  sentinel instead of tripping the old two-node Debug assertion. Installed
  Vehicle data was also inventoried: no active exit clip exists, so none is
  synthesized from Level.04D's commented placeholder.
- Restored simultaneous authored objective ownership on Level.03N. The player
  can retain real `ProjectS22` and `ProjectA37` missions from different
  RecruitCenters, switch their two text/Route entries with `[`/`]`, save and
  restore the complete pair, complete only `ProjectS22`, then save and restore
  the untouched `ProjectA37` graph. Mission check events are reindexed with
  the surviving slot and both the two-mission and clean-Level rollback are
  byte-exact across all seventeen active-world sections. A dedicated
  three-configuration retail gate now owns this chain.
- Restored the complete retail objective-map input path in the maintained
  Win32 adapter. `Del` toggles follow/free-scroll mode, arrows pan in free
  mode, `[`/`]` select missions and `PgUp`/`PgDn` scroll long objective text;
  active-map input is delivered to DebugMap instead of leaking to Vehicle or
  being discarded. Extended navigation keys retain the legacy `+256` code
  needed to distinguish them from the numeric keypad. The 27-row retail matrix
  now proves paired follow/pan restoration everywhere and real long-text
  scrolling on Level.06N.
- Real Level.03N mission guides now complete their full 15-node and 34-node
  authored Routes through static town geometry instead of compounding a
  persistent ten-degree contact response into an orbit. Horizontal classes
  `1/3` are bounded to the route bearing; the later visible repeat replaced
  the ineffective timed opposite-side retry with a bounded large-actor sweep
  lifetime. Support/dynamic contact and scheduler behavior remain intact. A
  two-center, three-configuration gate proves terminal progress, occupied
  Player Vehicle binding, bounded contact density and exact
  progressed/baseline LCN1 restore plus rollback across all seventeen owner
  sections.
- Restored the May Portal status path with exact centered CP866 singular,
  plural and restored messages. `Level.04D` now creates its authored
  `Portal.Arabesk` through the real archived Fountain/FountainAttr tables and
  removes that live barrier only when all Portal slots are occupied; the
  derived UI adds no save fields. Partial/full PRT1 restore recreates/removes
  the same Fountain idempotently. The transition gate now covers normal,
  Arabesk and terminal branches in all three Windows configurations (9/9).
- Level.03N guide collision acceptance now exercises the real occupied
  `Vehicle.Default`, rather than inferring Player-vehicle behavior from a
  second People owner. The probe requires exact dynamic collision ownership,
  live `ON_OBJ` contact class `1/3`, opposing-motion avoidance and safe
  suppression after the Vehicle has passed. It restores the complete VEH1
  payload, embedded Player binding, guide state and scheduler queue exactly.
- Real RecruitCenter collisions now play the retail-configured character FLC
  before staging and presenting the authored mission briefing. The January
  renegade branch retains its distinct default briefing and relation changes;
  both paths expose separate presentation telemetry without entering save
  state. DOS-rooted FLC paths now resolve through the deterministic retail/mod
  VFS, and packed 128/16/6-byte FLC disk headers are enforced at compile time.
- People and Tank rendering now interpolates from the previous confirmed
  simulation pose to the current one instead of extrapolating one additional
  AI step. Direction changes, target switches and collision corrections no
  longer make the next scheduler event snap back from an invented future
  position; authoritative movement, combat and save data remain unchanged.
- Retail `portal` scene references now own real Level-local `Portal` subjects.
  Artefact admission checks capacity and attachment before owner removal,
  clears its private movement events atomically, and persists occupancy in the
  new PRT1 active-world section. AWV1 engine compatibility advances to 5 and
  requires seventeen owner sections.
- A full Portal collision now stages the May campaign transition at a complete
  frame boundary through the existing transactional Level coordinator. Normal
  Levels advance to the next `game.cfg` catalog entry; the final Level wraps
  to index zero and retains the May completion branch. Failed target startup
  restores the exact source LCN1 checkpoint.
- RecruitCenter revisits now commit terminal mission results instead of
  permanently blocking on the completed slot. Success removes the mission,
  repairs/refills the active Vehicle, creates the authored `Artifact` reward
  when command 35 requested it and advances to the highest eligible project;
  failure/surrender remove the terminal mission without a reward.
- MSH1 version 3 preserves `m_giveArtefact`, and the new ART1 active-world
  section reconstructs live Artefact identity, attribute, carrier relation,
  pose, direction and private events. Post-result save/load and rollback are
  byte-exact across the then-current sixteen owner sections.
- The software renderer now owns the missing `GRDrawRay` fallback used by the
  Artefact corona. The mission-result acceptance gate proves real condition
  completion, one reward, repair/refill, idempotence, project progression and
  exact pre/post-result continuation.
- Free-flight People attack targets now remain in world space when authored
  `maxOutDist` clamping activates. The legacy branches scaled a relative
  vector and stored it as an absolute position, which could pull mission
  aircraft toward the world origin and produce the observed jumps, circling
  and ineffective pursuit near the player.
- Natural mission-combat acceptance now observes every newly created authored
  shooter instead of staging position, health, attributes or scheduler
  events. `Robot_01` proves ordinary acquisition, pursuit, `onShoot`, Bullet
  collision/dynamic damage and byte-exact full-world rollback.
- Tank/Cannon continuation now preserves multiple pending private events with
  the same label. Mission AI may legally queue more than one independently
  timed command; stable capture previously rejected that live state as a
  duplicate before rollback or save/load could begin.
- People movement now performs the May helper's smooth half-step route
  recentering while retaining the authored `maxOutDist` hard boundary.
  Collision response can bypass centering, off-route motion accumulates the
  recovered 2.5-second state-recovery timer, and land/water/free-flight
  steering reloads its target after a multi-node crossing instead of turning
  toward an already consumed node.
- PEO1 version 5 preserves the People route-deviation timer and migrates
  versions 1-4 deterministically. Runtime probes exercise hard clamp, smooth
  correction, collision bypass and live timeout recovery, then prove a
  non-zero timer through capture/apply/restore and restore the original world.
- Cross-Level load now reconstructs PlayerMission Routes whose symbolic object
  identity is the retail relative filename (for example
  `Route/S22/ms.rt`). The former recovery catalog compared only the Route
  file's internal header (`ms22.ms`), so a valid mission save failed both the
  target transaction and source rollback with an unresolved MSH1 dependency.
- MSH1 version 2 pins the mission Route geometry fingerprint and keeps a
  semantic migration path for version-1 slots. Mission-route lookup accepts
  only the matching mod-aware virtual path or authored header, folds Windows
  separator/case differences, and still rejects missing, changed or ambiguous
  data before world publication.
- `--mission-smoke --save-slot` now commits after mission execution instead of
  before it. The new mission Route acceptance gate creates `ProjectS22`, exits
  the saving process, then proves fresh same-Level and `Level.02D ->
  Level.03N` load with equal world fingerprints, no rollback and clean
  shutdown. The unchanged user-reported MSH1-v1 Slot 1 passes both paths too.
- Taxi-to-Vehicle handover now derives the spawned vessel's lift direction
  from the Taxi support basis instead of adding height on world Y. A small
  profile-aware release clearance prevents the recovered sweep from treating
  exact contact as an immediate static bump, which previously zeroed
  `Emveshka` speed and could leave ground vehicles embedded, floating or
  unable to drive after mission/debug spawn.
- Release and Playtest now expose the same legacy-owner graph as Debug.
  `CViewObject::SetLight` has one selected implementation, and the Howitzer
  archive declares its mod-runtime, Supervisor and ZAV scene dependencies
  explicitly. This removes optimized-link duplicate/unresolved symbols that
  Debug archive retention had accidentally hidden; the hermetic script smoke
  also supplies the newly required `SYS.SCI` closure member.
- Restored the retail People route phase instead of approximating guide
  motion. START now places the actor on `startNode`, targets the following
  node, applies the authored `backSpaceNode` terminal policy and persists the
  previous/current node pair in PEO1 version 3. The old segment-distance code
  mixed squared and linear units and projected onto the future segment; its
  normalized active-segment replacement removes the observed near-player
  teleport/jitter path.
- Mission guide acceptance now executes the real STARTMOVE and two MOVE
  events. Installed Level.03N proves both `i.unit.ms22.rl00` and
  `m.unit.ms25.jp00` move a finite bounded step toward their authored target,
  while retaining the grounded event-26012 path for later exact binary parity.
- Mission scripts can now allocate the real retail Howitzer population instead
  of stopping at a synthetic holder check. The effective mod-aware
  `Howitzers.hwz` catalog owns exact holder reservation, attribute/skin setup,
  Commander and enemy references, all FIND/ACTION timers and symmetric
  teardown. The installed `Level.05D` `ProjectA32` path creates six live,
  drawable, holder-backed Howitzers and leaves no transaction issue.
- Howitzer bootstrap now accepts the retail parser's missing closing bracket
  in `Level.01D/Howitzers.hwz`, builds the transitive `UNITS/SYS/SYSF` helper
  closure and isolates only the table owned by Howitzer when a May script also
  appends `DestroyableAttr`. A dynamic 235-entry holder catalog preserves the
  complete release roster without changing the January 128-entry `ol_Level`
  mirror ABI.
- Active-world schema 4 adds a versioned `Howitzer` section. It reconstructs
  exact holders before references, preserves duplicate timer multiplicity and
  each timer's independent source, and removes every reconstructed owner on
  failure. `--mission-continuation-smoke` proves byte-identical capture after
  restore and again after an injected gameplay-authority failure rolls the
  complete source world back.
- Howitzer reconstruction no longer invokes the ordinary START handler: that
  handler immediately runs targeting AI and could create new Bullets after the
  Bullet section had already been restored. Private timers are rebuilt in
  reverse insertion order so equal-timestamp events retain their exact retail
  queue order. Field-level mismatch diagnostics name the holder and divergent
  state instead of reporting only a generic owner failure.
- The falling-Orphan explosion proof now waits for the next explicit stable
  frame boundary. Retail `createExplosion()` queues START at the current event
  timestamp, so a busy Level may legitimately initialize it on the following
  complete frame rather than synchronously inside the impact handler.
- Zero-time mission events are now admitted at the first positive scheduler
  boundary. This preserves retail mission intent without passing an exact
  timestamp zero into the legacy queue, whose zero value is reserved as an
  unused slot marker.
- Cross-Level load now reconstructs mission-local People routes before
  restoring active actors. The loader derives only validated `msNN.symbol`
  routes from the matching retail `Route/SNN/symbol.rt`, holds both source and
  target route references through the transaction, and restores the complete
  previous People/route graph if target publication fails. The reported real
  `Level.03N` Slot 1 now loads from `Level.05D` without the former CTJ1 owner
  adoption failure.
- Runtime diagnostics now split every successful frame into input, simulation,
  software render, present and frame-boundary time. This confirmed that the
  apparent global slow motion was Debug rasterizer cost interacting with the
  preserved 50 ms timer clamp, not a Level-specific aircraft or mission
  regression.
- Added the `windows-msvc-x86-playtest` RelWithDebInfo build/test preset for
  normal manual gameplay: it retains symbols and diagnostics while running the
  software renderer at optimized speed. A narrowly scoped Debug-only
  rasterizer optimization keeps assertions elsewhere without pretending that
  Debug is the performance acceptance configuration.
- RelWithDebInfo packages now use an explicit `-playtest` identity and pass the
  same hermetic archive gate as Debug and Release. Hermetic staging and unpack
  paths were shortened to avoid the still-legacy Win32 narrow-path boundary.
- RecruitCenter diagnostics now retain the last committed center, project,
  script, created-owner, deferred-command, briefing and rollback summary. This
  distinguishes an admitted mission whose briefing presentation is missing
  from a visit that had no eligible project.
- `Level.03N` Inhabitants missions no longer fail silently at the town-hall
  boundary. March command 35 (`COM_SET_GIVEARTEFACT`) is now retained as a
  completion/revisit reward marker instead of being rejected as an unsupported
  admission-time mutation; a named-center smoke proves `ProjectS22`, its one
  script, 11 created owners, four rebound objectives and deferred reward.
- Active-world capture now canonicalizes a People attack frame whose target
  disappeared before the next `pe_EVC_NEXTNODE`, matching the retail scheduler
  pop instead of blocking save/load and Debug **Switch Level** for 120 frames.
  Live unnamed targets still fail closed with owner, state and ObjectID detail.
- `--mission-center <symbolic-name>` makes `--mission-smoke` select one exact
  RecruitCenter and records the selected center/project plus deferred artefact
  reward count, preventing an unrelated eligible mission from masking a
  center-specific regression.
- RecruitCenter admission now executes authored `COM_RUN_SCRIPT` mission
  payloads through the bounded recovered VM before rebinding named objective
  references. The live `Level.03N` `ms25` mission creates all 22 authored
  People/Taxi/Route owners, binds all three conditions to real ObjectIDs and
  presents its retail briefing instead of ejecting the Player into a visually
  empty mission.
- Legacy nested-script includes no longer free the compiler-owned scanner and
  trip the MSVC debug heap. A byte-preserving `PLEX.CPP` ownership shim keeps
  the archival non-UTF8 `Lex.c` untouched while regression coverage compiles
  and runs a real included source fragment.
- Added `--mission-smoke`, a bounded installed-data gate that executes the
  first eligible RecruitCenter mission without presenting UI and records
  script, created-object, rebound-condition, briefing and rollback counters.
- Active `PlayerMission` summaries now republish through the preserved
  `Player::loadNotify()` path into the real DebugMap, including objective text
  and an existing Level Route. The terminal `Level.07N` safely presents a
  text-only mission instead of asserting on its deliberately absent Route.
- The recovered session now publishes the retail `fnt16x16.fnt` under its
  original `Font.fnt16x16.fnt` object identity, and the software fixed-font
  backend implements its missing coloured and clipped drawing paths. Mission
  text therefore reaches the framebuffer without restoring DirectDraw.
- Fixed-font width lookup now treats legacy text bytes as unsigned glyph
  indices. Russian CP1251 mission strings can no longer index before the
  256-character width table when modern MSVC defaults `char` to signed.
- Runtime acceptance stages one mission, opens and renders the map, then
  removes both authoritative and derived state back to the exact baseline.
  Debug and Release require objective text on all nine Levels, real routes on
  the eight Levels that contain them, and non-empty framebuffer evidence.
- Pressing `M` now opens and closes the original Level-local `DebugMap`
  instead of stopping at input telemetry. The overlay loads each retail
  `level04s.bmp`, follows the controlled body, draws the original unit,
  artefact and route layers, and retains a live 3D inset without allowing
  movement/fire input to continue behind it.
- DebugMap teardown now releases its cropped bitmap and private viewport on
  failed initialization, Level replacement and repeated shutdown. Opening the
  map neutralizes held Vehicle axes before the overlay owns input, so a map
  visit cannot reintroduce the former stuck-motion behaviour.
- Level admission now executes four real rendered poses for representative
  People and Tank objects: ordinary interpolation, capped stale prediction,
  hidden-state transition and the first visible frame after re-entry. Their
  real movement queues also prove bounded cadence independent of the previous
  frame's visibility bit, with complete object/matrix/event rollback.
- People reconstructed by active-world save/rollback now rebind their
  per-reference automatic Skin callback before rendering, preventing an
  animated shared model from reaching the renderer without an animation owner.
- People and Tank movement presentation no longer extrapolates an old update
  across an unbounded render-time gap. Their near/far cadence now follows one
  bounded distance policy, and entering the visible set resets presentation
  history without moving the authoritative actor or rewriting its events.
- Windows package generation and its bundled manual-campaign verifier no
  longer depend on the module-provided `Get-FileHash` cmdlet. Both now compute
  streaming SHA-256 through the base .NET cryptography API, so the hermetic
  package test also works in GitHub Actions' nested Windows PowerShell host.
- Save/Load now treats owner `stable capture failed` diagnostics as a
  transient closed-boundary condition and waits for up to 120 complete frames
  instead of surfacing a terminal error after eight fast Release frames.
- Same-Level slot restore now fails closed unless the reconstructed world also
  rebinds the live `Vehicle.Default` owner, its exact cockpit presentation,
  expected live/Taxi/death camera and resumed CTJ1 control journal. Any
  post-world authority failure returns through the existing LCN1 rollback
  instead of publishing a visually loaded but uncontrollable session.
- Restored the three vessel profiles present in the shipped Level data but
  absent from the preserved May source dispatch: `Emveshka1`, `TankGenn4` and
  `TankGenn5` now load their `Emv1`, `Tank4` and `Tank5` configuration blocks,
  attach to the correct shared physics owner and participate in collision,
  save identity and gameplay tuning.
- Occupied-Vehicle destruction recovery no longer assumes that every legal
  type-1 vehicle owns a cockpit panel. The checkpoint records the actual
  ready/open panel state and restores it exactly, including the panel-less
  boats exposed by `Level.05D`.
- The ordinary retail acceptance matrix now expects all five semantic probe
  events restored by the current EVT1 contract. Its stale `14/4` expectation
  rejected every clean run even though duplicate-name Explosion coverage had
  deliberately advanced the runtime proof to `14/5`.
- EVT1 no longer assumes that a pending effect name identifies exactly one
  object. Equal-name Explosion/Spark/Corpse owners are captured and restored
  by their stable class-table occurrence ordinal, while events whose ObjectID
  is genuinely absent remain kernel-discard state.
- BUL1 no longer treats a context-backed but completely reset Bullet table
  entry as a live projectile. Capture excludes only clean slots with no START,
  moving or collision event; reconstruction reuses a matching idle slot before
  allocating another owner, while pending or dirty subjects still fail closed.
- Legacy Explosion start events now accept both the retail 28-byte payload,
  whose source is the damage owner, and the recovered 36-byte payload with an
  explicit owner. EVT1 normalizes both to one symbolic form, and stale queued
  events targeting already removed effect owners are ignored just as the
  original kernel ignores them instead of blocking save/load.
- Saving while a dropped Vehicle body is still falling no longer omits that
  live Orphan. ORP1 now replaces the exact Level-local Orphan roster and its
  scheduled movement during restore and rollback.
- Taxi placement no longer leaves the object origin at the centre of the
  historical one-unit collision probe. The real `taxi_SET_TO_POS` path now
  resolves a supporting surface, aligns the parked heading to its normal and
  offsets the origin by the selected model's lower bound plus retail
  `m_yOffset`; unsupported/side-wall results fall back to the terrain plane.
- Debug-spawned vehicles now prove that exact resolved position for three
  subsequent game frames. Placement and settlement failures are retained in
  shutdown diagnostics instead of appearing only as a floating or
  teleporting model.
- Occupied-Vehicle save/load no longer leaves the dropped Taxi behind or
  restores only the reticle without the selected cockpit panel. LCN1 now
  replaces the exact Taxi roster and the Vehicle owner reconciles the real
  panel/viewport presentation after attribute reconstruction.
- Taxi subjects now initialize their inherited frame timestamp and visibility
  fields deterministically. Retail levels previously inherited arbitrary
  pooled-memory `m_lastMoveTimeStamp` values, including huge negative values.
- Player death no longer dereferences the urgent-message font before the game
  console has completed its presentation initialization. Full game sessions
  retain the recovered death message; headless/service owners skip only that
  unavailable presentation side effect.
- Vehicle death-camera ascent no longer terminates the process after crossing
  the haze distance. It advances through a finite, capped state transition,
  clamps at the exact terminal height and remains drawable on later frames.
  The modern camera owner now executes the recovered Taxi/death transform and
  exposes transition telemetry instead of bypassing it.
- Empty Level-local People rosters now pass the detailed stable-capture probe.
  `Level.07N` legitimately contains no People owner, so it verifies an empty
  canonical capture without attempting to corrupt a nonexistent state stack.
- Debug world commands no longer fail immediately when a live Explosion or
  another serializable owner is between stable LCN1 boundaries. The typed
  request remains pending for up to 120 closed frames, commits on the first
  capturable boundary and reports defer/attempt telemetry; a terminal People
  failure now includes the exact owner-codec reason.

### Added

- The recovered seance now builds the original fixed-capacity `ProjectTable`
  by executing root `DEFS.H`/`PFUNC.SCI` and each Level's `SCINC/BRIEF.SCI`
  through the bounded legacy VM. Exact project/node/heap/summary/permanent
  counts and a source-plus-live-graph fingerprint are exposed in diagnostics
  and pinned for all nine installed Levels.
- Project script bindings fail closed on invalid nodes, nested data access,
  duplicate projects and the historical 10 KiB heap boundary. Level.04D's
  10,178-byte authored catalog is admitted without allowing the old writers
  to overrun it.
- Mission-local Howitzer and Destroyable creation calls are retained as
  counted deferred hooks until those subject classes are recovered. This lets
  the real project catalog load without inventing incomplete combat objects.
- Added maintained software implementations for the cropped `CGRImage` map
  blit and line, rectangle, bar and circle primitives, and reconnected the
  original tapered route-arrow rasterizer. The graph smoke validates their
  clipped framebuffer writes without restoring a DirectDraw/D3D device.
- Added DebugMap lifecycle and frame telemetry to startup diagnostics and the
  retail acceptance matrix. Every accepted runtime smoke must prove a
  `1000/1000` Level map and one real open/draw/close sequence.
- Added a live-pose admission gate for every Level-local Skin animation
  program. It samples the real decoded modifiers at ten scene times, requires
  every temporal model to change and restores all touched vertices and derived
  normals before the first playable frame.
- Recovered the May `Level.05D` static presentation owner for all three
  `wtr_b05`, eight `wtr_f04`, `flg_civ` and `flg_vill` scene references. The
  original wheel/flag equations now execute through real per-reference
  callbacks with bounded lookup, deterministic presentation speed, exact
  teardown and retail-matrix pose/rollback telemetry.
- Added opt-in named scene-reference dumping to the drawable-scene smoke via
  `RR2NW_DUMP_SCENE_REFS=1`, including reference ordinal and world-space
  centre, for mechanism archaeology without modifying retail assets.
- Recovered the May retail Skin animation ABI and construction stage. Exact
  Level-local animation functions now build real automatic programs for all
  nine worlds, including ROCKOX/ROCKOY/ROCKOZ clamping and ROTATEOYOut, with
  deterministic telemetry and exact retail-matrix roster gates.
- Added a one-shot post-restore gameplay-authority failpoint for the recovered
  services smoke. It can reject an otherwise valid reconstructed Level only
  after LCN1, CTJ1, Vehicle, camera and panel validation, and is consumed by
  that attempt so it cannot poison the coordinator's source rollback.
- Closed the automated occupied-Vehicle rollback contract with two exact
  container comparisons: the rejected destination returns to its local
  preflight LCN1 byte-for-byte, then the destructive cross-Level coordinator
  returns to the moving/damaged occupied source LCN1 byte-for-byte with exact
  authority and journal state.
- Added `Invoke-CrossLevelAuthorityRollback.ps1` as the reproducible retail
  Debug/Release gate for that two-layer proof, with retained stdout/stderr and
  a machine-readable CSV summary.
- Added occupied-Vehicle coverage for the destructive cross-Level
  coordinator. A slot created from a moving and non-lethally damaged
  `Level.03N` Vehicle is now loaded by a fresh process initially running
  `Level.02D`; the gate requires target-Level commit, exact world/LCN1 and
  Vehicle authority, resumed CTJ1 input and an unchanged slot archive.
- Strengthened the service coordinator proof so its target fixture is also an
  occupied moving/damaged Vehicle. The existing corrupt-target transaction now
  rolls back to that occupied source session and verifies cockpit, camera and
  journal authority rather than only the source world fingerprint.
- Added a true cross-process occupied-Vehicle Save/Load gate. Process A now
  drives and damages a real type-1 Vehicle, commits RR2SLOT1 and exits cleanly;
  a newly started process B loads the unchanged archive, proves equal world
  and LCN1 fingerprints, exact vessel profile/damage/cockpit authority and
  appends a new command pair to the restored CTJ1 journal.
- Added a read-only live Vehicle authority snapshot to shutdown diagnostics:
  identity fingerprint, damage, vessel kind/profile, active/frame state,
  living/Taxi state, cockpit ready/open state and Taxi-change ownership. This
  observes the actual `Vehicle.Default` owner and does not extend RR2SLOT1.
- Extended occupied moving/damaged Vehicle Save/Load from one Level.03N
  representative to every type-1 vessel profile exposed by each retail Level.
  The service gate now preserves exact pose, direction, velocity, integrity,
  ammunition, frame time, cockpit/camera, Taxi/Orphan world and resumed CTJ1
  input for every representative before returning to a byte-identical suite
  baseline.
- Added deterministic native Debug-catalog diagnostics and an `-AllProfiles`
  product mode to `Invoke-OccupiedVehicleSaveLoad.ps1`. It discovers all nine
  retail Levels, selects exactly the eight-profile campaign mask `0x3F3`, and
  drives a fresh real-window Save/Load cycle for each profile. The accepted
  Windows gate is 66/66 CTest per configuration, 18/18 ordinary retail starts,
  18/18 fresh continuations and 16/16 native profile transactions.
- Added an occupied moving/damaged Vehicle save/load gate. It enters a real
  type-1 Taxi target, creates momentum and non-lethal damage, retains a named
  debug-spawned Taxi in the world, commits an ordinary RR2SLOT1, deliberately
  diverges pose and health, then requires exact Vehicle/Taxi/Orphan,
  HUD/camera and resumed-control restoration.
- Added **Damage occupied vehicle by 25%** to the opt-in Debug menu and
  `Invoke-OccupiedVehicleSaveLoad.ps1` for the real Windows Game-menu path.
  The damage command uses authentic `Vehicle::setDamage` while restoring the
  process god-mode and recent-entry immunity guards after the diagnostic.
- Added independent MouseR secondary fire to the authoritative Windows input
  adapter, Vehicle control owner and CTJ1 journal. Focus loss releases both
  fire actions, native telemetry proves secondary ammunition consumption, and
  CTJ1 version 2 remains backward-readable from version 1.
- Added **Game > Restart current Level** as the campaign recovery policy. The
  command captures LCN1 at a closed frame, freshly reconstructs the same Level
  and restores the captured dead/source world only if construction fails.
- Expanded the eight-profile Vehicle breadth gate with non-lethal damage,
  configured primary/secondary Bullet starts, canonical empty weapon slots,
  shipped HUD-or-no-HUD state and exact rollback before the existing
  destruction/ORP1 transaction.
- Added named classification for all ten retail Vehicle vessel profiles and an
  all-Level destruction breadth gate. Every type-1 profile present in each
  Level is spawned, entered, destroyed through the authentic damage graph,
  captured with ORP1 and restored to a byte-identical suite baseline; the
  matrix also requires the eight-profile retail campaign union.
- Added transactional **Destroy occupied vehicle** and **Restore before
  vehicle destruction** Debug commands. They require a living occupied type-1
  Vehicle, capture LCN1, execute the authentic damage/LeaveVehicle path, prove
  one falling ORP1 Orphan plus a second complete continuation, and restore the
  exact cockpit, camera, controls and world fingerprints on request.
- Added the versioned `ORP1` active-world owner as LCN1 section 14. It records
  symbolic occurrence identity, the dropped body's TaxiAttr, pose, velocity,
  damage, frame lifecycle, interpolation state and the one private moving
  event. AWV1 engine compatibility advances to 3 so older thirteen-owner
  experimental saves fail closed.
- Added `Invoke-DebugVehicleDestruction.ps1`, which drives the real native
  menu through spawn-and-enter, destruction and exact rollback in Debug and
  Release.
- Added an all-catalog Taxi grounding probe and a real-window Debug/Release
  acceptance gate. Every one of the 57 Level-local Taxi types across the nine
  installed retail Levels passes collision-backed placement with zero model-
  bottom clearance and immediate drift; the native-menu gate additionally
  proves all five `Level.02D` types stable for three live frames.
- Added the versioned `TXI1` active-world owner as LCN1 section 13. It records
  each Level-local Taxi's symbolic occurrence, attribute, pose, stored surface
  direction, damage, ammunition, visibility/audibility lifecycle and private
  grounding event, and replaces that roster transactionally on restore and
  rollback. Debug and Release fresh-continuation matrices pass all nine
  installed Levels (`9/9` each).
- Advanced AWV1 engine compatibility to 2 so pre-TXI1 experimental saves fail
  closed during decode instead of entering a partial twelve-owner restore.
- Added transactional **Kill player** and **Restore before debug death**
  commands to the opt-in Windows Debug menu. The first command requires the
  living default body and neutral controls, captures a pre-death LCN1
  checkpoint, executes the real Corpse/panel/control/camera graph and admits
  the result only after a second dead-world capture succeeds. The second
  command restores the exact pre-death world and rebinds live control.
- Added dead-input suppression, dead-world reconstruction and exact recovery
  coverage to the retail service smoke, plus a real-window Debug/Release
  acceptance tool. The death/save/recovery cycle now passes all nine installed
  Levels in both configurations (18/18).
- Added a rollback-safe retail death-camera admission probe. It exercises one
  ascent frame, two terminal frames, exactly one completion transition and
  three finite cameras, including an offset beyond the former `exit(0)`
  threshold, then restores Vehicle statics, clock and active runtime state.
- Replaced production Win32 keyboard and gameplay mouse-button translation with an
  authoritative semantic input adapter. It owns explicit physical state,
  repeat filtering, opposite-key reduction, inactive suppression and ordered
  focus-loss releases; raw production messages no longer enter
  `CtrlSet::Translate()` or require per-frame asynchronous reconciliation.
- Restored semantic `Space` jump and `M` map-toggle edges, retained `T/G` as
  vertical Vehicle controls, journaled jump commands and added post-loop input
  and Bullet telemetry. A real-window Debug/Release gate overlaps every
  movement pair, enters an armed retail Vehicle, fires real Bullets, loses
  focus with held movement/fire and requires a neutral clean shutdown.
- Added an opt-in `--debug-menu` Windows surface backed by real Level-local
  `TaxiAttr -> VehicleAttr` data. It can spawn a real nearby Taxi, spawn and
  enter through `Vehicle::tryTakeTaxi`, show current Vehicle state, recover the
  last stable pose and transactionally switch to any active Level.
- Debug world commands now stage from Win32 and execute only after a fully
  closed frame. Spawn/enter/stabilize capture LCN1 and roll the complete world
  back on partial failure; fresh Level switches retain a source checkpoint and
  deterministic `Debug.Taxi.NNNN` identities. Startup logs expose command,
  spawn and rollback telemetry.

- Added `rr2nw-mod-validator.exe`, a standalone console validator that reuses
  the production mod parser/resolver, verifies the nine-Level retail catalog
  and derived bases, and applies the pure gameplay-tuning/script-event schema
  gates. Its CLI mirrors game stack selection and emits stable reports.
- Added a whitelist-only deterministic Windows package gate. It stages the GUI
  game, validator, six copyright-free examples, license and selected docs;
  verifies PE32 GUI/Console subsystem plus ASLR/NX, writes file hashes, creates
  a fixed-timestamp ZIP/SHA-256, unpacks it and runs base/example retail smokes.
- Added a package-manifest-bound 18-row Windows 10/11 manual campaign ledger.
  It records actual host/build evidence and intentionally leaves human cases
  pending rather than converting automated runtime smokes into manual passes.
  The automated gate is 65/65 CTest per configuration, 18/18 installed-Level
  smokes and byte-identical SHA-256 from two independent package stages.
- Added strict `RR2NW/script-events.json` schema 1 for delayed, named
  Explosion/Spark creation through existing Level-local attributes. The whole
  document is preflighted, queued through the real legacy subject paths and
  rolled back atomically on any failure; raw labels and payloads stay closed.
- Bound pending mod effects to the existing EVT1 semantic save contract and
  fired effects to EXP1/SPK1 ownership. Matching save/relaunch/load replaces
  the fresh bootstrap graph rather than duplicating it. Startup diagnostics,
  a copyright-free example, hermetic schema smoke and seven-path Debug/Release
  product acceptance cover admission, persistence and fail-closed cases.
- Added deterministic multi-mod stacks. Repeatable `--mod-dir` activates
  explicit packages; `--mods-dir` discovers immediate child manifests and
  repeatable `--mod` selects IDs with automatic exact-version dependency
  closure.
- Added strict schema-1 `dependencies`, `conflicts`, `load_after` and
  `overrides` relations. Mount order is topological with stable ID tie-breaking;
  cycles, missing/wrong dependencies, active conflicts and same-target writes
  without an owner-specific override fail before Level construction.
- Bound the ordered active package set to content/save/continuation identity
  while preserving legacy single-package fingerprints. Startup diagnostics now
  expose candidate count, active count, mount order and each package identity.
- Added stack-core/stack-addon examples, a hermetic shuffled-order and
  fail-closed regression, and `Invoke-ModStack.ps1` product acceptance for
  discovery, dependency closure, derived-Level save/load, conflict rejection
  and missing-request rejection. The accepted gate is 62/62 CTest in each
  configuration, 18/18 ordinary retail Levels, 18/18 fresh continuations and
  2/2 mod-stack product matrices.
- Added strict schema-1 derived Level declarations. A package can append a new
  catalog identity backed by one immutable retail `game.cfg` Level, with its
  own exact overlay prefix, deterministic fingerprint and save/LCN1 identity;
  the retail file remains protected and untouched.
- Replaced the fixed nine-entry startup array with a composed active catalog
  and transactional Level activation. Matching save/load and base-to-derived
  cross-Level restore preserve the declared identity while legacy `chdir`
  continues to use the read-only physical base.
- Added a copyright-free `Level.Example`, hermetic duplicate/missing/collision
  rollback proofs and `Invoke-DerivedLevel.ps1`. The product gate consumes a
  derived-only `level.cfg`, proves base isolation, saves/restores/cross-loads
  the new identity and rejects undeclared or non-retail catalog entries. The
  accepted gate is 61/61 CTest per configuration, 18/18 retail launches,
  9/9 fresh continuation cases per configuration and 2/2 derived-Level
  product matrices.
- Closed the bounded M2 keyboard debt (`CQ-170`): legacy Hardware remains for
  compatibility mouse motion, joystick, demo and hermetic reference tests,
  but no longer owns production keyboard or gameplay mouse-button messages.
- Extended gameplay-tuning schema 1 to verified Level-local `PeopleAttr` and
  `TankAttr` owners. Mods can now tune People movement/initial health/fire
  interval/burst count and Tank maximum speed/attack power/attack delay by
  exact symbolic ID, with bounded values and whole-document rollback.
- Added post-commit People/Tank fingerprints and exact live-owner proofs. Each
  tuned attribute must instantiate its real subject and complete the recovered
  movement, damage, death, save-state and zero-residue lifecycle before Level
  admission; startup reports every committed value and proof count.
- Expanded product tuning acceptance to nine paths: base, tuned, save,
  matching restore, mod mismatch, malformed field, and missing secondary,
  People and Tank targets. The repository Level.05D example now demonstrates
  all four admitted owner families.
- Extended gameplay tuning with bounded `secondary_fire_interval` and
  `secondary_projectile` fields. Secondary references now resolve through the
  original `VehicleAttr -> BulletAttr` index transaction and must pass an
  exact post-resolution fingerprint plus a real ballistic lifecycle.
- Made the ballistic admission probe roll back its resolved Spark/Smoke child
  effects as well as the Bullet and scheduler events. A secondary-weapon proof
  can no longer leave presentation objects for later active-world bootstrap.
- Added the first stable data-driven gameplay contract. A mod may declare one
  strict `RR2NW/gameplay-tuning.json` that atomically tunes bounded movement,
  primary-fire, damage-power and projectile-speed fields by verified retail
  symbolic ID before the live Vehicle/reference graph is published.
- Added fail-closed ranges, duplicate/unknown-target and supported-dynamic
  validation, legacy derived-coefficient recalculation, exact post-commit
  fingerprints and a real rollback-safe ballistic proof for every tuned
  projectile. Startup diagnostics expose the committed values and proof.
- Added a copyright-free Level.05D gameplay-tuning example, a hermetic schema
  regression and product acceptance for exact values, malformed rejection and
  mod-bound save compatibility. The accepted gate is 61/61 CTest in Debug and
  Release, 18/18 ordinary retail Level runs, and complete Debug/Release
  base/tune/save/restore/mismatch/malformed product passes.
- Added the first Windows data-pack mod/VFS slice. One explicit `--mod-dir`
  admits a strict schema-1 manifest, validates bounded in-root sources and
  exact case-insensitive retail targets, and routes legacy/recovered resource
  reads through one read-only overlay without changing the base tree.
- Bound the admitted mod ID, version, sorted targets and source bytes into the
  active content fingerprint and save compatibility. Missing or changed mods
  now reject their saves before world mutation; diagnostics expose resolver
  attempts and real override hits.
- Added a copyright-free example package, a hermetic fail-closed validator
  smoke and `Invoke-ModDataPack.ps1`. The accepted Windows gate is 60/60 CTest,
  18/18 ordinary retail cases, 18/18 destroyed-context continuation cases,
  2/2 Save-slot UX, 2/2 cross-Level load and 2/2 product mod acceptance.
- Added rejected-frame Vehicle telemetry for any contained stability recovery:
  frame/target times, vessel/contact identity, start/rejected pose and speed,
  terrain basis, suspension, acceleration factor and throttle now survive the
  rollback and are written to the Windows diagnostic log.
- Moved native save/load execution to the end of a fully simulated, ended and
  presented frame. Transient open-publication failures now retain one bounded
  request and retry without a second click or intermediate error dialog.
- Made LCN1 replace differing live Bullet/Explosion/Spark/Smoke/Corpse rosters
  transactionally after target backup; rollback reconstructs the prior
  transient roster before restoring symbolic state. The all-Level service
  proof now opens a real particle Explosion, observes one deferred load and
  completes attempt two (`load_retry=1/2`).
- Documented the first manual Level.04D performance sample: its Debug run
  submitted about 1,983 polygons/frame and showed substantial timer clamping.
  Aircraft are not yet identified as the cause; a same-route Release comparison
  and per-owner/render-stage timing remain the profiling gate.
- Connected eight native Windows `Game` menu save/load commands to the
  recovered main loop. Commands are single-pending requests processed only at
  the safe frame boundary; occupied saves and loads require confirmation,
  while empty, corrupt and current-Level-incompatible slots are explicit.
- Added the default `%LOCALAPPDATA%\RR2NW\saves` root, a hermetic `--save-dir`
  override and `Open save folder`. Matching-Level slots survive process exit
  and can be loaded after relaunch without making display text a path.
- Added dependency-free indexed-PNG capture of the real 640x480 software
  framebuffer and active 256-colour palette. The parser smoke validates PNG
  chunks, CRC, stored deflate, Adler-32 and exact scanlines; the retail matrix
  requires non-zero preview bytes and fingerprint.
- Added the `RR2SLOT1` v1 named save envelope around canonical LCN1. Exactly
  eight fixed `Slot0.rr2save` through `Slot7.rr2save` paths carry bounded UTF-8
  title/description/Level metadata, UTC time, duplicated compatibility and
  clock fingerprints, an optional bounded PNG preview and one validated LCN1
  payload.
- Added replace-safe Windows commits through a same-directory temporary file,
  complete short-write loops, `FlushFileBuffers` and
  `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`, followed by committed-file
  read-back. Invalid or failed replacement leaves the previous slot intact.
- Added service-level save/load APIs and changed the real destroyed-context
  proof to cross an actual slot file: save after 24 Vehicle frames, reject one
  invalid overwrite, destroy/recreate the Level, load slot 3, recapture the
  exact world and resume control for five more frames.
- Added a hermetic RR2SLOT1 codec/atomic-file smoke and extended the retail
  continuation matrix to require non-zero slot size/fingerprint evidence.
  The accepted local gate is 59/59 CTest per configuration, 18/18 disk-slot
  continuation cases and 18/18 ordinary runtime cases across all nine
  installed Levels in Debug and Release.
- Removed the remaining host-time races from both Explosion particle and trace
  draw proofs by detaching synthetic MOVE/NEWPUFF records before the first
  Debug frame; a slow frame can no longer consume them before deterministic
  rendering and teardown.
- Added canonical `LCN1` fresh-Level continuation. The bounded container binds
  one AWV1 admitted-world snapshot and one sealed CTJ1 journal at the exact
  same clock/RNG boundary, validates retail content/Level/Vehicle identity and
  rejects corruption or truncation without partial decode.
- Added a real destroyed-context continuation proof. The service smoke captures
  after 24 Vehicle frames, destroys and recreates the retail Level, restores all
  twelve owner/reference phases plus EVT1, requires an exact non-mutating world
  recapture and drives five further frames while appending two new controls.
- Made fresh-session restore transactional across world and input state. Target
  and rollback clocks are pre-applied before owner references, the modern
  Vehicle controller rebases to restored `lastTime`, and any post-mutation
  failure restores a target-session LCN1 backup and its journal.
- Added LCN1 codec/lifecycle regression coverage and a dedicated retail sweep
  harness, `Invoke-FreshLevelContinuationMatrix.ps1`, with per-case logs and a
  CSV proof summary.
- Completed the final Windows gate at 57/57 CTest in both Debug and Release,
  36/36 fresh-Level continuation cases and 36/36 existing retail runtime cases
  across the installed and mounted-disc roots.
- Made the retail continuation smoke independent of host timing: `X` is now
  proved while throttle is still held, Explosion trace teardown explicitly
  detaches MOVE/NEWPUFF before removing its parent, and live failure telemetry
  is captured before service teardown. The Level.04D oracle now reflects its
  one source spawn, one reconstructed graph and three stable-state proofs.
- Added canonical `CTJ1` normalized Vehicle control journaling. The bounded
  little-endian format owns stable target identity, authoritative clock/RNG
  checkpoint, initial focus/held-action state, tick/sequence-stamped accepted
  actions, explicit focus transitions and a sealed final boundary. Raw Windows
  codes/repeat/timestamps, `SYS_KEY`, `EXIT`, suppressed input and rejected
  commands never enter the journal.
- Added a real-physics local replay proof: forward and turn controls plus focus
  loss/recovery are recorded across 28 Vehicle frames, rolled back and replayed
  from the embedded checkpoint. Admission requires identical Vehicle/control/
  collision state fingerprints, clock and RNG plus two complete rollbacks.
  The live Level.03N Hardware path separately proves 11 action and two focus
  records without append failure.
- Added CTJ1 codec/checkpoint regression coverage and startup diagnostics for
  live record counts, ticks, encoded size, journal/state fingerprints and
  replay matches. The normal Debug/Release matrix advances to 56/56 CTest; the
  installed/mounted retail matrix remains 36/36.
- Added authoritative continuation state to active-world v1. The twelfth
  `CLK1` section stores session tick, event/view clocks, frame delta, timer
  aspect and timer-clamp diagnostics; envelope tick/time must agree exactly.
- Added an explicit MSVC-compatible simulation RNG, reset to seed 1 for every
  seance and consumed by `SimulationContext`, script `RNDI/RNDF` and Tank spawn
  jitter. Its algorithm, 32-bit state and 64-bit draw count are persisted in a
  canonical 12-byte envelope record, independently of visual CRT randomness.
- Added transactional clock/RNG rollback, continuation diagnostics and a
  known-sequence smoke. The active-world contract advances to `12/4`,
  `12/12/4` and `continuation_state_probe=1/1/12/<draws>/1`; malformed state is
  rejected without changing live globals. Debug and Release pass 55/55 CTest;
  all 36 installed/mounted retail Level cases pass the updated admission gate.
- Added the People version-1 active-world section. `PEO1` encodes the complete
  behavior-bearing Subject/People state field by field, symbolic Attribute,
  Route, Commander and enemy references, and the six private People scheduler
  events with exact timestamps. Runtime Skin/Sound pointers and ObjectIDs are
  reconstructed from their owners instead of entering the payload.
- Added transactional reconstruction of the complete Level-local People
  population. Production startup now removes every People owner, proves an
  allocation rollback, recreates the whole roster under fresh ObjectIDs,
  restores references and queued behavior, and requires identical canonical,
  subject and sound fingerprints before the Level becomes ready.
- Made duplicate retail People names stable. `Level.04D` and `Level.05D`
  legitimately contain repeated symbolic owners, so People identity and
  People-to-People references use deterministic name ordinals rather than the
  ambiguous first result of `searchObject(name)`. The four-section active-world
  gate now covers that case across installed/mounted data and Debug/Release.
- Added the Vehicle version-1 active-world section. It serializes selected,
  default and dead attributes symbolically; the complete legacy EMV/Wheels
  save-state field set; Subject position; damage, weapon, skip and Taxi clocks;
  and Player damage/reputation entries keyed by Commander name. It never copies
  the legacy ABI structs, pointers, table slots or numeric ObjectIDs.
- Added transactional Vehicle owner allocation and reference publication with
  capacity/dependency preflight and complete created-owner rollback. Every
  production Level now captures `Vehicle.Default`, removes it, unwinds one
  deliberately staged replacement, reconstructs it under a fresh ObjectID and
  verifies the identical canonical fingerprint before Explosion dispatch is
  rebound. A clean-seance regression also restores real moving vehicle state
  and two Player faction records while rejecting dependency and class-name
  failures without leaking `g_vehicle`.
- Advanced production diagnostics and acceptance to three owner sections and
  three owner/reference phases. The completed gate passes 54/54 CTest in both
  configurations and 36/36 retail launches; each Level has one Vehicle
  fingerprint across installed/mounted data and Debug/Release.
- Added the first versioned active-world container. Its canonical little-
  endian envelope records engine/content compatibility, Level and mod
  identities, simulation time/tick, an explicit RNG algorithm/state slot,
  owner sections, semantic queued events and both per-payload and whole-file
  integrity fingerprints.
- Added bounded decoding, unsupported format/engine rejection and atomic
  Windows save replacement through a flushed same-directory temporary file.
  Transactional restore always stages owners, resolves references, restores
  events, validates the world fingerprint and commits, or invokes rollback on
  every post-begin failure.
- Connected real Commander and TankGroup version-1 sections to the active
  Level runtime. Level.04D captures the first retail AER00 ownership graph,
  removes its Group owner and reconstructs that Group directly from decoded
  state under a new ObjectID while retaining the Tank as an explicit external
  dependency. Other Levels prove the canonical empty TankGroup case without
  fabricating mission population.
- Added transactional Commander/TankGroup owner construction and symbolic
  reference publication. A clean-seance regression removes two Commanders and
  one TankGroup, restores all three under new ObjectIDs, rejects a missing
  member and a wrong-class name collision, and proves both failures leave no
  partially published owners. The final gate passes 54/54 CTest in Debug and
  Release plus 36/36 installed/mounted retail Level launches.
- Added corruption and rollback probes, startup diagnostics and an acceptance
  gate for the active-world envelope. The hermetic format test covers semantic
  events and atomic disk I/O; user-facing save/load controls, event-queue
  extraction and the remaining world owners are intentionally still pending.
- Added a read-only `--start-level` override accepting configured slot numbers
  or case-insensitive Level names. Startup records whether selection came from
  `game.cfg` or the command line, rejects invalid names before Level mutation
  and never edits retail data.
- Added a Windows retail acceptance harness for all nine Levels across one or
  more data roots and Debug/Release. Each case retains diagnostics plus JSON/CSV
  evidence; interactive runs also create a visibility/input/F1/combat/Alt-Tab
  checklist.
- Added framebuffer fingerprints, non-clear pixel counts, full add-mode
  telemetry and a seam/second-frame raster regression. The acceptance gate now
  requires real rasterized output, clean shutdown, zero type/texture rejects
  and zero BUMP/light approximations.
- Restored the legacy software BUMP path from `DITH.DTH`, translating its
  encoded source-pitch neighbour offsets to tightly packed modern textures with
  bounds checks while preserving the original non-perspective no-op dispatch.
- Restored palette dynamic lighting from the complete retail mix table and the
  archived quadratic screen-space equation. Diagnostics distinguish
  LIGHTTHROUGH flags, active light polygons/pixels and missing-table fallback.
- Replaced legacy `AttributeVehicle::update()` cache mutation with one roster-
  wide Panel/Taxi/Bullet transaction. Every symbolic Taxi and optional primary/
  secondary Bullet target resolves before any panel is allocated; every real
  non-empty retail `.PNL` must then parse and own the current software viewport
  resolution before all five cache fields commit together.
- Added a late missing-panel atomicity proof, exact cache validation, stable
  semantic Vehicle-reference fingerprints and release-time panel destruction.
  Empty retail weapon slots remain `-1`, empty type-0 Taxi slots remain null,
  and failure releases all temporary panels without publishing any ObjectID,
  table or attribute index.
- Published Vehicle-reference readiness and diagnostics through the Arena,
  service and executable boundaries. Seven May identities cover all nine
  Levels and match across the installed and mounted data roots; the separate
  source fixture is admitted without inventing panel data.
- Added a bounded runtime owner for the real `Vehicle.Default`. It validates
  the selected retail vessel, preserves public Vehicle/Subject position,
  direction, speed and time state independently, and rolls activation back
  exactly without changing the legacy class layout.
- Proved original Vehicle control and physics on all nine May Levels: W and
  right-turn `CTRL_BUTTONS_MSG` events pass through `Vehicle::receiveEvent()`,
  172 bounded steps execute the real `BeginPreStep()`/`UpdatePos()` path,
  horizontal movement and vessel-camera change are required, and all state is
  restored before the persistent observer loop begins.
- Added an exact retail Vehicle runtime fingerprint, lifecycle counters and
  startup diagnostics. Installed/mounted and Debug/Release runs agree on
  identity `14754063850192062311`; diagnostics explicitly retain observer input
  ownership until the next transactional handoff slice.
- Activated Explosion tag `3` as a real model-backed traced Piece. It preserves
  doubled Piece speed, ballistic/terrain motion, exact FPS gates and the May
  four-parent quota, then starts one independent common `Smoke.Attr.Trace`
  subject per surviving armed Piece.
- Added an atomic Explosion-to-Smoke trace reference transaction with nine
  exact May identities, missing-reference rollback and clean source-only
  deferral. Startup now reports the trace fingerprint and seven lifecycle
  counters separately from the still-deferred Bullet trail.
- Coalesced January's redundant one-NEWPUFF-chain-per-Piece scheduling to one
  bounded chain per Explosion parent. Admission and a real three-frame proof
  cover NEWPUFF, parent detach with surviving Smoke, child rollback, natural
  expiry and exact event/branch/quota cleanup.
- Added a measured Player-to-Vehicle readiness document. It records that retail
  Player state is embedded in `Vehicle.Default`, the real vessel/dynamics core
  already exists, and the remaining critical path is observer-to-Vehicle input,
  tick and camera ownership rather than another Player object implementation.
- Activated the May `Explosion::m_useLight` gate through the existing
  transactional light chain. Valid Explosion commands now retain a rendering
  owner until `m_lightTimeLife`, publish the exact offset/color/radius and
  brightness for each frame, then remove through a self-owned expiry event.
- Restored the exact resource-free January 255-entry Explosion brightness curve
  while leaving texture, model, Smoke, sound and other heavy presentation caches
  unresolved. Hermetic and real-observer regressions prove graph-light metadata,
  expiration, a detached following frame and complete event/pool/global-light
  rollback.
- Added `explosion_subject_light=1` and the stable
  `useLight-brightness-frame-expiry` lifecycle diagnostic. Explosion particles,
  sound, Spark/barrel-Smoke children and Bullet trace remain deferred.
- Removed a single-Level test assumption exposed by the full retail sweep.
  Visible light admission now validates the whole unordered attribute roster,
  deterministically selects the longest-lived enabled entry and uses current
  view/simulation time, covering Levels whose first stored entry disables light
  or lasts only `0.1` seconds.
- Activated the May-only Explosion impulse contract. The bounded radial loop
  now dispatches only to the lifecycle-bound local `Vehicle.Default`, computes
  `Normal(target - explosion) * damage * m_impulseCoeff`, and invokes the
  recovered vessel response with factor `5.0`; zero-distance impacts remain a
  finite zero vector.
- Restored the May `IVessel` impulse/mass ABI at vtable slots `+0x6c/+0x70`.
  EMV and wheeled vessels load the real per-section `fMass` from
  `vessels.cfg`, use the binary-confirmed `1000.0` fallback for invalid/missing
  values, and update speed by `impulse * factor / fMass`.
- Added atomic Explosion-to-Vehicle binding, release-time unbinding, readiness
  and vessel-mass diagnostics, plus a hermetic offset-impact proof of damage,
  direction, coefficient, factor and one-and-only-one impulse dispatch.
- Replaced the registration-only Explosion placeholder with a bounded,
  initially non-rendering and non-audible impact command. It safely resolves the encoded
  90-field ExplosionAttr index, retains the Bullet master in an explicit
  payload, applies the recovered radial `IUnit` damage/friendly-fire/player
  attribution contract and originally removed itself immediately after one
  execution; the separately admitted light lifecycle above now retains only
  the rendering owner when enabled.
- Connected Bullet waterline and collision decisions to an atomic Explosion
  child batch. A water splash is queued before a later impact, both children
  reserve sufficient pool capacity before allocation or event publication,
  unexpected partial allocation rolls back every child, and self-owned queued
  events can be cancelled without
  confusing the damage owner with the event owner.
- Added Explosion/Bullet-effect admission and diagnostics. Startup now proves
  invalid-start rejection, allocation rollback, queued-event rollback,
  immediate execution, clean pool reuse and a `2 batches / 3 children / 1
  splash-first / 3 rollbacks` impact transaction. The Arena smoke additionally
  applies one real radial hit to a safe `IDynamicObject + IUnit` target and
  verifies damage, position, timestamp and owner.
- Recorded the remaining retail boundary explicitly: Explosion particles,
  sound and Bullet trace rendering remain disabled; impulse and bounded light
  are independently admitted and do not imply full presentation parity.
- Activated the isolated Bullet collision cadence. Every accepted start now
  schedules both movement and `b_EVC_CHECK_COLLISION`; collision checks select
  the earliest valid dynamic-sphere or decoded scene/order hit, preserve the
  retail scene-wins-ties rule, bound waterline crossings and remove the Bullet
  with both event queues rolled back. Explosion/Spark/Smoke creation remains
  disabled until those children have bounded lifecycle owners.
- Added collision admission evidence: corrupt payloads and stale labels are
  rejected without mutation, four sphere cases, three earliest-hit cases and
  four waterline cases execute deterministically, a real scene-backed startup
  traverses `Order()->Bump`, and the seance smoke drives the real Arena spatial
  query against a safe `IDynamicObject` target through hit/removal/pool reuse.
- Replaced the registration-only Bullet placeholder with a real bounded
  non-rendering/non-audible subject. It consumes the exact retail `b_EV_START`
  payload, resolves the encoded BulletAttr index without calling the unsafe
  legacy `setAttribute()`, normalizes launch direction, schedules timestamped
  movement ticks, applies the recovered `-9.8` gravity equation and removes the
  projectile when it crosses the ground plane.
- Added Bullet subject lifecycle admission and diagnostics. Every public/retail
  seance rejects malformed payloads, invalid encoded attributes and zero
  directions; proves a numerically exact free-flight tick, ground removal,
  pending-event rollback and clean pool reuse; then publishes a stable subject
  fingerprint with zero live probes. All nine installed May Levels pass using
  an attribute selected from their own exact roster rather than assuming the
  non-universal `Bullet.Sec` name.
- Recorded and isolated three legacy Bullet hazards before activation: the
  shared attribute setter uses `index >= 0 || index < capacity`, the first
  trace step reads `m_viewTrace[-1]`, and old removal leaves Bullet-owned
  movement/collision events queued. Spatial collision and safe waterline
  classification are now admitted; splash/explosion/Spark creation, sound,
  skin/light and trace rendering remain disabled until their owners can be
  admitted with the same rollback standard.
- Executed the exact root `BULLET.SCI` plus each selected Level's
  `SCINC/bullet_loc.sci` through original `main_CreateBullets()` ordering.
  Seven May raw identities now cover all nine Levels with exact attribute and
  Bullet-table count/capacity contracts; the public January fixture remains a
  separately admitted source-only identity.
- Added atomic Bullet dependency publication across Spark/SparkAttr,
  Explosion/ExplosionAttr, Smoke/SmokeAttr, optional WAV/Skin and trace
  textures. Full-roster preflight plus renderer texture checkpoints prove both
  unresolved and already resolved failures leave every cache and texture owner
  unchanged.
- Linked the original empty retail `Spark(40)` subject table required by every
  May `localmain.sci`. Bullet subjects retain the exact Level capacity and now
  execute the isolated free-flight, ground-removal and collision-query
  lifecycle described above. Effect-child and renderer activation remain
  separate reviewed frontiers. Spark pool allocation is now non-throwing and
  its historical one-past index check is corrected before the table enters
  modern production.
- Added Bullet raw/reference and subject-table diagnostics, dedicated extended
  issue bits, corrupted/tableless source probes, live dependency mutation and
  complete reconstruction coverage. Palette-derived reference identities
  intentionally distinguish day/night Levels while remaining identical for
  installed and retail-disc data.
- Preserved the retail Bullet writes to unknown exact serializer names `massa`
  and `m_lifeTime` as historical no-ops. The recovered class owns `m_massa`
  instead; no speculative lifetime or alias field is introduced.
- Replaced the synthetic two-entry Vehicle attribute bootstrap with each
  selected Level's exact `SCINC/VEHICLE.SCI`. Production now executes original
  `main_CreateVehicleAttr()` and `main_CreateVehicle()` ordering and publishes
  known May count/capacity/raw fingerprints while keeping Vehicle's own
  Panel/Taxi/Bullet caches explicitly deferred.
- Added atomic Taxi Skin/VehicleAttr/Corpse dependency resolution. All entries
  preflight into temporary storage before any of five cached fields commit;
  source-only and live-retail failure probes prove both unresolved and already
  resolved rosters cannot be partially mutated.
- Linked the original empty retail `Corpse(100)` subject table with its dynamic
  rendering base. It now supplies Taxi's real table dependency and publishes
  exact capacity, zero live objects and a stable identity without claiming
  Corpse gameplay activation.
- Added Vehicle raw roster, Taxi resolved-reference and Corpse subject-table
  diagnostics plus extended source/table/roster/reference issue bits. Stable
  reference identities use symbolic targets rather than process-local Arena
  indices, while readiness still verifies the actual cached values.
- Added missing, corrupted and tableless Vehicle rollback coverage, public
  January Vehicle fixture admission, repeated reconstruction and full May E/G
  parity for all new identities. Preserved Level.03N's unknown
  `m_initialDamage` write as the historical exact-name serializer no-op.
- Executed every retail `SCINC/TAXI.SCI` `main_CreateTaxiAttr()` program in
  `LEVEL0.SC` order as the first isolated slice of the heavier
  People/Tank/Taxi/Bullet graph. All nine May Levels publish their exact
  `TaxiAttr` counts/capacities; their dependencies are now resolved by the
  subsequent transaction described above.
- Added sorted Taxi attribute fingerprints for seven May roster identities
  plus the public January fixture, exact installed/mounted parity, repeated
  reconstruction, missing-source and corrupted-roster rollback.
- Hardened the extracted Taxi attribute pool with nothrow allocation and
  deterministic null cache/ObjectID initialization before any legacy
  assertion-based reference update can run.
- Preserved the full legacy 64-bit Arena issue word and added a separate
  extended issue word for Taxi source/table/roster failures without
  renumbering an established diagnostic bit.
- Added Taxi readiness, count, capacity, raw/reference fingerprints and
  extended-issue startup diagnostics.
- Executed the exact comment-aware retail `main_CreateFarters()` program after
  its root attribute fragment. Level.04D now keeps all 23 original Farter
  objects and their 23 child SoundObj commands alive for play; the other eight
  Levels retain their exact active-empty or commented-absent states.
- Added atomic device-free `DistMax=300` initialization (`DistMax2=90000`),
  rejection of invalid/overflowing distances and exact restoration of both
  legacy globals on failed initialization and repeated shutdown.
- Added a real Arena-frame audible-zone proof. A near observer starts one of
  Level.04D's persistent sounds and a far observer ends it, producing audited
  `near_frame=1`, `far_frame=0` diagnostics without claiming speaker output.
- Added persistent Farter/SoundObj roster, distance and near/far-frame startup
  diagnostics plus a roster fingerprint that includes exact attribute names
  and positions. Missing and malformed subject scripts now prove complete
  transactional rollback.
- Prevented the fragment script runner from restarting an already running
  `SimulationContext`. Newly attached programs receive their own wake-up from
  `addObject()`; replaying `KR_WAKE_UP` across the live world could mutate the
  object queue during traversal.
- Activated the original `Farter` subject table as the first real SoundObj
  consumer on the five retail Levels that actually declare its capacity-25
  pool. `START_FARTING` now binds a verified FarterAttr, creates and positions
  a child SoundObj, and the original audible-zone enter/exit callbacks drive
  logical START/END before complete parent/child rollback.
- Added Farter subject readiness, capacity/fingerprint and audible diagnostics,
  plus comment-aware active/absent script classification and repeated focused
  and retail lifecycle coverage. The smaller disposable Factory probe remains
  for empty-table fixtures, while populated Level.04D uses its real roster.
- Restored `ct_Subject::addNotify/removeNotify` ownership in Farter, initialized
  its formerly indeterminate child ID, reset every pooled field, rejected
  malformed/unknown START payloads and fixed the class table's one-past bound.
- Activated the original `SoundObj` class table as a device-free command-state
  boundary. Every May Level now creates the exact capacity-250 pool; real
  `SET_WAV`, `MOVE`, `START`, `END`, `updateSound()`, removal and pooled reuse
  execute without requiring Intel RSX or claiming audible playback.
- Added `sound_object_initialized`, capacity, stable fingerprint and explicit
  `audio_backend=device-free-command-state` startup diagnostics. Focused,
  service and executable regressions prove complete table/name/state rollback
  and reconstruction in Debug and Release on both retail roots.
- Decoupled `SetSoundAttr()` metadata and `SoundObj` table resolution from the
  legacy RSX device pointer. Level.04D's four Farter attributes now become
  runtime-ready against verified live WAV objects while audio output remains a
  separate replacement-backend frontier.
- Hardened the legacy sound pools: `SoundObj` now resets all emitter, playback,
  position and WAV state, releases emitters idempotently, rejects malformed
  event payloads and one-past-capacity access, and validates WAV pointers
  against the class table's live membership rather than stale pooled IDs.
- Activated the original bounded `DynSmoker` brightness, light-chain and corona
  rendering path. `Smoker.Attr.FireMd` now publishes one real scene light and
  one exact retail corona sprite after its first MOVE, then proves complete
  light, draw, event and subject rollback on removal.
- Added pure `smoker_light_corona_initialized` startup diagnostics, focused
  lifecycle coverage and an installed retail frame proof for the resolved
  corona texture handle, alpha/color metadata and light parameters.
- Split the legacy light chain implementation from its recovered minimal
  `CViewObject::SetLight` adapter so bounded and full-object consumers retain a
  single symbol owner. Fixed the chain's signed `1 << 31` mask overflow and
  added a regression that publishes all 32 supported lights as `0xFFFFFFFF`.
- Activated bounded production `DynSmoker` emission as the preceding isolated
  boundary. Real observer culling now schedules the original timed MOVE, both
  retail `Smoker.Attr.Corpse` and terrain-bound `Smoker.Attr.FireArea` create
  real child `Smoke`, and the child crosses the already recovered alpha-sprite
  draw path.
- Added `smoker_emission_initialized` diagnostics plus focused and retail
  lifecycle proofs for parent scheduling, child creation, visible drawing and
  complete parent/child rollback. Normal startup only checks capability and
  does not consume the legacy process-global PRNG.
- Cancelled subject-owned queued work from `Smoker::removeNotify()` and
  `Smoke::removeNotify()`. The legacy context removes an object without
  cancelling its events, so every new periodic subject must now prove queue
  cleanup explicitly.
- Activated the real visible `Smoke` path in the bounded production owner.
  A live retail `Smoke.Attr.Trace` now crosses Arena culling, scene dynamic
  promotion and the software alpha-sprite draw callback, then leaves no object,
  queued MOVE, sprite draw or dynamic-map ownership behind on the next frame.
- Added `smoke_rendering_initialized` runtime diagnostics and capability
  versioning for the now-active Smoke draw boundary.
- Replaced `CLandDynamicMap::RemoveDynamic()`'s whole-cell clear with exact
  circular-list unlinking. A two-object same-cell regression proves that
  detaching one view object preserves its sibling and that interrupted-frame
  rollback leaves the map empty.
- Made the land-dynamic emptiness assertion inspect dynamic cells as well as
  light masks, turning the existing frame-release check into a real ownership
  invariant.
- Activated terrain-bound `Smoke` placement against the published real
  `CViewScene`. Both START forms now snap `m_onLand` smoke to the decoded
  terrain, fail closed when no scene exists, and retain exact MOVE/pool/event
  rollback. All nine installed Levels pass the real `Smoke.Attr.FireArea`
  lifecycle in Debug and Release.
- Added `smoke_terrain_initialized` runtime diagnostics and made terrain-bound
  Smoke part of composed game-service readiness without consuming the global
  gameplay PRNG during startup.
- Declared the recovered fixed-font runtime as a real transitive dependency of
  `CViewTerrain`, removing an accidental executable-level link-order dependency
  exposed by the scene-bound Smoke target.
- Activated the real non-land `Smoke` simulation lifecycle in the bounded
  production owner. Startup validates the real retail `SmokeAttr` without
  consuming gameplay randomness; isolated and retail-service gates prove
  `START`, blob creation, queued MOVE scheduling, state evolution,
  hide/removal and exact pool reuse.
- Added fail-closed Smoke simulation validation for missing attributes,
  terrain-dependent attributes when no scene is published, invalid time steps
  and blob counts beyond the fixed four-entry legacy array. Reused pooled
  objects now reset every transient subject, view and blob field.
- Made `SimulationContext::removeEvent()` report whether it actually removed
  queued work, allowing lifecycle probes and callers to verify rollback rather
  than receiving the historical unconditional false result.
- Added the real retail `Smoke` subject table as a bounded production owner.
  Startup now creates the exact capacity-300 pool, proves deterministic
  create/remove reuse and publishes a stable table fingerprint before any
  Smoker reference can report runtime readiness.
- Added transactional publication of the retail `smoke.spr`, `flame.spr` and
  `corona.spr` resource set. Complete 256x256 sprite sets resolve every
  SmokeAttr image and Smoker corona cache; partial, corrupt or failed loads
  reject the seance and restore the shared texture cache exactly.
- Added stable Smoke visual-resource diagnostics and complete lifecycle
  coverage for source-only, partial, invalid and valid fixtures. All nine May
  Levels now publish `smoker_runtime_ready=1`; the resource-free public fixture
  remains an explicitly supported metadata-only path.
- Added deterministic initialization for `Smoke`, its view object and all four
  smoke blobs, plus the legacy `SmokeTable` one-past-capacity bounds fix.
- Added transactional SmokerAttr-to-SmokeAttr reference resolution with
  stable public/May fingerprints, fail-closed service readiness, atomic
  missing-target injection and complete reconstruction/rollback coverage.
- Added separate Smoker reference and visual-runtime diagnostics, allowing
  metadata-only fixtures to stay distinguishable from complete retail visual
  readiness.
- Added the real retail `DynSmoker` subject table as a bounded lifecycle owner.
  Startup now verifies the exact capacity-62 table with a real
  create/start/remove probe before Corpse references may report structural
  runtime readiness, and shutdown proves an empty reconstructed pool.
- Added deterministic `Smoker` member initialization, invalid-attribute guards,
  an object-table bounds fix and a focused two-cycle subject lifecycle test.
  Smoke emission, terrain placement, corona/light updates and rendering remain
  compile-gated until their reference graph is admitted.
- Added transactional Farter/Corpse reference resolution after WAV, Skin and
  SmokerAttr publication. Runtime diagnostics distinguish source roster,
  resolved metadata references and the still-deferred `SoundObj` dependency,
  with deterministic May retail fingerprints.
- Added failure-injection coverage proving that a missing Farter WAV or Corpse
  SmokerAttr target cannot partially mutate an already published attribute
  table.
- Added the first modern CMake/MSVC Win32 slice: the recovered legacy
  math/tagged-filesystem/assertion aggregates and an executable
  ABI/PRNG/vector/matrix smoke test.
- Added a nested tagged-file round-trip test, including clean rejection of a
  truncated terminal payload.
- Added the complete legacy script compiler and runtime libraries to CMake and
  a smoke test that compiles and executes a minimal program in the bytecode VM.
- Added all eight translation units from the legacy Arena kernel library and an
  executable event-payload, label-registry and object-ID ABI contract.
- Added the complete Arena storage archive and a real `.sav` round-trip test
  covering read-only input, exact final-block reads and truncated data.
- Added the first object-base library boundary: both legacy Route translation
  units plus an executable geometry/interface/static-save contract.
- Added the complete legacy Fountain object as a compile-gated target, plus a
  renderer-independent state target and executable branch serialization/
  free-list reconstruction contract.
- Added all four legacy Vehicle translation units as a strict compile gate,
  plus a renderer-independent static-state target and an exact legacy `.sav`
  record-order/byte-round-trip contract.
- Added the legacy config parser and a controlled Vehicle-style configuration
  fixture covering string, integer, double and default-value lookup.
- Added strict Player and Artefact compile gates, a shared `ICarrier`/
  `IArtefact` behavior boundary and an executable carry/drop/save contract.
- Added an excluded Vehicle link probe that measures the remaining monolithic
  dependency surface without breaking normal builds or CTest.
- Added the complete legacy MPROJ implementation and an executable contract
  for its encoded tree links, exact-capacity typed heap, project lifecycle and
  8-byte project save record.
- Added a renderer-independent Level state owner and executable coverage for
  all 30 legacy defaults, named attribute bindings and save/load selection
  globals.
- Added a bounded DebugMap mission boundary and executable mission-pool/
  Hardware-subscription contract, while keeping the full recovered
  `dmap.cpp` as a strict warning-free compile gate.
- Added strict modern targets for the complete Arena physics unit, its
  renderer-independent math boundary and the recovered dynamic `Bump`
  algorithm, plus an executable angle/collision/ABI contract.
- Added renderer-independent owners for view projection, haze/waterline,
  ZAV scene/viewport pointers and script viewpoints, plus an executable
  defaults/projection/state contract.
- Added strict compile gates for the complete recovered `MOVINGOB.CPP` and
  `VESSEL.CPP`, a bounded scene/vessel runtime owner, and an executable
  moving-object draw/bonus contract that preserves the recovered message
  bytes without initializing graphics.
- Added strict compile gates for the recovered palette/assertion, graph,
  panel, 2D, image, fixed-font and Direct3D units, plus an executable graph
  runtime contract for palette colors and software viewports.
- Added a software `CGRPanel` archive/lifecycle owner with bounded image and
  fixed-font resource reconstruction, plus an executable valid/truncated-file,
  resolution-selection, viewport and control-state contract.
- Added a deterministic 8-bit panel pixel contract covering literal and
  transparent RLE runs, disabled drawing, indicator fill, arrow endpoints,
  sprite transparency/clipping and a fixed-font glyph; the local retail sweep
  now renders both resolutions of all 38 installed panels.
- Added exact owners for the legacy RSX COM identities, Taxi attribute registry
  and Supervisor timer/event service, plus an executable GUID/registry/time-skip
  contract that does not initialize RSX, graphics or the game shell.
- Added a strict recovered Hardware/Console/Commands/Briefing shell archive,
  shared shell-global ownership and a second excluded Vehicle link probe that
  exposes the shell's transitive executable frontier.
- Added the complete recovered Menu implementation as a strict archive and
  shared its process-wide `g_menu` owner with the original Supervisor source.
- Added a bounded software texture owner for the recovered `STextDB` prefix,
  4-bit alpha textures and fixed-point alpha sprites, plus a strict compile
  gate for the complete recovered Smoke implementation.
- Added an executable Menu texture contract covering valid, truncated and
  oversized `corona.spr` data, cache/reload identity, clipping, full and
  partial opacity blending and missing-framebuffer rejection.
- Added strict compile gates for the complete recovered ZAV, Supervisor and
  Publisher sources, plus executable Menu shutdown and repeated Publisher
  allocation/destruction contracts.
- Added executable contracts for the recovered console constant-string parser
  and briefing channel-map equality/interpolation behavior.
- Added a checked render-frame runtime boundary for the five software frame
  stages and the hardware-only z-list flush, plus an executable contract for
  missing-stage diagnostics, software ordering, null input rejection and D3D
  dispatch.
- Added the first recovered software-frame binding: real Arena/light begin,
  graphics finish, Arena end and dynamic cleanup stages now execute in their
  original order. The complete recovered `SCENE.CPP` is a strict compile gate;
  its still-isolated world draw reports a dedicated runtime issue instead of
  linking a 70-symbol monolith or pretending to render successfully.
- Extracted the normal recovered software `CViewScene::Draw` and
  `PromoteDynamic` path into its own strict archive. Bounded projection, haze,
  clip, light, dynamic-map and z-order owners reduce its real link frontier
  from 14 symbols to only terrain `SetViewPoint` and `FitInTrapezioid`; a new
  executable contract verifies the compact frame state.
- Extracted the recovered terrain frustum/reduction setup and parameterized
  all four generated trapezoid-fit orientations. The software scene now has a
  zero-symbol link frontier and a non-null active scene reaches its real
  `Draw` method through the recovered frame dispatcher.
- Added a strict compile gate for the complete recovered terrain renderer and
  fixed its Watcom-era debug-loop variable scope and ambiguous shift
  expressions without changing their calculations.
- Added the first normal-build Win32 `rr2nw.exe`. It accepts an explicit
  `--data-dir`, records version/revision/configuration diagnostics, validates
  the nine configured retail runtime directories without writing to them and
  stops at an explicit `pre-content-ready` marker. A synthetic launch smoke
  covers valid and missing data plus the read-only fixture contract.
- Added a strict compile target and excluded link probe for the recovered
  `mainproc.cpp` Win32 entry point; its first full-runtime measurement exposes
  49 Debug and 48 Release unresolved symbols rather than hiding the legacy
  connection frontier.
- Added a fail-closed game-entry runtime contract for graph, level, input,
  script, texture, frame and DebugMap services, with executable coverage for
  incomplete-runtime diagnostics and the complete configured dispatch order.
- Added bounded owners for the real `g_super` object, recovered observer
  state/draw behavior and original trivial Level lifecycle methods. The legacy
  `WinMain` link probe is now a normal Debug/Release build and CTest target with
  a zero-symbol frontier.
- Added the first recovered-entry production bindings: a registry-free 640x480
  software DIB graph with a real Win32 window/viewport, headless CI operation,
  idempotent allocation/cleanup, software texture maintenance and the recovered
  ZAV frame counter. Eight content/input startup hooks remain explicitly
  unbound, so legacy startup still fails closed before allocating the graph.
- Added a recovered pre-scene Level owner that validates the target directory,
  legacy config grammar and referenced scene before publishing a real
  `CConfigFile`. It preserves the original per-level working-directory
  contract, restores it on every failure and repeated shutdown, snapshots the
  recovered visual/debug settings and binds only the truthful config/deinit
  entry hooks; full scene initialization remains fail-closed.
- Added bounded structural ownership for serialized scene ordering and real
  land-object maps. Complete and decoder-only `OBJMAP.CPP` targets now compile;
  a synthetic branch/object/land/shelter/empty contract and read-only sweeps of
  all nine installed scenes verify Debug/Release parity without publishing a
  fake drawable scene or binding `initLevel`.
- Added the public recovered Level transaction behind `ZAV_InitLevel`: Level
  path/config preparation, palette/font/figure assets and the committed
  drawable scene now succeed or roll back as one unit. The normal Win32
  `rr2nw.exe` reaches a diagnostic `level-ready` marker on its configured
  retail Level, while an explicit bounded-startup gate keeps every other
  incomplete legacy hook table fail-closed.
- Added a bounded production service layer for the five remaining game-entry
  callbacks. It owns the COM apartment, a real `Session`/
  `SimulationContext`/`Publisher` graph, Level and inactive DebugMap event
  objects, the recovered timer and software-frame binding, Win32 message
  pumping, software frame presentation and complete reverse-order teardown.
  The normal executable now runs two real frames before `level-ready`; a new
  smoke contract covers missing-Level rollback, wake-up dispatch, unsupported
  Level-event diagnostics, inactive DebugMap safety, double shutdown and
  service reconstruction across all retail Levels.
- Added the first persistent interactive runtime: the recovered `KR_Hardware`
  translates real Win32 keyboard messages into legacy actions for a bounded
  observer camera initialized from `[Vessel] Init`. W/A/S/D, Space/left Ctrl,
  arrow keys and Escape now drive the normal executable until explicit exit;
  `--runtime-smoke` remains a deterministic two-frame CI path.
- Added a transactional real Arena seance behind the recovered service owner.
  The original storage registry and script compiler/VM now create the real
  `VehicleAttr` and `Vehicle` tables, `Vehicle.Default` and its `IVehicleIID`
  through a bounded bootstrap that uses the historical script event protocol.
  A dedicated smoke proves invalid-context rollback, idempotent double release
  and reconstruction with a fresh `SimulationContext`.
- Added a reusable bounded legacy-script host and runner ahead of further
  OBASE activation. The host owns the exact eight-slot event pool and the
  initial eight Arena/storage bindings; the runner owns newline normalization,
  compiler/process limits, non-local error containment and typed fail-closed
  diagnostics. A dedicated smoke covers invalid input, malformed source,
  invalid handles, pool exhaustion and complete Arena rollback.
- Added the first post-architecture OBASE expansion: the production bootstrap
  now creates and verifies the retail-capacity `Route` table, and the bounded
  host exposes `s_NewObject`, `s_NewObjectN` and `s_LoadRoute`. Its smoke loads
  a real route fixture through `IRouteObject`, covers both object-creation
  forms, preserves retail routes whose declared count is one too large, and
  rejects missing or malformed route data transactionally.
- Added a living compatibility ledger with stable IDs, evidence, current
  handling and revisit triggers for retail case folding, modified local data,
  day/night scene reuse, serializer sentinels, empty maps, ABI widths and
  accepted toolchain/ownership fixes.
- Added the atomic asset half of recovered Level initialization: bounded
  validation and ownership for `default.ptp`, `figs5x3c.fnt`, the empty
  figure-texture library and the `SCEH` scene header, followed by the original
  palette, haze, clip, fog and waterline publication. Malformed data,
  allocation failure and the legacy fatal `BSPCheck` path now fail with a
  diagnostic issue and restore the complete pre-Level state. All nine Levels
  from both the installed tree and mounted retail CD pass the read-only asset
  sweep; full object/terrain construction remains explicitly unbound.
- Expanded the software graph runtime contract to cover palette publication,
  clipped clears, opaque and doubled image blits, flat polygons, table-driven
  transparent polygons and offscreen scene lifecycle.
- Added a measured build-port audit for legacy compiler gates, ASM/ANG sources,
  packing directives and pointer/integer assumptions.
- Added push-based Windows CI for `develop` and `master`, covering M0 unit tests
  and Debug/Release MSVC x86 configure, build and CTest runs.

- Added the Windows-first 1.0 roadmap with a modernization-first execution
  order: automated evidence first, modern CMake/x86 vertical slice second, and
  the legacy Watcom build as a non-blocking reference lane.
- Added reference-build, retail-parity, architecture, data-provenance,
  behavior-decision and release-process contracts.
- Recorded the verified May 1999 retail baseline, source/retail file-diff
  counts, local installation classification and known artifact hashes.
- Recorded the high-confidence DEP/PE correlation for repeated retail
  `0xc0000005` crashes and prohibited global DEP disabling as a product fix.
- Added standard-library Python and PowerShell M0 tooling for deterministic
  manifests, normalized-text diffs, PE/import/RVA inspection, stable parity
  IDs, private Windows-state capture and bounded launch observations.
- Added a verified read-only May 1999 retail fixture and a redacted public M0
  baseline bound to the complete private evidence by SHA-256.
- Protected the recovered `nw/` tree from automatic text/line-ending
  normalization while standardizing new project files on UTF-8/LF.

- Added the real `SmokerAttr` owner and exact root-script bootstrap, including
  deterministic derived caches, public/May complete-roster fingerprints and
  transactional missing/corrupt-source rejection. May's additional
  `Smoker.Attr.Train` is preserved as retail data.
- Added a bounded Level-local WAV metadata catalog and real `WAVObj` owner.
  Production now executes exact `LOADWAV.SCI`, checks the live object roster
  against preflight, preserves the May trailing flags word and uncached
  `LoadWAVEx` entries, and publishes counts/capacities/fingerprints without
  activating the legacy RSX audio backend.
- Added a direct WAV catalog smoke and expanded Arena/service/executable
  contracts to cover missing/corrupt WAV and Smoker input, reconstruction and
  all nine installed/mounted retail identities.

### Fixed

- Fixed extended-arrow release handling in the legacy Hardware translator.
  The current extended key is now matched by its complete configured code, so
  `WM_KEYUP` consumes the explicit released state instead of consulting a
  potentially stale `GetKeyState` result.
- Fixed paired movement and camera input after fast overlaps such as `W+A`,
  `A+D` or `Left+Right`. Complementary bindings now use Windows' physical
  asynchronous key state instead of the message-queue-local state, so a stale
  opposite key cannot reassert strafe or turn after release.
- Added active-window physical reconciliation for the five canonical Vehicle
  axes. Every interactive frame now compares the remembered forward, strafe,
  vertical, turn and look values with actual WASD/arrow state and journals any
  correction, preventing one malformed or missing legacy event from becoming
  permanent movement.
- Normalized Vehicle movement, strafe, vertical, turn and look input into the
  same five canonical axes used by the fallback observer. Opposite action
  names no longer leave contradictory held-state or continuation-journal
  entries, and shutdown diagnostics now publish the final axes.
- Fixed sticky free-observer movement and camera rotation when opposite keys
  overlapped. Legacy Hardware already emits one signed combined value per
  action pair; the observer now owns one canonical axis instead of retaining
  contradictory per-key values, and focus loss clears every observer axis.
- Fixed mid-frame Vehicle input partitioning in both `CVesselWheels` and
  `CVesselEmv`. Their collision sweep had divided an offset accumulated across
  the whole frame by only the final time slice after a control event; on
  Level.04D an `X`/`W` boundary turned ordinary movement into speeds of 162,
  then 1709 and an `EXCESSIVE_SPEED` rollback. Sweep velocity and duration now
  use the same accumulated frame interval, while the rollback remains as a
  diagnostic safety net.

### Changed

- Kept software corona colors out of persistent identities: the legacy
  `GRTransparentColor` value is a process-local transparency-table pointer,
  not portable packed RGB. Metadata resolution now preserves source RGB while
  leaving renderer-derived corona handles null.
- Split legacy attribute update into a device-independent reference phase and
  a later subject/device activation phase. Farter no longer needs a live RSX
  device to cache loaded WAV metadata, and Corpse resolves the real loaded
  Skin model without sending a renderer-coupled query event.
- Declared the Skin resource owner's recovered view-frame dependency directly,
  so focused consumers link the model decoder without relying on accidental
  transitive service libraries.
- Split the Vehicle seance into an Arena transaction, a script execution owner
  and a script-to-engine binding host without changing the public seance API or
  bounded bootstrap behavior. Future OBASE bindings can now be added in tested
  groups without growing one monolithic startup function.
- Made Route coordinate parsing reject malformed and non-finite records instead
  of inspecting uninitialized doubles. Clean EOF now safely clamps the node
  count for four verified retail routes whose headers are one too large;
  route paths remain bounded to the historical event payload, and class-table
  release resets the static node pool.
- Taught the recovered file/math serialization headers to preserve one-byte
  packing under MSVC with balanced push/pop pragmas.
- Added equivalent MSVC packing for the serialized view-plane structure and a
  native `__debugbreak` implementation for the kernel's Watcom `Int3` helper.
- Split low-level `PIN_SaveFile` I/O from `SaveGame`/`LoadGame` orchestration so
  storage can link independently while retaining both legacy entry points.
- Hardened save reads against truncated, oversized and unaligned data; made
  headers deterministic and corrected long/unsigned-long attribute formatting.
- Split the modern `SimulationContext` core and world-save dependency objects
  while retaining the original combined Watcom compilation path and symbols.
- Moved `Session` static pointer definitions out of Supervisor ownership,
  initialized free object-slot names and released the context object index.
- Shared Fountain branch serialization and pool reconstruction between the
  original `Fountain.obj` path and the modern state-only archive member.
- Shared Vehicle static definitions and save/load code between the original
  Watcom objects and the modern state-only archive without changing the legacy
  record order or adding the historically unsaved `m_spY` field.
- Moved the original sound/RSX global definitions into a shared state fragment,
  allowing storage and object-base components to link without initializing RSX.
- Reduced the measured Vehicle link gap from 77 to 53 unresolved symbols by
  connecting real config, Player, carrier and sound-state owners.
- Reduced the measured Vehicle link gap again, from 53 to 39 unresolved
  symbols, by connecting the real Level, MPROJ and DebugMap mission owners.
- Reduced the measured Vehicle link gap from 39 to 34 unresolved symbols by
  connecting the real collision, corpse and god-mode state owners.
- Reduced the measured Vehicle link gap from 34 to 26 unresolved symbols by
  connecting the recovered scene/view state and accessor owners.
- Reduced the measured Vehicle link gap from 26 to 22 unresolved symbols by
  connecting recovered moving-object, shot, phased-movie and Vessel draw
  dispatch plus Vessel bonus ownership; no scene/vessel symbol remains in the
  probe.
- Reduced the measured Vehicle link gap from 22 to 17 unresolved symbols by
  connecting the recovered graph defaults, viewport lifecycle/activation and
  palette-backed `GRCreateColor`; the six panel methods remain an explicit
  renderer dependency instead of placeholders.
- Reduced the measured Vehicle link gap from 17 to 12 unresolved symbols by
  connecting the real software-panel constructor, destructor, resolution
  selection and open/close lifecycle. `CGRPanel::Draw` remains the sole panel
  symbol at the polygon/ASM frontier.
- Reduced the measured Vehicle link gap from 12 to 11 unresolved symbols by
  translating the `PANELA.ANG` background blitter and connecting real software
  indicator, arrow, move/fill sprite, digit-font and crosshair drawing.
- Reduced the measured Vehicle link gap from 11 to 5 unresolved symbols by
  connecting all four exact RSX GUIDs, the real `TaxiAttr` table and recovered
  `SUA_SkipTime` behavior; only the Hardware/Console/Briefing shell cluster
  remains.
- Resolved all five symbols in that shell cluster through their recovered
  implementations rather than stand-ins. The deeper shell probe first exposed
  37 dependencies, then reduced them to eight by connecting the complete
  console parser, bounded software graph/palette/image/polygon behavior and
  the real briefing channel-map implementation. Connecting the real Menu
  archive resolves `g_menu` and `Menu::Deactivate`; its complete vtable and
  implementation expose five initialization/teardown edges, leaving 11
  measured symbols rather than concealing them behind a placeholder menu.
- Shared the bounded `g_loadSmoke` cache/loader between the recovered Smoke
  source and modern Menu owner, and translated the required `alphaspr.asm`
  software path to bounded C++. These real owners reduce the deeper shell
  probe from 11 to 9 symbols; the remaining Menu edges are the ZAV/Supervisor
  shutdown sequence rather than texture or drawing placeholders.
- Reconstructed the Menu exit sequence as armed ZAV and Supervisor lifecycle
  owners. Scene, figure library, viewports, profile/device and vehicle/session
  resources are released in recovered order, nulled before callbacks and safe
  on empty or repeated shutdown. `Session` now releases detached list nodes
  and its remaining nodes at destruction, Publisher matches both array
  allocations with `delete[]` and full-unsubscribe now walks every registered
  event instead of consuming an uninitialized label. Its non-standard Watcom
  derived-member action casts are replaced by class-local event dispatch rather
  than an ABI-changing compiler switch. ZAV overall diagnostics avoid
  zero-duration division and bounded-buffer truncation. These real owners reduce
  the deeper shell probe from 9 to the six render-frame symbols.
- Resolved the final six shell-probe symbols through a checked frame dispatch
  contract instead of pulling the monolithic ZAV, Supervisor and Direct3D
  objects. Unconfigured stages are observable errors, software never invokes
  the hardware z-list callback, and the deeper shell probe now links and runs
  in both configurations. Binding those stages to the recovered scene/arena
  implementations remains the next executable tranche.
- Replaced the legacy-entry measurement's monolithic ZAV/Supervisor archive
  activation with bounded startup owners. This separated 49 Debug/48 Release
  transitive unresolved symbols into 13 direct entry dependencies, connected
  real Fountain and Supervisor state, and closed the linker frontier without
  treating any unimplemented startup service as successful.
- Replaced the first graphics binding's installer-registry and DirectDraw
  requirements with the already recovered memory framebuffer and GDI DIB
  presenter. The Direct3D archive remains a compile gate; it is not activated
  merely to create the first stable modern window.
- Fixed `CChannelMap::operator==` infinite recursion, retained its loop index
  under standard C++ for-scope rules and removed the unrelated scene umbrella
  from that mathematical translation unit. Copy/self-assignment now retains
  capacity, flags and hold state. Made the console's internal log echo accept
  string literals without discarding constness.
- Hardened software graph entry points against missing devices and framebuffers;
  hardware-only paths now report unsupported instead of dereferencing absent
  DirectDraw/D3D state.
- Hardened MPROJ exact-capacity heap writes, repeated-seance heap cleanup and
  invalid project creation, and made commander traversal honor its table
  argument instead of the process-wide global.
- Bounded DebugMap mission names, text, route counts and route points; guarded
  missing route/font/context inputs; and routed exclusive input switching
  through the existing Hardware message protocol.
- Initialized the DebugMap viewport, active, draw-enable and follow-mode state
  in its constructor so the pre-`DebugMap::Init` bounded service path is
  deterministic and cannot enter the Hardware-dependent renderer by reading
  indeterminate flags.
- Made `KR_Hardware::ChangeRes` tolerate the headless service context and
  partially initialized graphics state, bounded each frame's Win32 message
  drain and removed duplicate default-window dispatch when the legacy input
  handler is attached.
- Initialized the terrain splitter's optional bump-coordinate pointers even
  when bump mapping is disabled. A real `[Vessel] Init` camera on installed
  `Level.05D` exposed the previous uninitialized reference as MSVC Run-Time
  Check Failure #3 before the first frame.
- Made legacy config whitespace classification pass an unsigned-byte value to
  the C runtime. The retail `vessels.cfg` files contain high-bit single-byte
  comment text that previously triggered the Debug CRT `isspace` assertion.
- Initialized `AttributeVehicle`'s transient panel, taxi and bullet-table state
  before its first scripted attribute update, preserving the historical field
  defaults while making partial startup and rollback deterministic.
- Normalized the embedded Vehicle bootstrap to CRLF before handing it to the
  recovered memory scanner. Its grammar treats byte 13 as end-of-line and
  advances by a two-byte EOL token, so raw LF source is not accepted.
- Consolidated `pVesselObj` under the extracted scene runtime owner when the
  full Vehicle archive is linked, avoiding duplicate process-wide state while
  preserving the original owner for historical builds.
- Added a standards-compliant MSVC typed-object debug declaration and explicit
  legacy renderer conversions and const-correct logging formats needed by
  strict modern consumers.
- Made the recovered graph error interfaces pointer-to-const and the panel
  texture-memory comparison unsigned without changing their values or control
  flow; made `GRCreateColor` assemble its result with unsigned shifts.
- Bounded panel resolution/control counts and embedded resource sizes, rejected
  truncated RLE/font/image records, unterminated control names and invalid
  digit counts, made missing crosshairs non-fatal and prevented digit-control
  formatting from overrunning its four-byte field; viewport creation now
  rejects invalid device/screen/origin state, and release clears all matching
  active pointers even after graphics-device teardown. Empty image and font
  owners now start with deterministic dimensions and pointers.
- Bounded software-panel RLE output to its declared resolution, validated font
  glyph tables before drawing and clipped sprite/font/control pixels to the
  active framebuffer; malformed control geometry is rejected or capped.
- Restored the original retail `SimulationContext` capacities of 4000 events
  and 5000 objects. The earlier synthetic 64/128 pool exhausted once complete
  WAV and Skin rosters coexisted and could enter a legacy teardown CPU-loop.

- Defined Windows 10/11 as the only mandatory platforms for 1.0.
- Allowed a modern x86 executable on x64 Windows for 1.0; native x64 is no
  longer a release blocker.
- Deferred Linux, macOS and multiplayer until after Windows 1.0.
- Moved manual testing out of the initial preservation/build milestones and
  into late platform smoke and the exact packaged release-candidate gate.
- Adopted permanent `develop` integration and `master` release branches with
  direct explicit release merges and annotated SemVer tags, without a required
  pull-request workflow.
