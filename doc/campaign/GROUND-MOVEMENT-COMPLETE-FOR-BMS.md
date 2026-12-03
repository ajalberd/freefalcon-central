# FreeFalcon 6 Ground Unit Movement Changes — Prioritized Guide for Falcon BMS Developers

This document catalogs **every ground-unit movement, pathfinding, ground tasking (GTM), formation, and logistics-movement change** across the FreeFalcon git history (`07b12e2c` through `675f0444`), ordered strictly from **most critical bug squashes** to **optional "season to taste" design levers and new systems**.

Because BMS and FreeFalcon share the original MicroProse Falcon 4.0 campaign architecture (and diverge heavily in naming, line numbers, and later refactors), every entry provides:
- **Original MicroProse file & function** (FreeFalcon path shown; folder casing varies in BMS).
- **Greppable search anchors** from original Falcon 4.0 comments/code so BMS devs (or a code-reading assistant) can check immediately whether BMS already fixed or rewrote the code.
- **Root cause, measured effect** (from FreeFalcon's headless deterministic campaign runner `campsim`, 12–24 seeds × 14 days, Korea / Israel / Taiwan theaters), **fix**, and **pitfalls**.
- **FreeFalcon config switch name** (every change in FreeFalcon is switch-gated in `src/ui/src/f4config.cpp` so stock vs. fixed can be A/B tested).

> **Note on git history scope:** All commits from the initial import (`07b12e2c`) through the x64/DX11-12/VR port (`2f539b4a`) were compiler, syntax, and renderer port changes with zero ground-movement logic modifications. Every ground-movement change in the repository lives between `44053df7` and `675f0444`.

---

## Executive Priority Summary

| Tier | Category | Why It Matters |
|---|---|---|
| **Tier 1** | **Catastrophic Bugs, Stalls & Crashes** | Engine-breaking defects in MicroProse / post-4.0 code that freeze fronts, corrupt memory, hang at 100% CPU, or break basic movement/repairs. **Check every single one first.** |
| **Tier 2** | **Major AI Movement & Tasking Fixes** | Broken formation, reserve, capture, island/coastal, and support-unit behaviour that leaves large fractions of an army idle, zig-zagging, or deadlocked. |
| **Tier 3** | **Contact, Combat-Stopping & Capture Mechanics** | Why columns drive past enemies 2 km away without shooting, take towns in passing, or ignore damaged roads/bridges. |
| **Tier 4** | **Performance & Theater-Data Hardening** | Zero-behaviour-change CPU speedups (~40% faster campaign ticks) and safeguards for sparse or neutral theaters. |
| **Tier 5** | **"Season to Taste" Levers & Optional Systems** | Strategic posture/initiative tuning, ground fuel tank, supply truck convoys, and sticky player ground orders. |

---

## Tier 1 — Catastrophic Bugs, Stalls & Crashes (Check First)

### 1.1 `SimToGrid()` Rounding Bug Freezes South & West Movement
- **Where:** `src/campaign/camplib/find.cpp` → `SimToGrid()` (and every sim↔grid conversion).
- **Anchor:** `FloatToInt32(` dividing a sim coordinate by `GRID_SIZE_FT`.
- **Root cause:** `GridToSim(x)` returns the **center** of a 1 km cell (`x * size + size / 2`), placing every unit exactly `0.5` cells from each boundary. `SimToGrid()` uses `FloatToInt32()` (`fistp`/`cvtss2si`), which **rounds to nearest (ties to even)** rather than flooring. Single-precision rounding error on `x.5` causes **553 of 1,024** grid coordinates to read back `+1` cell too high. An aggregated battalion stepping into one of those cells while moving **south or west** immediately reads back its previous cell and never moves again.
- **Measured impact:** Froze the entire ground war. Tripling unit speeds or quartering terrain costs did nothing until this was fixed.
- **Fix (`g_nSimToGridFix`, default `1`):** Use `floorf(x / GRID_SIZE_FT)` (audit all grid↔sim helpers).
- **Quick BMS check:** Loop `i = 0..1023` and assert `SimToGrid(GridToSim(i)) == i`.

### 1.2 Long Moves Fail Forever: 96-Step Partial Paths Discarded + Stale `last_obj`
- **Where:** `src/campaign/camptask/battalio.cpp` → `BattalionClass::MoveUnit()`; `src/campaign/camptask/gndunit.cpp` → `BuildGroundWP()`; `src/campaign/camplib/path.cpp`.
- **Anchors:** `MAX_DISTANCE` (96), `GroundPathMax`, `GetUnitObjectivePath(&path, o, t)`, `last_obj` in `BuildGroundWP()`.
- **Root cause (three linked failures):**
  1. **Grid paths** cap at `MAX_DISTANCE` (96) steps and `GroundPathMax` (800) nodes. When either cap hits, the A* search returns failure (`0`) **along with the partial path so far**. Stock `MoveUnit()` throws the partial path away, clears waypoints, rebuilds the exact same unreachable waypoint, and fails every tick forever (70–230 km legs failed hundreds of times per unit; China never left the Yalu).
  2. **Objective routes** share the same 96-hop cap. A 300+ km move fails, `MoveUnit()` clears the unit's objective, and the unit sits idle until retasked.
  3. **Stale `last_obj`:** `BuildGroundWP()` starts routes from `last_obj`, which only updates when passing directly through an objective. After a cross-country leg, `last_obj` can sit 85–140 km behind the unit, so the first leg *back* to `last_obj` exceeds 96 steps (99% of `"no waypoints"` failures in logs).
- **Measured impact:** Path failures dropped from **9,765 → 12** across 4 × 6-day runs.
- **Fix (`g_bGridPathPartial`, default `true`):**
  - Accept a failed grid path if its endpoint is at least 2 km closer to `(nx, ny)` than the unit is now (battalions only keep ~8 steps in `SmallPathClass` anyway and replan from there).
  - Accept a failed objective path if its endpoint is at least 5 km closer to target `t` than `o` (`PartialObjPathGetsCloser()`).
  - In `BuildGroundWP()`, if `Distance(ux, uy, last_obj) > 10 km`, substitute `FindNearestObjective(ux, uy, NULL)`.
  - *Note:* Raising `MAX_DISTANCE` does not solve the structural limit; accepting partial progress does.

### 1.3 Capture Targets Stop 3 Links From the Front (Front Freezes Forever)
- **Where:** `src/campaign/camptask/gtm.cpp` → `IsValidObjective()`, `GetAddBits()`, `BuildObjectiveLists()`; `src/campaign/camplib/camplist.cpp` → front-line marking.
- **Anchors:** `case GORD_CAPTURE:` checking `IsSecondary()` and `IsNearfront()` / `IsFrontline()`; `"KCK EXPERIMENTAL: Try adding certain objectives twice"`.
- **Root cause:** Capture orders only allow **secondary** objectives (towns, depots, etc.) flagged front/second/third line—which is a **link hop count**, not distance. Bridges, junctions, SAM sites, and rail stops are never capture targets; they only flip when driven through. Whenever the next secondary sits ≥ 4 hops behind a chain of non-secondaries, the team has **zero valid capture targets** and the front freezes permanently (in Korea seed 103, Pyongyang sat 4 hops behind SAM → town → junction from h48 until campaign end).
- **Measured impact:** Blue reached Pyongyang in **8/8 runs** instead of **2/8**.
- **Fix (`g_bGtmCaptureFront`, default `true`):** Allow front-line non-secondary objectives as capture targets (`IsSecondary() || IsFrontline()`), and preserve `COLLECT_CAPTURE` in `GetAddBits()`.
- **Crash trap:** Non-secondary objectives can have `GetObjectivePrimary() == NULL`. Null-check `o->GetObjectivePrimary()` everywhere capture scoring/tasking touches it (e.g., `BuildObjectiveLists()`).

### 1.4 Reserve Units Ping-Pong Back & Forth, Burning Supply
- **Where:** `src/campaign/camptask/battalio.cpp` → `BattalionClass::MoveUnit()` (top-of-function objective validity check).
- **Anchor:** `FindRetreatPath` immediately after `!IsValidObjective(orders, o)`.
- **Root cause:** Every move tick re-checks `IsValidObjective(GORD_RESERVE, o)`, which requires a **secondary** objective. If invalid, stock calls `FindRetreatPath(..., 3)` (3 links back) and sets `GORD_RESERVE` on wherever it lands—which is a road, junction, or bridge **~90% of the time**. That destination is *also* invalid, so the unit retreats 3 more links on the next check, while GTM pushes it forward again on the next cycle.
- **Measured impact:** Caused **~1,843 wasted hops on day 1** for ROK (~7/battalion, half of all order changes in the theater), draining rear reserve supply at 2% per 21 km.
- **Fix (`g_bReserveHold`, default `true`):**
  1. A `GORD_RESERVE` battalion sitting on any friendly objective away from the front counts as valid and stays put.
  2. When a fallback lands on a non-secondary, step up to its secondary parent if that parent is a valid reserve objective.

### 1.5 Winners Drive 49 km Backwards & Front Units Drafted Into Rear Reserve (Four Linked Bugs)
- **Where:** `src/campaign/camptask/battalio.cpp` → `MoveUnit()`; `src/campaign/camptask/gtm.cpp` → `AssignUnits()` (reserve step).
- **Anchors:**
  - `battalio.cpp`: `IsValidObjective` failing on `GORD_CAPTURE` once the objective turns friendly → `FindRetreatPath`.
  - `gtm.cpp`: Comment `"We're only going to reorder the unit farthest"` followed by `Remove(curu)` inside the reserve candidate loop.
- **Root causes:**
  1. **Winning attacker retreats (`battalio.cpp`):** A `GORD_CAPTURE` order turns invalid the instant its target turns friendly (usually because a neighboring battalion took it first). Stock falls back 3 links as `GORD_RESERVE`, driving the victorious battalion **~49 km backwards** (~300 times/day for ROK—the #1 source of pull-backs).
  2. **GTM trims candidates before removing already-assigned units (`gtm.cpp`):** In `AssignUnits(GORD_RESERVE)`, stock trims the candidate list *first* and removes units assigned earlier this cycle *afterward*. On `GACTION_OFFENSIVE`, the unit(s) nearest the action objective already received `GORD_CAPTURE`, so the trimmed list ends up empty and **0 reserves ever move up** (`RES ... new 0` every offensive cycle).
  3. **Stock `Remove(curu)` bug & closest-first pullback (`gtm.cpp`):** The loop meant to keep the best reserve candidate actually removed `curu` (the *new* best) instead of `bestn` (the *old* best), and kept candidates **closest** to the action objective—i.e., front-line units—sending healthy front battalions 10+ km backwards (~115 times/48 h) because reserve objectives only score 20–60 km behind the front.
  4. **Attackers drafted into reserve (`gtm.cpp`):** Units marching on `GORD_CAPTURE` while >25 km from the front got drafted back into `GORD_RESERVE` every few hours (Taiwan save1 722nd Mech: 71 destination changes, 856 km driven for 36 km net progress, 79 direction reversals).
- **Fixes:**
  - `g_bReserveNoPullback` (default `true`): Healthy battalion whose capture target is now friendly holds it until GTM retasks; idle healthy units within 25 km of the front are excluded from `GORD_RESERVE` candidates (broken or `< 50%` supply units still pull back to refit).
  - `g_bGtmReserveFix` (default `true`): Filter out already-assigned units *before* selecting reserve candidates.
  - `g_bNoDraftAttackers` (default `true`): Never draft a unit currently executing `GORD_CAPTURE` into `GORD_RESERVE`.
  - Fix KCK's inverted `Remove(bestn)` bug, raise reserves moved per cycle from 1 → 8 (`g_nGtmReservesPerCycle`, default `8`; with 1/cycle, 100–200 idle reserves trickled forward at ~1/hour), and optionally prefer farthest-first (`g_bGtmReserveFarthest`, default `false`).

### 1.6 `BrigadeClass::DisposeChildren()` Infinite Loop at 100% CPU
- **Where:** `src/campaign/camptask/brigade.cpp` → `BrigadeClass::DisposeChildren()`.
- **Anchor:** `while (elements > 0)` calling `KillUnit()` on `element[0]`.
- **Root cause:** `KillUnit()` only detaches a child battalion if its parent pointer resolves, and returns immediately if `FEC_REGENERATING` is set. Either way `element[0]` remains in the brigade's array and `elements` never decrements—hanging the campaign thread at **100% CPU** forever (reproduced in Taiwan `save2` at h33).
- **Fix (always on):** If the child is still present in `element[]` after `KillUnit()`, forcibly remove/shift it out of the array so the loop strictly terminates.

### 1.7 `GetMovementCost()` Out-of-Bounds Read on Off-Grid Coordinates
- **Where:** `src/campaign/camplib/path.cpp` → `GetMovementCost()` (commit `a7aad1b1`).
- **Anchor:** `GetCover(x, y)` followed by `GetRoad(x, y)` without bounds check.
- **Root cause:** A unit saved at `(0,0)` with destination `(-1,-1)` (observed in stock `save1` unit 4414) passes off-grid coordinates to `GetMovementCost()`. `GetCover()` safely treats off-grid cells as `Water`, but `GetRoad()` did not bounds-check and read far out of bounds of `TheaterCells`.
- **Fix (always on):** Clamp/reject `x < 0 || x >= Map_Max_X || y < 0 || y >= Map_Max_Y` at the top of `GetMovementCost()`, returning water/impassable cost immediately.

### 1.8 `UnitClass::SetInactive()` / `InactivateUnit()` List Duplication & Save Buffer Overflow
- **Where:** `src/campaign/camplib/unit.cpp` → `SetInactive()`, `EncodeUnitData()`; `src/campaign/camplib/camplist.cpp` → `InactivateUnit()` (commit `a8142c2d`).
- **Anchors:** `InactiveList->Remove(this)` after clearing `U_INACTIVE`; `AllUnitList->Insert(this)` on reactivation.
- **Root cause (two bugs):**
  1. `InactiveList` is a `VuFilteredList` whose `RemoveTest` requires `Inactive()` to be true. Stock cleared the `U_INACTIVE` flag *before* calling `InactiveList->Remove(this)`, so removal silently failed—every arriving reinforcement stayed on `InactiveList` (~95 units by h30) and re-activated every hour, spamming news and duplicating list entries.
  2. Inactivating only sets a flag while list removal waits for the next `UpdateParentUnits`/`UpdateRealUnits` pass. Reactivating before that pass (e.g., helicopter airmobile PICKUP/AIRDROP) re-inserted the unit into `AllUnitList` up to **28×**, inflating GTM candidate counts and causing `EncodeUnitData()` size/write buffer mismatches.
- **Fix (always on):** Remove from `InactiveList` *before* clearing `U_INACTIVE`; make `InactivateUnit()` drain all duplicate copies (`while (Find && Remove)`) and check `!Find()` before inserting; deduplicate units with a `std::set<Unit>` in both passes of `EncodeUnitData()`.

### 1.9 Battalion Reinforcement Hour Zeroed on Save/Load
- **Where:** `src/campaign/camptask/battalio.cpp` → `BattalionClass` stream/file constructor (`NewBattalion` / load path).
- **Anchor:** `InitLocalData(NULL)` called after base `UnitClass` reads reinforcement/release level.
- **Root cause:** `InitLocalData(NULL)` zeroes the reinforcement/release level that the base class just deserialized from the `.cam` file, causing **every scheduled battalion reinforcement** (hours 6–96) to arrive simultaneously on the first reinforcement tick.
- **Fix (`g_nBattalionReinforceFix`, default `1`):** Preserve the deserialized reinforcement hour across `InitLocalData(NULL)`.

### 1.10 Four Silent Logic Bugs in `UnitLogicFixes`
- **Where:** `gtm.cpp`, `battalio.cpp`, `gndunit.cpp`, `unit.cpp` (commit `5c89ca83`, gated behind `g_bUnitLogicFixes`).
- **The four ground-affecting bugs:**
  1. **Engineers NEVER repair front-line bridges (`gtm.cpp` → `AssignUnits()`):**
     - *Anchor:* `// RV - Biker - Do not repair object near front only if it's a bridge` followed by `if (curo->obj->Type() != TYPE_BRIDGE && (IsFrontline() || IsSecondline() || IsThirdline() || dist < 15.0f)) continue;`.
     - *Bug:* `Type()` returns the VU entity class ID (`VU_LAST_ENTITY_TYPE + dIndex`), **never** `TYPE_BRIDGE` (`5`). Must be `curo->obj->GetType() != TYPE_BRIDGE`. As shipped, every damaged bridge within 15 km / 3 lines of the front was skipped forever!
  2. **Stale `haveWeaps` global in `BattalionClass::ChooseTactic()` (`battalio.cpp`):**
     - *Anchor:* `int BattalionClass::ChooseTactic(void)` using file-scope `haveWeaps`.
     - *Bug:* `haveWeaps` was not reset to `-1` on entry, leaking the previous battalion's weapon-availability state into the next battalion's tactic choice (including move/support/retreat tactics).
  3. **Unsafe `(Unit)e` cast on Objectives in `GroundUnitClass::DetectVs()` (`gndunit.cpp`):**
     - *Anchor:* `if (det & FRIENDLY_IN_RANGE && ((Unit)e)->GetTargetID() == Id()) *estr += ((Unit)e)->GetTotalVehicles();`.
     - *Bug:* `e` can be a friendly `Objective`, not a `Unit`. Missing `e->IsUnit()` reads garbage memory from `ObjectiveClass` as `GetTargetID()`/`GetTotalVehicles()`.
  4. **Dead vehicle slots still queried (`unit.cpp` → `GetWeaponRange()`, `CollectWeapons()`):**
     - *Bug:* Loop did not skip slots with `GetNumVehicles(i) <= 0`.

### 1.11 `GetRoE()` Out-of-Bounds Read & Null-Pointer Crashes
- **`GetRoE()` OOB read (`src/campaign/camplib/team.cpp`, `g_nRoEClamp`, default `1`, commit `594b68f5`):** An out-of-range diplomatic stance (seen for team 0 in stock Korea saves) indexed past `RoEData[]`, returning whatever memory byte followed it—making ground/air wars differ between builds! Clamp out-of-range stances to `NoRelations`.
- **`BattalionClass::MoveUnit()` null-objective crash (`battalio.cpp`, commit `b562fb5b`):** Dereferenced null objective when a player-ordered battalion's objective was removed/cleared.
- **`TeamClass::SelectAirActions()` null-front crash (`team.cpp`):** Dereferenced `NULL` when one side controlled every contested objective and no front remained.

---

## Tier 2 — Major Ground Movement & Tasking Fixes (High Impact on Frontline Behaviour)

### 2.1 Rear Armies Never Receive Front Orders (`ObjGroundPathMaxCost` Data Ceiling)
- **Where:** `src/campaign/camptask/gtm.cpp` → `ScoreUnit()`; `src/campaign/camplib/path.cpp` → `CostToArrive()`; data file `Falcon4.AII` → `[GTM] ObjGroundPathMaxCost`.
- **Anchor:** `ObjGroundPathMaxCost` (stock value `500`).
- **Root cause:** `CostToArrive()` caps its objective-path search at `ObjGroundPathMaxCost` and returns that cap on failure; `ScoreUnit()` rejects any unit with cost `>=` the cap. At `500`, anything >1–2 days' travel away cannot be assigned to a front objective—so second-echelon and allied armies (China, Russia) only ever get home reserve posts.
- **Measured impact:** Raising `ObjGroundPathMaxCost` from **500 → 2000** increased China's mean travel from **31 km → 113 km**.
- **Note:** Pure data tuning value; watch CPU cost (mitigated by Tier 4.1's A* table speedup).

### 2.2 Coastal / Water-Cell Objectives & Offshore Spawns Unreachable Forever
- **Where:** `src/campaign/camptask/battalio.cpp` → `PickFinalLocation()`, `MoveUnit()`; `src/campaign/camptask/gndunit.cpp` → `DetectVs()`, `BuildGroundWP()`; `src/campaign/camplib/unit.cpp` → `GetUnitGridPath()`.
- **Anchors:** `ENEMY_SAME_HEX` capture in `DetectVs()`; short-leg grid path (`< ~5.5 km`, not in column) omitting `PATH_ROADOK` in `GetUnitGridPath()`.
- **Root cause (four failure modes):**
  1. Ports, coastal power plants, and some river objectives sit on `Water` cells. `PickFinalLocation()` aimed battalions directly at that impassable cell, so grid pathfinding rejected the destination every tick forever (5 battalions permanently stuck beside Wonsan coastal plant `#615`).
  2. Following a brigade lead element passing over a port/bridge water cell failed the follower's grid path every tick (China's landing brigade stuck 1 km from Taichung port for 6+ h).
  3. On short final approaches (`< ~5.5 km`, not in column), `GetUnitGridPath()` dropped `PATH_ROADOK`, making road/bridge cells over water "impassable" (122 path failures in 6 h).
  4. Battalions placed on an impassable beach/water cell by scenario conversion (`g_bUnstickWater`) could never start *any* path (0 km in 10 days).
- **Fixes:**
  - `g_bWaterObjectiveFix` (default `true`): Nudge impassable destinations & intermediate waypoints to the nearest enterable cell (`NudgeToEnterable`); allow `PATH_ROADOK` on short final approaches when the target cell needs it; allow `DetectVs()` to capture water-cell objectives from an adjacent land cell.
  - `g_bUnstickWater` (default `true`): If a ground unit stands on an impassable cell, nudge it to the nearest enterable land cell.

### 2.3 Cross-Strait / Island-Hopping & Air-Only Retreat Link Deadlocks
- **Where:** `src/campaign/camplib/campterr.cpp` → land-piece flood fill; `src/campaign/camplib/path.cpp` → `CostToArrive()`; `src/campaign/camptask/battalio.cpp` → `MoveUnit()`; `src/campaign/camptask/gndunit.cpp` → `FindRetreatPath()`, `FindBestPosition()`.
- **Anchors:** `CostToArrive()` `o == t` shortcut returning 0; `FindRetreatPath()` iterating objective neighbors without checking ground cost `< 255`.
- **Root causes:**
  1. **Islands / peninsulas across water (`g_bLandPieces`):** In `CostToArrive()`, when a target across a strait happened to be a unit's nearest objective (`o == t`), stock priced it at `0`, handing battalions on islets/peninsulas objectives across water that failed grid pathfinding every tick forever.
  2. **Retreating across air-only objective links (`g_bRetreatGroundLinks`, default `true`):** `FindRetreatPath()` followed *every* objective link, including air/sea-only links with ground cost `255` (e.g., Taiwan cross-strait links or islet airstrips). **70% of all `"no waypoints"` failures** in Taiwan `save1`/`save2` were battalions ordered to retreat across water!
- **Fixes:**
  - `g_bLandPieces`: Flood-fill connected land components once per theater load; reject cross-piece objectives in `CostToArrive()` and `MoveUnit()`.
  - `g_bRetreatGroundLinks`: Skip neighbor links with `GetNeighborCost(n, NoMove) >= 255.0F` in `FindRetreatPath()` and verify `GroundReachable(u, o)` before accepting a retreat/reposition target.

### 2.4 Brigade-Column Deadlocks, Quiet Rear Brigades & Stranded Battalions
- **Where:** `src/campaign/camptask/battalio.cpp` → `MoveUnit()`; `src/campaign/camptask/brigade.cpp` → `BrigadeClass::MoveUnit()`.
- **Root causes & fixes:**
  1. **Broke-open brigade column deadlock (`battalio.cpp`):** A trailing battalion parks on the previous element's next waypoint and waits for it to arrive—forever—even when the previous element is tens of km behind with different orders (Taiwan `save2` 796th Armored: 116 km driven, **0 km net progress** over days 2–7 waiting for 57th Reserves). **Fix:** If the element ahead is > **8 km** away, there is no column left to wait for—proceed independently.
  2. **Rear brigades holding quiet sectors all war (`brigade.cpp`, `g_bBrigadeRedeploy = true`, `g_brigadeRedeployHours = 12.0F`):** A brigade given a defensive sector never left it even when fighting moved 40+ km away (98th Inf Bde sat at 137/140 vehicles for 6 days on a town taken at h6). **Fix:** If a brigade holds a friendly objective behind the front for ≥ 12 h, retask it to the nearest reachable enemy objective.
  3. **Zero-tactic / unassigned / un-lifted assault / deep-rear reserves (`battalio.cpp`):**
     - `g_bDefaultTactic` (default `true`): A battalion whose brigade never assigned a tactic (`tactic == 0`) kept its objective but never picked a destination (7–10 battalions at 0 km in Taiwan). Assign the tactic matching its order.
     - `g_bSelfTask` (default `true`): A battalion left with no objective at all (checked once/hour to avoid CPU overhead) picks the nearest capturable enemy objective (≤ 80 km) or defendable friendly objective (≤ 40 km).
     - `g_bGroundAssault` (default `true`): An un-cargoed/un-lifted `GORD_ASSAULT` or `GORD_AIRBORNE` battalion with no boats/helos coming marches as a ground capture instead of standing still for 10 days.
     - `g_bRearToFront` (default `true`): A healthy `GORD_RESERVE` battalion far behind the front marches to the nearest friendly front-line objective instead of sitting 150 km away all war.

### 2.5 Artillery & Short-Range Air Defence Never Follow the Front
- **Where:** `src/campaign/camptask/battalio.cpp` → `ChooseTactic()`, `MoveUnit()`; `src/campaign/camptask/gndunit.cpp` → `PositionToSupportUnit()`, `BuildGroundWP()`, `DetectOnMove()`; `src/campaign/camptask/gtm.cpp` → `BuildObjectiveLists()`, `IsValidObjective()`.
- **Anchors:**
  - `battalio.cpp`: `if (CheckSpecial(tid) == 1 && GetUnitParentID() == FalconNullId)` (`"Check if part of a brigade"`).
  - `gndunit.cpp`: `"Brigade elements only"`, `brigade = (Brigade)e->GetUnitParent();`, `d > range - 2`.
  - `gtm.cpp` **stock typo:** `if (add_now & (COLLECT_RESERVE | COLLECT_CAPTURE | ... | COLLECT_DEFEND | GORD_SUPPORT))` — `GORD_SUPPORT` is an order enum (`7`), **not** `COLLECT_SUPPORT`! Artillery-site scores kept a stale front distance.
  - `gtm.cpp`: `case GORD_AIRDEFENSE:` requiring `o->SamSite()` and scored without front distance.
- **Root causes:**
  1. `GTACTIC_SUPPORT_UNIT` and `PositionToSupportUnit()` only run for battalions inside a brigade. Theaters with independent battalions (e.g., FF6 Korea: 0 brigades vs. Falcon 4.0's 114) leave all ~130 artillery battalions parked on rear artillery-site objectives **70–88 km behind the front** by h72.
  2. Mobile short-range AAA/SAMs only ever occupy fixed `SamSite()` objectives and keep them forever (Blue's 76 AAA sat a median **182–256 km** from the front).
- **Fixes:**
  - `g_bArtFollowFront` (default `false`; `g_nArtFollowKm`): Brigade-less fire-support battalions sticky-follow the nearest friendly battalion fighting or capturing within 20 km of the front, standing at half weapon reach behind it (and fix the `GORD_SUPPORT` → `COLLECT_SUPPORT` typo in `gtm.cpp`).
    - *Two mandatory side fixes:* (a) In `BuildGroundWP()`, route a following gun to `TempDest` instead of its stale rear artillery-site objective; (b) in `MoveUnit()`, when a following gun cannot advance (firing, supply ≤ 30, nothing to follow), **hold in place** instead of falling into `PickFinalLocation()` (which otherwise sent guns bouncing 50–90 km back to their rear post 180–300 times per 6 h, driving 280–300 km/day!).
    - *Measured impact:* Blue guns with an enemy in reach at h96 rose **1.4 → 10.7**; engaged guns **~4 → ~22**.
  - `g_nAdFollowFront` (km of air reach, e.g., `10`, default `0`): Mobile short-range air-defence battalions reuse the follow-front machinery 5 km behind the front.
    - *Measured impact:* DPRK mobile AAA cut Blue strike/CAS sorties by **12–14%**, ground kills by **12%**, and delayed Blue victory by **23 h** (p < 0.001). *(Note: check unit data—in FF6 Korea, Blue's AAA is `NoMove` by data.)*
  - `g_bSupportNoCapture` (default `false`): Prevent artillery and air-defence battalions from flipping enemy objectives in `DetectOnMove()` (otherwise front-following guns/AAA account for 25–33% of all captures).

### 2.6 Capture Order Churn, Cross-Front Zig-Zagging & Single-Battalion Attacks
- **Where:** `src/campaign/camptask/gtm.cpp` → `BuildObjectiveLists()`, `AddToLists()`, `Task()`, `ScoreUnit()`; `src/campaign/camptask/battalio.cpp` → `MoveUnit()`.
- **Anchors:** `"Only take one objective per available unit"`, `"Units with valid orders are not reassigned"`.
- **Root causes:**
  1. **Re-planned every cycle (`g_bGtmKeepCapture`, `g_bKeepCaptureOrder`):** Stock cancelled capture orders whenever posture flickered or front-line hop flags shifted (Korea seed 101: 82 of 235 capture orders cancelled while target was still valid; Taiwan save1: 4,242 capture orders issued for 49 objectives taken, 3,985 lasting < 1 h).
  2. **1 battalion per objective (`g_nGtmCaptureUnits`, stock `1`, FF6 `3`):** Each objective got only one node in `objList[GORD_CAPTURE]`, limiting assaults to a single battalion per cycle.
  3. **Cross-front 100+ km assignments (`g_bGtmCaptureBestScore`, `g_bGtmCaptureNearest`, `g_nGtmCaptureMaxKm`):** Filling high-priority targets greedily pulled armor from the east coast 160 km west even when an enemy town sat 4 km away. Re-pointing far orders to the best-scoring valid target within 60 km cut median capture trips **45 → 31 km** and >100 km trips **15.4% → 2.1%**.
  4. **Post-capture zig-zag (`g_nCaptureNextKm`, default `0`):** When an attacker's target fell, re-entering the global pool sent it >30 km away 75–85% of the time (mean 49–102 km; one unit drove 255 km in 35 h to move 4 km closer). Picking the best valid target within `CaptureNextKm` of current position cut next-target distance to **20–38 km** and significantly increased decisive no-air outcomes (19/24 vs. 12/24 seeds).
  5. **Stall escape hatch (`g_nGtmKeepCaptureStall`, default `6` h):** Prevents `g_bGtmKeepCapture` from pinning a unit permanently to an unpathable target—if it hasn't moved 1 km in `N` hours, release it back to GTM.

### 2.7 Holders Never Released on the Offensive
- **Where:** `src/campaign/camptask/gtm.cpp` → `AddToLists()`.
- **Anchor:** `"Units with valid orders are not reassigned"` → `if (u->GetUnitOrders() != GRO_RESERVE)` *(also note: stock compares an order enum to a role enum `GRO_RESERVE`; works only because both equal `0`)*.
- **Root cause:** Any battalion on `GORD_SECURE` or `GORD_DEFEND` kept its order forever while the objective stayed front/second-line (~23 of ~80 Blue manoeuvre battalions sat idle; one full-strength armor battalion guarded a town 17 km behind the fighting for **109 hours** during an offensive).
- **Fixes (off by default, active only during `GACTION_OFFENSIVE`):**
  - `g_nHoldReleaseKm` (e.g., `10` km): Release healthy (`>= 50%` supply, unbroken) holders that have no enemy battalion within `N` km back to the capture pool; holders actually facing an enemy stay put (cut max hold from 109 h → 12 h).
  - `g_bAttackersAttack`: Alternative role-based rule—never keep/assign `GRO_ATTACK` (armor/mech) on `SECURE`/`DEFEND` while on the offensive. (`HoldReleaseKm` is cleaner because it preserves real garrisons.)

### 2.8 Refused Move Steps Charged as Supply (and Artillery Firing Paid 0 Supply)
- **Where:** `src/campaign/camplib/unit.cpp` → `ChangeUnitLocation()`, `CollectWeapons()`.
- **Anchors:** `"Be optimistic- actually move the unit"`, `SetUnitMoved(GetUnitMoved() + 1)` before `if (DetectOnMove() < 0) nomove = 1;`; `sup = GetUnitSupply() - ((GetUnitSupply() * shot) / total);`.
- **Root cause:**
  1. `ChangeUnitLocation()` incremented the movement-supply counter *before* `DetectOnMove()` could refuse the step, and never rolled it back on refusal. DPRK manoeuvre battalions had **85–92% of their step attempts refused** and paid 2% supply every 21 refused ticks while standing still!
  2. In `CollectWeapons()`, integer division `(supply * shot) / total` rounded gun-battalion salvos (~12 rounds / ~2,600 listed total) to `0`, so artillery paid **0.0 supply/day** for firing.
- **Fix (`g_bSupplyChargeFix`, default `false`):** Decrement `UnitMoved` when a step is refused; accumulate fractional firing cost per battalion and deduct whole points as they cross 1.

---

## Tier 3 — Contact, Combat-Stopping & Territory Control Mechanics

### 3.1 Moving Columns Pass Enemies Without Stopping (`ZoneOfControl`)
- **Where:** `src/campaign/camptask/gndunit.cpp` → `DetectOnMove()`, `ChooseTarget()`, `DetectVs()`; `src/campaign/camplib/unit.cpp` → `ChangeUnitLocation()`.
- **Anchors:** `if (det & ENEMY_SAME_HEX)` setting `*nomove = 1`; `FireOntheMove` (`!Moving() || g_bFireOntheMove`).
- **Root cause:** A moving battalion only stops if an enemy occupies the **exact same 1 km cell**. Columns routinely pass enemy battalions 2 km away, trade one passing salvo, and keep driving—causing armies starting in contact on the DMZ to open a 10–50 km gap within 6 hours.
- **Fix (`g_nZoc = 2`, default `0`):** A moving battalion that can shoot a non-exempt enemy battalion stops (`*nomove = 1`) and targets that enemy. Exempt movers: fire-support, air-defence, broken, retreating. Exempt blockers: fire-support, air-defence, broken (so long-range artillery doesn't pin the front).
- **Design lesson (`zoc=1` vs. `zoc=2`):** Do **not** stop if *either* side can shoot (`zoc=1`)—units froze 5.5 km from longer-ranged enemies without being able to return fire. Stopping only when the mover itself can shoot and forcing that blocker as its target (`zoc=2`) halved Kaesong's back-and-forth flips (**36 → 19**, p = 0.006).

### 3.2 Target Choice Prefers Distant Enemies & 2001 Self-Detection Gate Drops 67–93% of Ground Shots
- **Where:** `src/campaign/camptask/gndunit.cpp` → `ChooseTarget()`; `src/campaign/campupd/update.cpp` → `DoCombat()`.
- **Anchors:**
  - `gndunit.cpp`: `if (!e->IsFlight() && react >= best_reaction && d < react_distance)`, `search_dist = max(GetDetectionRange(Air), MAX_GROUND_SEARCH)`.
  - `update.cpp`: `"2001-06-13 ADDED BY S.G. BEFORE WE CAN REALLY COMBAT, WE MUST SEE BE ABLE TO DETECT THE TARGET OURSELF"` → `CanDetect(def)`.
- **Root cause:**
  1. `ChooseTarget()` ranks by reaction score *before* range, over a 30–55 km radius. Manoeuvre battalions spend 14–18 h/day "engaged" with an out-of-range enemy 30–55 km away; enemy pairs within **2 km** only target each other **~10%** of the time.
  2. The 2001 S.G. stand-off-jammer patch in `DoCombat()` requires every battalion to self-detect (`CanDetect`) its target before firing, dropping **67–93% of all ground shots** (70–95% of them artillery firing on team-spotted targets) and clearing the shooter's target on failure.
- **Fixes (both off by default):**
  - `g_nTargetInRange` (`1`): An enemy within weapon range always beats a higher-scoring enemy out of range.
  - `g_bTeamSpotFire`: Fire-support battalions may fire on ground units already `GetSpotted(team)` by friendly observers (direct-fire units and anti-air shots keep the self-detection gate).

### 3.3 Drive-By Objective Captures & Off-Hex Garrisons
- **Where:** `src/campaign/camptask/gndunit.cpp` → `DetectOnMove()`; `src/campaign/camptask/battalio.cpp` → `PickFinalLocation()`; `src/campaign/camplib/objectiv.cpp` → `CaptureObjective()`.
- **Anchors:** `CaptureObjective(o, GetOwner(), this)` in `DetectOnMove()`; `FindBestCover` in `PickFinalLocation()`.
- **Root cause:** Any unit stepping onto an enemy objective's cell flips it—even while passing through to somewhere else (**63–84%** of all captures!) and even when a friendly defender stands 1 km away (because `PickFinalLocation()` places `GORD_DEFEND` units in nearby cover, *not* on the objective's own cell). Moreover, when an objective falls, its defenders never re-evaluate counterattacking it until their orders change.
- **Experimental fixes (all off by default):**
  - `g_bDefendOccupy`: `GORD_DEFEND` battalions garrison the objective's exact cell.
  - `g_bGarrisonBlocks`: An objective cannot flip while a non-broken battalion of its owner occupies the cell (halves ownership flips, makes fronts stickier; watch out for AAA/artillery sitting on towns).
  - `g_fCounterLossKm`: Defenders within `N` km of a just-lost objective immediately counterattack to retake it.

### 3.4 Damaged Roads/Bridges & Enemy Town Detour Multiplier
- **Where:** `src/campaign/camplib/path.cpp` → `GetObjectiveMovementCost()`.
- **Anchors:** `mult = 4.0F` for enemy towns/enemy-parent objectives; `status == 0` bridge special-case only.
- **Root cause & fixes:**
  1. **Damaged nodes cost the same as intact ones (`g_nPathDamageCost`, default `0`):** Link costs are baked at campaign creation and never updated for battle damage, so a 10% bridge or cratered road junction routed traffic identically to a 100% intact one until hitting 0%. Scaling entry cost by `1 + worst * dmg * (g_nPathDamageCost / 100)` (up to 4× for bridges, 2× for road/junction/rail, capped at `254` so damaged ≠ closed) makes columns naturally route around bombed choke points.
  2. **4× enemy-town surcharge (`g_fEnemyTownPathCost`, default stock `4.0f`):** At 4×, routes through friendly territory up to 4× longer beat direct advances through enemy towns (3% of capture orders detoured 30%+ farther, up to 2.5×, e.g. 110 km vs. 50 km). Exposed as a tunable float.

---

## Tier 4 — Performance & Theater-Data Hardening (Free Wins)

### 4.1 ~40% Campaign CPU Speedup: A* `tried` Hash Table & Lazy Engineer Scan
- **Where:** `src/campaign/camplib/asearch.cpp` → `AS_get_new_node()`, `ASSearch()`, `AS_attach_queues()`; `src/campaign/camplib/path.cpp` → `GetMovementCost()` (commit `0159661f`).
- **Root cause:**
  1. `GetMovementCost()` walked the **entire unit list** looking for nearby engineer battalions on *every* intact bridge/port cell during *every* path search—even though the engineer result is only ever consulted when bridge `status < 30%`. That wasted **~30% of total campaign CPU**.
  2. `AS_DataClass::AS_get_new_node()` linearly walked the entire `tried` linked list for every neighbor expansion (**~10% of campaign CPU**).
- **Fixes (always on, zero behaviour change):**
  - Move the engineer scan inside the `status < 30%` branch in `GetMovementCost()`.
  - Replace the linear `tried` walk with a static generation-stamped open-addressing hash table (`AS_TRIED_SLOTS = 32768`, static storage so heap addresses/pointer ordering stay deterministic; `g_bAsCheck` verified **0 mismatches**). Also size the node pool consistently with `AS_POOL_SIZE`.

### 4.2 Synthetic Objective Link Repair for Sparse / Converted Theaters
- **Where:** `src/campaign/campupd/cmpclass.cpp` → `BuildMissingObjectiveLinks()` called in `LoadCampaign()`.
- **Root cause:** Fan-made/converted theaters (e.g., Taiwan: 1.08 links/obj, 58% isolated vs. Korea's 2.31 links/obj, 3% isolated) leave most objectives disconnected from the ground network, paralyzing GTM.
- **Fix (`g_bSynthObjectiveLinks`, default `true`, auto-guarded):** Runs **only** if theater average links/objective `< 1.5` (leaves healthy theaters like Korea completely untouched). Adds symmetric links up to 2 neighbors within 20 km whenever `GroundBetween()` confirms traversable terrain along the segment.

### 4.3 Neutral Teams Wandering Inland & Starving Before Entering the War
- **Where:** `src/campaign/camptask/battalio.cpp` → `MoveUnit()`.
- **Root cause:** Neutral teams staged on a border (e.g., China on the Yalu before its join trigger) had no front to measure from, so their GTM sent 79 of 86 staged battalions 100+ km inland as `RESERVE` while burning supply from 100% → 26% by h60—meaning they entered the war starved and out of position.
- **Fixes (off by default):**
  - `g_bNeutralHold`: Battalions of a team at war with nobody hold their starting positions.
  - `g_bNeutralNoUse`: Battalions of a team at war with nobody consume no supply.

---

## Tier 5 — "Season to Taste" Levers & Optional New Systems

### 5.1 Offensive Turn-Taking, Initiative & Allied Counteroffensives
- **Where:** `src/campaign/camplib/team.cpp` → `SelectGroundAction()`, `NewInitiativePointSetting()`; `src/campaign/camptask/gtm.cpp` → `Task()`.
- **Why it affects ground movement:** In stock Falcon 4, a defensive team stays `GACTION_DEFENSIVE` for as long as *any* enemy is on `GACTION_OFFENSIVE`, and initiative is a single zero-sum 100-point pool. Once one side loses the air war, its ground armies—including folded-in allies like China/Russia—never receive `GORD_CAPTURE` orders (69/86 Chinese battalions sat in `RESERVE` and died piecemeal).
- **Tunable levers (all off/stock by default):**
  - `g_nCounterAttackInitiative` / `g_strTeamOffenseBars`: Allow a defensive team to launch a full counteroffensive once its initiative reaches threshold.
  - `g_nTurnMode` bitmask: `1` (`SPENT` — an enemy offensive out of action points no longer locks the defender), `4` (`SHARED` — simultaneous offensives allowed), `8` (`READY` — allied counterattack counts only supplied, unbroken manoeuvre battalions).
  - `g_bAlliedCounterattack` (`AlliedCounterMin=8`, `AlliedCounterKm=80`, `AlliedCounterTeams="6"`): Trigger a team counteroffensive once folded-in allied battalions reach the front (holding enemy launches back for one action timeout so the counteroffensive isn't cancelled after 1 hour).
  - `g_bAlliedCapture`: Lighter alternative—only folded-in allied battalions receive `GORD_CAPTURE` while the host team stays defensive.
  - `g_bChinaOwn`: Allow an independent allied team to stage/defend/hold on its ally's objectives.
  - `g_bInitTrueLosses`, `g_bInitSupply`, `g_bInitIndependent`, `g_nCaptureInitiative`, `#FORCE_DEFENSIVE <team> <hours>`, and `g_nSxPostureHi/Lo` (consolidate if >`P%` of front battalions within 30 km are `< 50%` supply).

### 5.2 Ground Supply & Optional Fuel Tank / Physical Convoy Coupling
- **Where:** `src/campaign/campupd/supply.cpp`, `src/campaign/camptask/battalio.cpp`, `src/campaign/camplib/find.cpp`, `src/campaign/camplib/unit.cpp`.
- **Crucial stock-code bugs (directly gate whether units can attack, since GTM blocks `GORD_CAPTURE` below 50% supply):**
  - `g_bSupplyNeedFix` (default `true`): Reinforcement squadrons with off-table weapon indices returned ~`-1,600` supply need, driving the team's summed need negative and **stopping all battalion resupply** ~12 hours into the war!
  - `g_bSupplySplitShares` (default `true`): Squadrons' unused store gaps (~10× battalion need) diluted battalion resupply to ~4%/trip; splitting ground vs. air shares dropped ROK `< 50%` supply battalions from **34 → 0**.
  - `g_bSupplyExactLoss` (default `true`): Road losses truncated per node wiped out small shipments; compute once per trip.
  - `g_bSupplyLogicFixes` (default `false`): Fixes replacement-pool deletion bug, `FindNearestSupplySource()` friendly-team check, and removes the stock `supply += fuel / 2` top-up (`BattalionClass::SupplyUnit`) so ground units don't convert aviation fuel into ammo/supply.
  - `g_bReplSplitFix` (default `true`): Fixes `min(1, RelSquadBonus * airShare)` starving ground replacements to ~3 vehicles in 5 days whenever air losses reach 25% of shortfall.
- **Optional "season to taste" logistics-movement mechanics (all off by default):**
  - **Wheeled supply routing (`sxwheeled`):** Route ground supply as wheeled trucks rather than `Foot` (so blown bridges actually block road supply!).
  - **Physical ground fuel tank (`g_nFuelTank`, `g_nMoveFuel`, `g_nFuelSlowAt`, `g_nFuelMinSpeed`, `g_nFuelFight`):** Gives wheeled/tracked battalions a real fuel tank burned every 21 grid steps and refilled from the fuel pool; either hard-stops at 0% or linearly slows speed down to `MinSpeed%` and reduces combat strength.
  - **Supply-aware fallback (`g_bSupplyFallback`):** Starved battalions pull back to the nearest supply source behind the third line to refit.
  - **Physical Supply-battalion truck convoys (`g_nSxConvoys`):** Long deliveries spawn real Supply-battalion columns on the map (protected from AI re-tasking unless broken, detoured to nearest friendly objective if destination falls, quietly removed on arrival without `"unit destroyed"` news, excluded from ground-strength tallies).
  - **Separated Economy (`g_bSeparatedEconomy`):** Factories/Ports produce; Depots gate ground supply delivery; Army Bases gate ground replacements.

### 5.3 Sticky Player Ground Orders on the 2D Map (`g_bPlayerGroundHold`)
- **Where:** `src/campaign/camptask/battalio.cpp` → `SetUnitOrders()`, `MoveUnit()`; `src/campaign/camptask/gtm.cpp` → `AssignUnit()`.
- **Why:** In stock Falcon 4, dragging a battalion on the campaign map lasts a median of **3 hours** (a quarter under **1 hour**) before GTM overwrites it.
- **Implementation & pitfall (`g_bPlayerGroundHold`, default `false`, WIP):** Sets `U_PLAYER_HELD` when UI issues orders, blocking GTM/brigade/validity retasking until arrival or breaking. **Important trap:** Blocking `SetUnitOrders()` alone is not enough—`GTM::AssignUnit()` directly overwrote the unit's objective and set `U_ORDERED`, discarding the player's route anyway, so `AssignUnit()` must also guard `PlayerHeld()`.

---

## Recommended Porting & Verification Playbook for BMS

1. **Instrument before changing code.** Every Tier 1–3 bug above was discovered via counters, not code inspection alone. Log per team per hour:
   - Grid-path failures & objective-path failures (`MoveUnit`, `BuildGroundWP`)
   - Units rejected for path cost (`ScoreUnit`)
   - Valid capture targets per GTM cycle (`BuildObjectiveLists`)
   - Order changes per battalion per day by caller (`SetUnitOrders`)
   - Refused step counts vs. accepted steps (`ChangeUnitLocation`)
   - Gun distance to front & dropped shots (`DoCombat`, `RequestSupport`)
2. **Recommended landing order:**
   1. `SimToGrid` floor fix (`1.1`) — nothing else matters if units cannot step south/west.
   2. Crashes & memory/list corruption (`1.6`, `1.7`, `1.8`, `1.9`, `1.10`, `1.11`).
   3. Partial paths, stale `last_obj`, water objectives, cross-strait/retreat links (`1.2`, `2.1`, `2.2`, `2.3`).
   4. Capture front, reserve ping-pong, no-pullback, brigade deadlocks, artillery/AD follow (`1.3`, `1.4`, `1.5`, `2.4`, `2.5`, `2.6`, `2.7`, `2.8`).
   5. Combat/contact mechanics (`3.1`–`3.4`) and CPU speedups (`4.1`).
   6. Strategic and logistics levers (`Tier 5`) as desired.
3. **Statistical testing traps we hit:**
   - **Use ≥ 24 seeds, means, and permutation p-values—never medians or ≤ 12 seeds** (hours-to-win is bimodal; two changes that looked like `-33 h` and `-19 h` at 12 seeds vanished to `-4 h` and `±0` at 24 seeds).
   - **Beware `g_nNoPlayerPlay`** (`team.cpp`) in headless tests: default 2 h drains player-team initiative and reinforcements continuously.
   - **Expect fixed armies to move much faster:** Fixing Tier 1–2 bugs shortened wars dramatically because fronts stopped freezing. Re-balance campaign pacing with strategic/production/reinforcement levers rather than keeping movement bugs.
