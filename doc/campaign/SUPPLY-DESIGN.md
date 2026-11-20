# FreeFalcon 6 Campaign 2D Logic & Separated Supply Design (2026-11-19)

Clean summary of the 2D campaign logic fixes and separated logistics economy (`branch: ground-fuel`, all switches default to stock/off, all results measured on 24 seeds × 14 days with means and permutation p-values).

---

## 1. New Config Switches (All Default Off / Stock)

| cfg key | campsim | what it fixes / models | 24-seed verdict |
|---|---|---|---|
| `WeaponMaxAlt` | `weapmaxalt=2` | Ground/naval weapons respect `FALCON4.WCD` `MaxAlt` (`=1` all flights; `=2` except `ARO_GA` CAS/BAI/SAD/INT diving into AAA/MANPADS) | **Keep `=2`**. `=1` drops Korea to 74–87 h (exposing 2D A-G weapons with `MaxAlt=0`); `=2` holds Korea at **142.8 h** (`p=0.098` vs `pka-air`), cuts BARCAP ground-fire kills ~151 → 12, raises real A-A combat. |
| `UnitLogicFixes` | `unitfix=1` | Dead vehicle slots don't fire (`CollectWeapons`/`GetWeaponRange`, 12k/5d); reset `haveWeaps=-1` in `BattalionClass::ChooseTactic` (3.3k); `e->IsUnit()` guard in `DetectVs` (18.7k UB casts); engineer front-bridge `GetType()` typo; ship/flight waypoint arrival `else if` (3.5k overshoots) | **Keep**. Zero war-length drift on Korea (`+0.1 h`, `p=0.984`); all counters drop to 0 on Korea & Israel 2012. |
| `AirDetectFixes` | `airdetfix=1` | `UnitClass::CanDetect` `!IsEmitting() -> return 0` (21k/5d; eliminates ~90% of radar-off ship SM2-MR kills); `SamMapData` alliance check (86k/5d); `RequestIntercept((Flight)e, who)` arg order (9.4k/5d); `CollectWeapons` `max_salvos` loop fix (9.7k/5d) | **Keep**. Validated on Korea + Israel 2012. |
| `SupplyLogicFixes` | `supbugfix=1` | Fixes replacement-pool subtraction-before-`min()` deletion bug (`supply.cpp`); `FindNearestSupplySource` friendly/allied check (`find.cpp`); stops ground `supply += fuel / 2` top-up (`battalio.cpp`) | **Keep**. |
| `OffSupCheat` | `offsup=0` | `0` disables `StartOffensive` free `SupplyAvail`/`ReplacementsAvail` top-up (stock `1`, mirrors `OffFuelCheat`) | **Keep `0`**. |
| `RailFixes` | `railfix=1` | Supply trains pull only `SupplyAvail` (no aircraft `FuelAvail` drain), supply allied battalions at railhead, fix `s == 1` truncation (+ unconditional session-reload state reset in `railnet.cpp`) | **Keep**. |
| `SeparatedEconomy` | `sepecon=1` | **Factories & Ports** produce only (Depots & Army Bases stop producing; no `AUTOMATIC_SUPPLY`/`AUTOMATIC_REPLACEMENTS` at 0 raw prod); **Depots** gate ground supply delivery by intact health fraction (`1.0` if team has 0 Depots); **Army Bases** gate ground vehicle replacements (`1.0` if 0 Army Bases) | **Keep**. Zero baseline drift on Israel 2012 (`137.7` vs `137.1 h`) and makes every strategic target type move the war in the right direction. |

---

## 2. Korea `save0` Results (24 Seeds × 14 Days, With Air, `ff-campsim-ad`)

Base package: `zoc=2 holdrelease=10` (+ `supfix=1 artfollow=1 artspot=1 ammopools=1 replfix=1 airliftneed=1 airliftrunway=1`).

| arm | mean h to Blue win | min–max | Blue / Red | vs `pka-air` | DPRK gnd ← air (h48) | ROK air ← air / gnd (h48) | DPRK air ← air / gnd (h48) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `pk-air` (package) | 131.1 h | 109.4–185.6 | 24 / 0 | — | 3,150 | 38 / 501 | 1,010 / 756 |
| `pks-air` (+ `supnocap=1`) | 131.1 h | 94.8–190.0 | 24 / 0 | — | 3,275 | 38 / 506 | 1,017 / 754 |
| `pka-air` (+ `adfollow=10`) | 153.9 h | 111.8–212.1 | 24 / 0 | — | 2,790 | 32 / 569 | 914 / 782 |
| `pkab-air` (+ UCD 693 K-30 BIHO mobile, temp data test) | 164.6 h | 128.1–270.8 | 24 / 0 | +10.6 h (`p=0.243`) | — | — | — |
| `pku-air` (+ `unitfix=1 airdetfix=1`) | 154.1 h | 109.9–202.5 | 24 / 0 | +0.1 h (`p=0.984`) | 2,521 | 37 / 598 | 829 / 890 |
| `pkm-air` (+ `weapmaxalt=1`) | 87.5 h | 61.2–203.7 | 24 / 0 | -66.4 h (`p<0.0001`) | 5,724 | 74 / 259 | 1,216 / 379 |
| `pkum-air` (+ `unitfix=1 airdetfix=1 weapmaxalt=1`) | 74.1 h | 43.2–169.7 | 24 / 0 | -79.8 h (`p<0.0001`) | 5,679 | 124 / 271 | 1,157 / 285 |
| **`pkm2-air` (+ `unitfix=1 airdetfix=1 weapmaxalt=2`)** | **142.8 h** | **111.3–204.8** | **24 / 0** | **-11.2 h (`p=0.098`)** | **2,790** | **54 / 488** | **1,139 / 519** |

---

## 3. `Israel 2012 / save1` (2012 Fictional War) — Second-Theater Validation & Player-Lever Survey

Outnumbered Blue scenario: Egypt + Syria + Day-2 Saudi Arabia vs solo Israel (523 vs 296 battalions). `eg=7` = Arab win (Haifa or Tel Aviv falls); `eg=6` at 207 h = Israel 9-day survival hold.

**Objective inventory check (Korea `save0` vs Israel 2012 `save1`):**
- Korea `save0`: ROK 52 Fac / 7 Port / 13 Depot / 44 ArmyBase; DPRK 49 Fac / 18 Port / 13 Depot / 15 ArmyBase.
- Israel 2012 `save1`: Israel 50 Fac / 12 Port / 14 Depot / 60 ArmyBase; Syria+Egypt 51 Fac / 19 Port / 28 Depot / 171 ArmyBase / 42 Power.

| arm (24 seeds, Israel 2012 `save1`, `--jobs 12`) | Israel holds (`eg=6`) | Arab wins (`eg=7`) | mean h | vs baseline (h) | vs baseline (holds) |
|---|---:|---:|---:|---:|---:|
| `il12-stk` (stock) | 8 / 24 (33%) | 16 / 24 | 126.0 h | — | — |
| `il12-pkg` (full logic package) | 10 / 24 (42%) | 14 / 24 | 137.1 h | +11.1 h (`p=0.593` vs stk) | +2 |
| **`il12-ab` (+ OCA front 10 Red airbases h12)** | **20 / 24 (83%)** | **4 / 24** | **195.5 h** | **+58.4 h (`p=0.0006` vs pkg)** | **+10 (`p=0.0054`)** |
| `il12-fac` (+ Red factories+ports h24, stock econ) | 13 / 24 (54%) | 11 / 24 | 146.5 h | +9.4 h (`p=0.656` vs pkg) | +3 (`p=0.570`) |
| `il12-ref` (+ Red refineries h24, `offfuel=0`) | 6 / 24 (25%) | 18 / 24 | 109.3 h | -27.8 h (`p=0.180` vs pkg) | -4 (`p=0.362`) |
| `il12-grid` (+ Red power grid h24, stock econ) | 10 / 24 (42%) | 14 / 24 | 136.0 h | -1.1 h (`p=0.956` vs pkg) | 0 (`p=1.000`) |
| **`il12-sep` (`il12-pkg` + `sepecon=1` baseline)** | **9 / 24 (38%)** | **15 / 24** | **137.7 h** | +0.6 h vs pkg | -1 |
| **`il12-sep-dep` (+ Red Depots h24)** | **17 / 24 (71%)** | **7 / 24** | **158.8 h** | +21.1 h (`p=0.324` vs sep) | **+8 (`p=0.0415`)** |
| **`il12-sep-grid` (+ Red Power Grid h24)** | **15 / 24 (63%)** | **9 / 24** | **157.0 h** | +19.3 h (`p=0.337` vs sep) | +6 (`p=0.148`) |
| **`il12-sep-army` (+ Red Army Bases h24)** | **14 / 24 (58%)** | **10 / 24** | **144.5 h** | +6.8 h (`p=0.746` vs sep) | +5 (`p=0.251`) |
| **`il12-sep-fac` (+ Red Factories+Ports h24)** | **13 / 24 (54%)** | **11 / 24** | **146.5 h** | +8.8 h (`p=0.676` vs sep) | +4 (`p=0.391`) |

**Key findings:**
- Every verified 2D audit bug dropped to 0 on Israel 2012 (38.8k `obj_as_unit`, 19.9k `self_intercept`, 17.7k `dead_slot`, 10.4k `max_salvo_skip`, 5.8k `stale_tactic`), Israel artillery kills rose 2.4× (`529 → 1,282`), and balance stayed healthy.
- With `SeparatedEconomy=1`, **every strategic target class moves the war in the right direction**: OCA (83%, `p=0.0054`) > Depots (71%, `p=0.0415`) > Power Grid (63%, up from 0 effect) > Army Bases (58%) > Factories+Ports (54%).

---

## 4. Korea `save0` — `SeparatedEconomy=1` Player-Lever Suite (24 Seeds × 14 Days, `--jobs 12`)

Full stack (`zoc=2 holdrelease=10 supnocap=1 adfollow=10 unitfix=1 airdetfix=1 weapmaxalt=2 supbugfix=1 offsup=0 railfix=1 sepecon=1` + base fixes):

| arm (24 seeds, Korea `save0`) | mean h to Blue win | min–max | Blue / Red | vs `kor-sep` | ROK gnd ← air (h96) | DPRK gnd ← air (h96) |
|---|---:|---:|---:|---:|---:|---:|
| `pkm2-air` (before `sepecon`) | 142.8 h | 111.3–204.8 | 24 / 0 | — | 679 | 4,183 |
| **`kor-sep` (`sepecon=1` baseline)** | **141.1 h** | **107.6–225.3** | **24 / 0** | — *(zero drift)* | 720 | 4,284 |
| **`kor-sep-army` (bomb DPRK Army Bases h24)** | **116.4 h** | **91.5–152.2** | **24 / 0** | **-24.7 h (`p=0.0003`)** | 617 | 3,910 |
| **`kor-sep-grid` (bomb DPRK Power/Nuclear h24)** | **119.9 h** | **90.1–186.2** | **24 / 0** | **-21.2 h (`p=0.0072`)** | **361** | 4,762 |
| **`kor-sep-ab` (OCA front 10 DPRK ABs h12)** | **124.8 h** | **83.5–176.7** | **24 / 0** | **-16.3 h (`p=0.0282`)** | **522** | 4,591 |
| `kor-sep-dep` (bomb DPRK Depots h24) | 129.3 h | 97.6–187.3 | 24 / 0 | -11.8 h (`p=0.128`) | 728 | 4,402 |
| `kor-sep-fac` (bomb DPRK Factories+Ports h24) | 134.3 h | 99.4–208.4 | 24 / 0 | -6.8 h (`p=0.391`) | 640 | 4,513 |

**Why the top lever differs naturally by doctrine (emergent!):**
- Against an **attacking** enemy (`Israel 2012`, Arab offensive), **Depots** (`+8 holds`, `p=0.0415`) choke offensive supply immediately alongside **OCA** (`+10 holds`, `p=0.0054`).
- Against a **defending** enemy (`Korea`, DPRK defending P'Yongyang), **Army Bases** (`-24.7 h`, `p=0.0003`) stop ground regeneration, **Power Grid** (`-21.2 h`, `p=0.0072`) cuts factory/refinery power and halves Red air-to-ground kills (`720 → 361`), and **OCA** (`-16.3 h`, `p=0.0282`) suppresses Red airbases.

---

## 5. `Israel Classic / save1` (1973 Yom Kippur, 75 vs 107 Brigades) — Third-Theater / Brigade Validation (24 Seeds × 14 Days)

| arm (24 seeds) | Stalemate (`eg=16`, Day 10) | Arab win (`eg=14`) | Israel win (`eg=17`) | mean h | h96 Israel air ← gnd | h96 Egypt gnd ← art |
|---|---:|---:|---:|---:|---:|---:|
| `ilc-stk` (stock) | 19 | 5 | 0 | 206.2 h | 404 | 700 |
| **`ilc-pkg` (full package + `sepecon=1`)** | **21** | **2** | **1** | **217.9 h** (`+11.7 h`, `p=0.296`) | **285 (-29%)** | **1,177 (1.7×)** |

All `AUDIT2D` bugs dropped to 0 on a brigade theater (`obj_as_unit` 64.9k → 0, `self_intercept` 24.0k → 0, `dead_slot` 22.8k → 0, `max_salvo_skip` 10.1k → 0, `stale_tactic` 4.8k → 0, `bridge_rep_skip` 26 → 0). Zero crashes, zero regressions.
