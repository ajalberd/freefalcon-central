# Falcon 4 campaign ground war: movement, combat and supply findings (FreeFalcon 6, for scanning other code bases such as BMS)

This document is written to be handed to a code-reading assistant together with another Falcon 4 code base. Every item names the
**original Falcon 4 source file** (BMS and FreeFalcon share the MicroProse layout; folder case varies, e.g. `CAMPAIGN/CAMPTASK/Gndunit.cpp`
vs `src/campaign/camptask/gndunit.cpp`), the **function**, and **search anchors**: comments or code lines that survived from the
original source and should still be greppable. Line numbers are not given; they differ between forks.

Each item says what the stock code does, how it was found (a counter, not a code read), what we changed (behind a config switch, so
the reader can see the FreeFalcon switch name), and what it measurably did. Effects are from our headless campaign runner (campsim:
the real campaign code, no 3D, deterministic seeds), Korea "Rolling Fire" scenario, 12-24 seeds x 14 days, means with a permutation
test. "No air" means a diagnostic mode in which no team flies missions; it exposes the ground war that air normally hides.

Earlier movement fixes (SimToGrid rounding, the 3-link capture front, reserve ping-pong, winners driving backwards, the path-cost
ceiling, partial paths) are in `ground-movement-fixes.md`; they are summarised in section A and were on in every run below.

---

## How to use this

1. For each item, grep the anchors in your code base. If the anchor is gone, the item may already be fixed or rewritten; read the
   function named.
2. Before changing anything, add the counter described under "Check". Every finding here came from a counter, and several confident
   code reads were wrong until a counter was added.
3. Expect interactions. Fixes that make units fight more also make the stronger side's artillery more effective, and some made the
   war longer, not shorter. Judge each change by whether the behaviour is right, then balance separately.

### Measurement traps we hit (read before trusting a number)

- **12 seeds is not enough.** Hours-to-win is bimodal. Two changes that looked like -33 h and -19 h at 12 seeds were -4 h and +/-0 at
  24 seeds. Use means and a permutation test, never medians, and confirm on 24+ seeds.
- **Hourly snapshots lie about contact.** A unit's Engaged/Combat flags are reset and recomputed every target check, and a column that
  captures a town has often moved on by the next snapshot. Count events where they happen (hooks), not from snapshots.
- **"Distance between old and new objective" is not distance driven.** When an order is re-pointed to a target near the unit, the new
  target can be 100+ km from the old one while the unit drives nowhere.
- **Build-to-build drift.** Our air tasking had a wall-clock cutoff, so two builds of the same code gave different wars seed by seed.
  Compare arms on one build only, and rerun the baseline on that build.

---

## A. Already-known movement/order fixes (see `ground-movement-fixes.md`)

| problem | where (file, function) | anchor | FreeFalcon switch |
|---|---|---|---|
| sim->grid conversion rounds, units cannot step south/west | `Find.cpp` `SimToGrid` | `FloatToInt32(` on a sim/GRID division | `SimToGridFix` |
| only secondaries 1-3 links from the front are capture targets; chains of bridges/junctions freeze the front | `Gtm.cpp` `IsValidObjective`, `GetAddBits`; `Camplist.cpp` front marking | `case GORD_CAPTURE:` with `IsSecondary()` and `IsNearfront()` | `GtmCaptureFront` |
| reserves bounce 3 links back and forth | `Battalio.cpp` `MoveUnit` (objective-valid check at the top) | `FindRetreatPath` after `IsValidObjective` fails | `ReserveHold` |
| a battalion whose capture target was taken by a neighbour drives ~49 km back as reserve | `Battalio.cpp` `MoveUnit`; `Gtm.cpp` `AssignUnits` reserve step | "We're only going to reorder the unit farthest" (code keeps the closest) | `ReserveNoPullback`, `GtmReserveFix`, `GtmReservesPerCycle` |
| rear armies never get orders (cost-to-arrive cap) | `Gtm.cpp` `ScoreUnit`, `Path.cpp` `CostToArrive` | `ObjGroundPathMaxCost` in `Falcon4.AII` | data: 500 -> 2000 |
| long moves fail forever (96-step cap, partial path thrown away, stale `last_obj`) | `Battalio.cpp` `MoveUnit`, `Gndunit.cpp` `BuildGroundWP`, `Path.cpp` | `MAX_DISTANCE` | `GridPathPartial` |
| attackers re-planned every cycle | `Gtm.cpp` `AddToLists` | "Units with valid orders are not reassigned" | `GtmKeepCapture` |
| one battalion per capture objective per cycle | `Gtm.cpp` `AssignUnits` | "Only take one objective per available unit" | `GtmCaptureUnits` (3) |
| a unit sent 100+ km to capture something | `Gtm.cpp` `Task` | (added code) | `GtmCaptureBestScore` (best target within 60 km) |
| objectives on water cells unreachable | `Gndunit.cpp` `DetectVs` | `ENEMY_SAME_HEX` capture | `WaterObjectiveFix` |

---

## B. Artillery

### B1. Guns never follow the front when the theater has no brigades

- **Where:** `Battalio.cpp` `BattalionClass::ChooseTactic` and `MoveUnit` (`GTACTIC_SUPPORT_UNIT`); `Gndunit.cpp` `PositionToSupportUnit`.
- **Anchors:** `if (CheckSpecial(tid) == 1 and GetUnitParentID() == FalconNullId)` / `&& ... == FalconNullId` with the comment
  "Check if part of a brigade"; in `PositionToSupportUnit`: "Brigade elements only", `brigade = (Brigade)e->GetUnitParent();`, and the
  distance test `d > range-2`.
- **Stock:** the support tactic is only valid for a battalion with a parent brigade, and `PositionToSupportUnit` only measures distance
  to the objective of a brigade sibling. A theater whose battalions have no brigades never runs it. Korea in FreeFalcon 6 has 0
  brigades (vanilla 4.0 Korea: 114), so all ~130 fire-support battalions sat on fixed artillery-site objectives the front left behind
  (Blue's guns 70-88 km behind the front by h72). Support calls kept coming and found no gun in reach.
- **Check:** per team, guns with an enemy within reach, and km from each gun to the nearest enemy, every 6 h.
- **FreeFalcon fix (`ArtFollowFront`):** a brigade-less fire-support battalion follows the nearest friendly battalion that is fighting a
  ground target or on capture orders within 20 km of the front; it keeps that target while valid (sticky), stands at half its reach
  behind it, and holds where it is if it cannot advance. Two side fixes were needed:
  - `Gndunit.cpp` `BuildGroundWP` routes from/to the unit's objective; a following gun was routed back to its old artillery-site post.
    Route to the objective nearest the destination instead.
  - `Battalio.cpp`: a gun that could not advance fell to `PickFinalLocation`, which sent it back to its post; the next tick it followed
    forward again (180-300 re-aims per 6 h per side, 50-90 km each). Hold instead.
- **Also a stock typo** in `Gtm.cpp` (the objective-list builder): `GORD_SUPPORT` (an order number, 7) is OR-ed into a mask of
  `COLLECT_` bits. Anchor: in the objective-list builder (`BuildObjectiveLists`), the test
  `if (add_now & (COLLECT_RESERVE | COLLECT_CAPTURE | COLLECT_SECURE | COLLECT_ASSAULT | COLLECT_AIRBORNE | COLLECT_DEFEND | GORD_SUPPORT))`
  just before `fs = ... DistanceToFront(ox, oy)`. Should be `COLLECT_SUPPORT`; as written, artillery-site scores keep a stale front distance.
- **Effect:** Blue guns with an enemy in reach at h96: 1.4 -> 10.7; Blue guns engaged: ~4 -> ~22; Red losses to artillery keep growing
  after day 2 instead of stopping.

### B2. Support calls: when, how far, and why they fail

- **Where:** `Battalio.cpp` `BattalionClass::DoCombat`; `Gndunit.cpp` `RequestSupport`, `RequestArtillerySupport`.
- **Anchors:** "Check if our target should call in Artillery/CAS against us (Only for enemy battalions with bad odds)", `GetOdds() < 20`,
  `RequestSupport(`, `art->SendUnitMessage(target->Id(), FalconUnitMessage::unitSupport`, `if (u->GetAproxHitChance(mt, d))`.
- **Stock:** a battalion calls for artillery only when the battalion shooting at it has odds below 20; there is no queue, a support
  message overwrites the gun's target and it fires one mission. `RequestSupport` searches for guns within `MAX_AIR_SEARCH` (the air
  radius), so "a gun exists nearby" means within that wide radius.
- **Measured (`ARTREACH`):** Blue got a gun for 2.4% of calls (DPRK 18%). When none could reach, the nearest gun was 34 km from the target
  on average against a reach of ~16 km; only 5% had a gun within 20 km; 72-87% of the nearest guns were already busy. Hit chance at
  range was not the problem (1-2%). Calls repeat every combat check while odds stay low, so raw call counts are inflated.
- **Not fixed.** It is a gun-count and coverage problem (~35 Blue guns for the whole front).

---

## C. Combat: why units near each other do not shoot

### C1. The 2001 self-detection gate drops most ground shots

- **Where:** `Update.cpp` free function `DoCombat(CampBaseClass *att, FalconEntity *def)`.
- **Anchor:** "2001-06-13 ADDED BY S.G. BEFORE WE CAN REALLY COMBAT, WE MUST SEE BE ABLE TO DETECT THE TARGET OURSELF", "Since this is
  for SOJ, limit it to battalions", `CanDetect(def)` followed by `StepRadar(0, 0, 1); return 0;`.
- **Stock (post-retail patch, present in the f4os tree and in FreeFalcon):** a battalion may only fire at a target it detects itself.
  It was written against radar jamming (stand-off jammers) but applies to every ground shot, including guns firing on a target their
  side has spotted. Retail 4.0 most likely did not have it; "artillery fires a lot in 4.0" fits.
- **Knock-on:** `BattalionClass::DoCombat` clears the target when the shot returns 0 (anchor: "Clear targeting data so we can look for
  another"), so the shooter's target is gone by the next check.
- **Measured (`DETGATE`):** 67-93% of battalion shots at ground targets were dropped (Blue 67-90%, DPRK 77-93%), mean 10-24 km; ~95% of
  the North's and ~70% of Blue's dropped shots were fire-support battalions. Direct-fire drops within 2 km were a few dozen a day.
- **FreeFalcon fix (`TeamSpotFire`, off by default):** a **fire-support** battalion may fire on a ground unit its own side has spotted
  (`GetSpotted(team)`), as artillery fires on an observer's report; direct-fire units still need their own line of sight; air targets
  keep the gate. Effect: artillery kills +6-14% over 5 days; without air the war tips toward the side with more guns (the North: 96 gun
  battalions vs 35), with air no change.

### C2. Target choice prefers a high-scoring enemy far away over the one in reach

- **Where:** `Gndunit.cpp` `GroundUnitClass::ChooseTarget`, `GroundUnitClass::DetectVs`; `Battalio.cpp` `BattalionClass::Reaction`.
- **Anchors:** `if (not e->IsFlight() and react >= best_reaction and d < react_distance)` (stock: `!e->IsFlight() && react >= best_reaction && d < react_distance`),
  `SetCombat(combat);` in both the ground and the air branch, `if (det bitand ENEMY_IN_RANGE and react) *combat = 1;`, `search_dist = GetDetectionRange(Air)` floored at
  `MAX_GROUND_SEARCH` (`GroundSearchDistance = 30` in `Falcon4.AII`).
- **Stock:** the target is the highest reaction score first, then the nearest. A target "detected" by the team (spotted) within the
  search radius counts, so battalions are "engaged" with enemies 30-55 km away. One `Combat()` flag serves both the ground and the air
  pick; the air branch can overwrite the ground one (measured: 0-2% of picks, not significant).
- **Measured (`FIRECOST`, `CLOSEPAIR`):** engaged manoeuvre battalions spend 14-18 h a day "engaged" with a picked target 30-55 km away,
  in weapon range on 1-5% of picks; enemy battalion pairs within 2 km target each other ~10% of the time.
- **FreeFalcon fix (`TargetInRange`, off by default):** among the candidates, the best enemy within weapon range wins over a
  higher-scoring one out of range. Effect: with air Blue won 24 h sooner at 12 seeds (p=0.002); close pairs still rarely target each
  other, because of C1.

### C3. Consumption: fighting is nearly free, because contact is rare

- **Where:** `Unit.cpp` `UnitClass::CollectWeapons`; `Battalio.cpp` movement supply charge.
- **Anchors:** "Total this vehicle's ammunition for supply purposes", `sup = GetUnitSupply() - ((GetUnitSupply() * shot) / total);`,
  "The '*2' for shots makes up for non-popular weapons not getting shot", `wc[i] = (wc[i] * sup) / 100; // Adjust for supply`;
  in `Battalio.cpp`: "RV - Biker - Reduce supply at higher rate" with `if (GetUnitMoved() > 20 ...)`.
- **Stock:** a salvo is (vehicles x fire rate) of each group's best weapon; its supply cost is supply x shots / total, where `total` is
  ONE vehicle's listed rounds of every weapon (small arms dominate). Integer arithmetic, so a gun battalion's salvo rounds to 0.
- **Measured:** movement is 90-94% of a battalion's supply use, firing at the ground 4-8%. Upper bound (`FIREMAX`: a full salvo on every
  combat check, 720 a day): supply empty in 2-8 h, shell load in 1-7 h, missiles in 9-36 min. Actual: ~1% of that bound. So the cost
  per shot is plausible; units are rarely in range. Weapon `Weight` in the data is unusable as a yardstick (many guns 0 lbs).
- **FreeFalcon fix (`SupplyChargeFix`):** keep the fractional firing cost and carry it to the next salvo (artillery paid 0.0 a day
  before).

---

## D. Movement and contact

### D1. Refused steps are charged as moves

- **Where:** `Unit.cpp` `UnitClass::ChangeUnitLocation`.
- **Anchors:** "Be optimistic- actually move the unit", `SetUnitMoved(GetUnitMoved() + 1);` before `if (DetectOnMove() < 0) nomove = 1;`
  and "If we couldn't move, put ourselves back where we started".
- **Stock:** the move counter that drives the supply charge is advanced before the step is refused; DPRK manoeuvre battalions had 85-92%
  of their step attempts refused and paid for them.
- **FreeFalcon fix (`SupplyChargeFix`):** undo the counter on a refused step.

### D2. Moving units do not stop for enemies (only for one in the same 1 km cell)

- **Where:** `Gndunit.cpp` `GroundUnitClass::DetectOnMove`, `ChooseTarget`, `DetectVs`; `Unit.cpp` `ChangeUnitLocation`.
- **Anchors:** `if (det bitand ENEMY_SAME_HEX)` setting `*nomove = 1` for battalions, `if (nomove) return -1;`, and
  `(not Moving() or g_bFireOntheMove)` / `FireOntheMove` in `Unit.cpp` (units shoot on the move and keep going).
- **Stock:** a column passes enemy battalions 2 km away, exchanges a salvo and keeps driving.
- **Measured without air:** the armies start in contact on the DMZ (37 of 91 Blue manoeuvre battalions within 10 km of an enemy at h0);
  within 6 h almost all are re-tasked from RESERVE to CAPTURE orders 25-45 km away (half driving sideways) and the gap opens to 10-50 km
  for the rest of the war.
- **FreeFalcon fix (`ZoneOfControl`, value 2, off by default):** a moving battalion that can shoot an enemy battalion stops, and that
  enemy becomes its target. Exempt: fire-support, air-defence, broken or retreating movers; fire-support, air-defence and broken
  enemies exert no zone. (Value 1, "stop if either side can shoot", was rejected: units stopped 5.5 km from enemies that out-ranged them
  and froze without firing.) Effect at 24 seeds: the Kaesong tug of war (D4) halves (36 -> 19 flips, p=0.006); war length unchanged.

### D3. Objectives change hands by occupation, mostly in passing

- **Where:** `Gndunit.cpp` `GroundUnitClass::DetectOnMove` (capture on the move), `DetectVs` (`*capture = 1` on `ENEMY_SAME_HEX` for an
  objective); `Objectiv.cpp` `CaptureObjective`; `Camplist.cpp` the "cut off" rule.
- **Anchors:** `CaptureObjective(o, GetOwner(), this);` in `DetectOnMove`; "This objective has been cut off" with
  `CaptureObjective(o, (Control)front, NULL);`.
- **Stock:** any unit stepping into an enemy objective's cell takes it, whatever its orders and whether or not a defender stands
  beside it. A defending battalion is placed by `PickFinalLocation`/`FindBestCover` NEAR, not on, its objective.
- **Measured (`CAPHOW`):** 63-84% of all captures, both sides, with or without air, are made in passing by a unit whose own objective is
  elsewhere. The cut-off rule accounts for 6-19%.
- **Experiment (`GarrisonBlocks`):** an objective cannot change owner while a non-broken battalion of its owner stands within one cell.
  Result (two theaters): ownership changes halve and the war gets sticky (Blue slower; the North parks air-defence and artillery
  battalions on its objectives). A modelling fix, not a balance fix; off by default.

### D4. What ground-only exposed on the road to the enemy capital (Korea)

- Without air, the Kaesong road hub changed hands 36-70 times in 10 days (3-7 with air); 121 of 155 North Korean takes were columns
  passing through. Blue's capture orders then went to retaking its own rear, and the Kaesong -> P'Yongyang chain (28 objective links)
  stalled at a bridge in several seeds. With air the passing columns are destroyed before they arrive.
- The capital itself was held only by air-defence battalions; the stall was in the approach, not the city.

---

## E. Ground tasking (Gtm.cpp)

### E1. Holders are never released, even on the offensive

- **Where:** `Gtm.cpp` `GroundTaskingManagerClass::AddToLists`.
- **Anchor:** "Units with valid orders are not reassigned", followed by `if (u->GetUnitOrders() != GRO_RESERVE)` (note: compares orders to
  a *role* constant; both are 0, so it works) and `IsValidObjective(orders, u->GetUnitObjective())`.
- **Stock:** a battalion on SECURE or DEFEND keeps it while the objective stays valid (ours, front or second line). A full-strength
  armoured battalion guarded a town 17 km behind the fighting for 109 h while its side was on the offensive; ~23 of ~80 Blue manoeuvre
  battalions were on secure/defend at any time.
- **FreeFalcon fixes (off by default), only while the side is on the OFFENSIVE:**
  - `HoldReleaseKm` (10): a healthy holder with no enemy battalion within that many km is offered for capture again; holders facing an
    enemy stay.
  - `AttackersAttack`: attack-role battalions (armour) are neither kept on nor given secure/defend.
- **Effect:** the long holds disappear (that battalion: 109 h -> 12 h longest stop) but at 24 seeds war length did not change (on top of
  D2: -3.8 h, p=0.79). Chosen as the better logic: `HoldReleaseKm` (situation-based, keeps real garrisons).

### E2. Capture scoring ignores where the enemy is

- **Where:** `Gtm.cpp` `ScoreObj`, objective-list builder, `AssignUnits`, `ScoreUnitFast`.
- **Anchors:** `return os + ss + ps - fs;`, "Only take one objective per available unit (highest priority first)",
  `50 + curu->score / 2 - FloatToInt32(Distance(ox, oy, ux, uy)) / 2` (fastest mode).
- **Stock:** capture targets are ranked by objective priority minus distance to the front, and each gets the best-scoring free unit,
  wherever it stands. Nothing looks at enemy units. There are far more objectives than battalions, so attacks go to empty objectives:
  84-92% of captures had no defending battalion within 2 km (`CAPDEF`). Not changed.
- **Also checked and ruled out:** a shorter capture reach (only targets within 15 km of the unit) leaves front units idle and makes the
  gap wider.

### E3. Air defence is half the army and never moves

- **Where:** `Gtm.cpp` `IsValidObjective` (`case GORD_AIRDEFENSE:` with `o->SamSite()`), `ScoreObj` (`case GORD_AIRDEFENSE: return os + ss + ps;`),
  `Battalio.cpp` `PickFinalLocation` ("we want to sit behind the objective" / the `SamSite()` sit-on-objective case).
- **Stock:** air-defence orders go only to friendly SAM-site objectives, ranked by priority with no front distance, and are kept forever
  by the keep-valid-orders rule (E1). Air defence is therefore fixed to the map's SAM sites. Korea: Blue's 76 AAA battalions sat a median
  182-256 km from the front, none within 20 km after day 2.
- **Data:** check the unit class movement type. In FreeFalcon 6 Korea all of Blue's air defence (76 AAA, 19 SAM) is `NoMove`; the North's
  103 AAA and 22 towed AAA are mobile, 56 of its 61 SAM battalions are not.
- **FreeFalcon switch (`AdFollowFront`, km of air reach, off by default):** a mobile air-defence battalion with short reach follows the front
  on the artillery-follow machinery (B1), 5 km behind the nearest friendly battalion that is fighting or attacking. With air it does what
  it should: the North's AAA at the front cut Blue's strike/CAS sorties by 12-14% and its kills on the ground by 12% over the first three
  days, and Blue won 23 h later (p<0.001). Without air the moving AAA is mostly destroyed.

### E4. An attacker whose target falls is sent across the front

- **Where:** `Gtm.cpp` `AddToLists` (the keep rule), `AssignUnits`.
- **Stock / FF6:** a capture order is dropped almost only because the target is now ours (taken by this unit, a neighbour or a passing
  column); the unit re-enters the pool and `AssignUnits` hands it a new target more than 30 km away 75-85% of the time (mean 49-102 km).
  Battalions zig-zag: one ordered to the next objective on the road drove 255 km in 35 h and ended 4 km closer.
- **Check:** for each dropped capture order, log why, and the distance from the unit to its next capture target.
- **FreeFalcon switch (`CaptureNextKm`, off by default):** on the offensive, an attacker whose target fell takes the best-scoring valid
  capture target within that many km of where it stands. Next-target distance falls to 20-38 km. Without air the war is decided far more
  often, both ways (19 of 24 seeds instead of 12, including 5 wins for the North); with air no change.

### E5. Artillery and air defence capture ground

- **Where:** `Gndunit.cpp` `DetectOnMove` (`CaptureObjective(o, GetOwner(), this);`).
- **Stock:** any battalion stepping into an enemy objective's cell takes it, guns and air defence included. With them following the front
  they made a quarter to a third of all captures.
- **FreeFalcon switch (`SupportNoCapture`, off by default):** fire-support and air-defence battalions do not capture. No change in war length
  with air; a cleaner front.

---

## F. Supply (the parts that touch ground movement)

- **Ground fuel is a supply top-up.** `Battalio.cpp` `BattalionClass::SupplyUnit`, anchor `supply = supply + fuel / 2;`: battalions have no
  fuel state; cutting fuel production cuts ground supply too. Cutting all production also grounds the air force, so "production 0"
  experiments measure air, not ammunition.
- **Supply binds the attacker only.** `Gtm.cpp` gives no capture orders below 50% supply (anchor `GetUnitSupply() < 50` in the tasking
  passes) and firepower scales linearly (`Adjust for supply`). Cutting the defender's supply starves it and changes little; cutting the
  attacker's stops the offensive (no air: Blue never wins, the North wins 3 of 12).
- Earlier supply-engine bugs (negative team need stopping all resupply, squadrons diluting battalion shares, truncated road losses):
  `CAMPAIGN-AI-FINDINGS.md` section 5.

---

## G. Counters worth porting (what to log)

| name | what | where to hook |
|---|---|---|
| ARTPOS / ARTFRONT | guns with an enemy in reach, km to nearest enemy | hourly scan |
| ARTREACH | per failed support call: nearest gun km, its reach, busy | `RequestSupport` |
| DETGATE | ground shots dropped by the self-detection gate, by shooter role, km | `DoCombat` (Update.cpp) |
| FIRECOST / CLOSEPAIR | hours engaged, picks in weapon range, km to picked target, salvos; enemy pairs within 2 km and whether they target each other | `ChooseTarget`, `CollectWeapons`, hourly scan |
| FIREMAX | full salvo on every check: supply % per salvo, hours to empty | hour 0 |
| CAPHOW / CAPDEF | captures by unit vs cut-off rule, in passing, and the loser's nearest battalion | `CaptureObjective`, hourly owner scan |
| FRONTGAP | manoeuvre battalions by km to the nearest enemy manoeuvre battalion | hourly scan |
| CAPSECT / CHURN | capture objectives and orders by sector; order changes per battalion per day by caller | `AssignUnits`, order-change hook |
| SUPACCT | per battalion per day: supply spent moving / waiting / firing, received, steps refused | movement, `CollectWeapons`, `SupplyUnit` |

---

## H. Results summary (Korea, 24 seeds x 14 days, Blue wins when it takes P'Yongyang)

| | no air: mean h to win (336 = none) | Blue wins | with air: mean h | Blue / Red wins |
|---|---|---|---|---|
| fixes A + B + C3 + D1 on | 301.5 | 9 / 24 | 143.9 | 23 / 1 |
| + `ZoneOfControl=2` | 298.4 | 12 / 24 | 133.5 | 24 / 0 |
| + `HoldReleaseKm=10` | 294.7 | 12 / 24 | 131.5 | 24 / 0 |

None of the differences in war length is significant at 24 seeds. The changes make the ground war behave correctly (guns follow the
front, columns stop and fight, captures are contested, armour attacks instead of guarding empty towns); war length must be set by other
levers. With air, aircraft still destroy about twice what the ground war does (~5,200 North Korean vehicles by h120 against ~2,500 to
artillery and ground fire combined).

## Open items

- Air defence (E3): in FreeFalcon 6 Korea, Blue's is immobile by data; making it mobile is a data decision.
- The approach to the enemy capital without air: half the seeds are still advancing at day 14; the rest are contested sectors.
- Blue loses ~1,100 aircraft to ground fire in 5 days (vs 171 in the air): not looked into.
- Artillery coverage (B2): calls fail on distance; only a gun-count/positioning question remains.
