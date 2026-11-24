#include <stdio.h>
#include <conio.h>
#include <stddef.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <math.h>
#include <float.h>
#include <vector>
#include <map>
#include <queue>
#include <mutex>
#include <algorithm>
#include "cmpglobl.h"
#include "listadt.h"
#include "campcell.h"
#include "campterr.h"
#include "asearch.h"
#include "path.h"
#include "find.h"
#include "vutypes.h"
#include "campaign.h"
#include "atm.h"
#include "squadron.h"
#include "f4vu.h"
#include "camplist.h"
#include "campwp.h"
#include "update.h"
#include "loadout.h"
#include "navunit.h"
#include "tactics.h"
#include "tacan.h"
#include "classtbl.h"
#include "graphics/include/tmap.h"
#include "ptdata.h"
#include "camp2sim.h"
#include "aircrft.h"
#include "radar.h"
#include "debuggr.h"

//sfr: added check
#include "invalidbufferexception.h"

// ============================================
// Prototypes
// ============================================

WayPoint ResetCurrentWP(TaskForce tf);
WayPoint DoWPAction(TaskForce tf, WayPoint w);

// ============================================
// Defines and other nifty stuff
// ============================================

// ============================================
// Externals
// ============================================

extern unsigned char SHOWSTATS;

extern CampaignHeading WithdrawUnit(Unit u);

//extern VU_ID_NUMBER vuAssignmentId;
//extern VU_ID_NUMBER vuLowWrapNumber;
//extern VU_ID_NUMBER vuHighWrapNumber;
extern VU_ID_NUMBER lastNonVolatileId;
extern VU_ID_NUMBER lastLowVolitileId;
extern VU_ID_NUMBER lastVolatileId;

extern FILE *save_log, *load_log;

extern int start_save_stream, start_load_stream;

#ifdef DEBUG
extern int gCheckConstructFunction;
#endif

// =================================
// Smart heap pool stuff
// =================================

#ifdef USE_SH_POOLS
MEM_POOL TaskForceClass::pool;
#endif

// ============================================
// TaskForce Class Functions
// ============================================

// KCK: ALL TASK FORCE CONSTRUCTION SHOULD USE THIS FUNCTION
TaskForceClass *NewTaskForce(int type)
{
    TaskForceClass *new_taskforce;
    /*VuEnterCriticalSection();
    lastVolatileId = vuAssignmentId;
    vuAssignmentId = lastNonVolatileId;
    vuLowWrapNumber = FIRST_NON_VOLATILE_VU_ID_NUMBER;
    vuHighWrapNumber = LAST_NON_VOLATILE_VU_ID_NUMBER;*/
    new_taskforce = new TaskForceClass(type);
    /*lastNonVolatileId = vuAssignmentId;
    vuAssignmentId = lastVolatileId;
    vuLowWrapNumber = FIRST_VOLATILE_VU_ID_NUMBER;
    vuHighWrapNumber = LAST_VOLATILE_VU_ID_NUMBER;
    VuExitCriticalSection();*/
    return new_taskforce;
}

TaskForceClass::TaskForceClass(ushort type)
    : UnitClass(type, GetIdFromNamespace(NonVolatileNS))
{
    orders = 0;
    supply = 100;
    air_target = FalconNullId;
    missiles_flying = 0;
    VU_TIME SEARCHtimer = 0;
    VU_TIME AQUIREtimer = 0;
    radar_mode = FEC_RADAR_OFF;
    search_mode = FEC_RADAR_OFF;
    last_combat = last_move = 0;
    last_direction = 0;
    SetParent(1);
}

TaskForceClass::TaskForceClass(VU_BYTE **stream, long *rem)
    : UnitClass(stream, rem)
{
    if (load_log)
    {
        fprintf(load_log, "%08x TaskForceClass ", *stream - start_load_stream);
        fflush(load_log);
    }

    memcpychk(&orders, stream, sizeof(uchar), rem);
    memcpychk(&supply, stream, sizeof(Percentage), rem);

    if (supply > 100) // some scenario task forces were saved at 250/255; supply is a percentage
        supply = 100;

    air_target = FalconNullId;
    missiles_flying = 0;
    radar_mode = FEC_RADAR_OFF;
    search_mode = FEC_RADAR_OFF;
    last_combat = last_move = 0;
    last_direction = 0;

    if (GetSType() == STYPE_UNIT_CARRIER)
    {
        SetTacan(1);
    }
}

TaskForceClass::~TaskForceClass(void)
{
    if (IsAwake())
        Sleep();
}

int TaskForceClass::SaveSize(void)
{
    return UnitClass::SaveSize() + sizeof(uchar) + sizeof(Percentage);
}

int TaskForceClass::Save(VU_BYTE **stream)
{
    UnitClass::Save(stream);

    if (save_log)
    {
        fprintf(save_log, "%08x TaskForceClass ", *stream - start_save_stream);
        fflush(save_log);
    }

    memcpy(*stream, &orders, sizeof(uchar));
    *stream += sizeof(uchar);
    memcpy(*stream, &supply, sizeof(Percentage));
    *stream += sizeof(Percentage);
    return TaskForceClass::SaveSize();
}

// event handlers
int TaskForceClass::Handle(VuFullUpdateEvent *event)
{
    // copy data from temp entity to current entity
    TaskForceClass *tmp_ent = (TaskForceClass *)(event->expandedData_.get());

    orders = tmp_ent->orders;
    supply = tmp_ent->supply;
    return (UnitClass::Handle(event));
}

// This is the speed we're trying to go
int TaskForceClass::GetUnitSpeed() const
{
    return GetMaxSpeed();
}

int TaskForceClass::GetVehicleDeagData(SimInitDataClass *simdata, int remote)
{
    static CampEntity ent;
    static int round;
    int dist, i, ptIndexAt;

    // Reinitialize static vars upon query of first vehicle
    if (simdata->vehicleInUnit < 0)
    {
        simdata->vehicleInUnit = 0;
        ent = NULL;

        if (not remote)
        {
            // Used only in port
            round = 0;
            simdata->ptIndex = GetDeaggregationPoint(0, &ent);

            if (simdata->ptIndex)
            {
                // Yuck  The first call returns only the list index, NOT a real point index.
                // To ensure we have at least one set of points we have to actually query for them
                // then reset again...
                simdata->ptIndex = GetDeaggregationPoint(0, &ent);

                if (simdata->ptIndex)
                    simdata->ptIndex = GetDeaggregationPoint(0, &ent);

                ent = NULL;
                GetDeaggregationPoint(0, &ent);
            }

            // Used only at sea
            WayPoint w;
            w = GetCurrentUnitWP();

            if (w)
            {
                // Find heading to next waypoint
                GridIndex ux, uy, wx, wy;
                GetLocation(&ux, &uy);
                w->GetWPLocation(&wx, &wy);
                simdata->heading = AngleTo(ux, uy, wx, wy);
            }
        }
    }
    else
    {
        simdata->vehicleInUnit++;
    }

    if (not remote)
    {
        if (simdata->ptIndex)
        {
            // In port
            float dx, dy;

            // Find the center point and direction point for this ship
            simdata->ptIndex = GetDeaggregationPoint(simdata->campSlot, &ent);
            ptIndexAt = GetDeaggregationPoint(simdata->campSlot, &ent);

            if (not ptIndexAt)
            {
                ShiAssert(
                    not simdata
                            ->ptIndex); // We should always have an even number of points

                // Reuse the old points, but with an offset
                ent = NULL;
                GetDeaggregationPoint(simdata->campSlot, &ent); // Reset
                simdata->ptIndex =
                    GetDeaggregationPoint(simdata->campSlot, &ent);
                ptIndexAt = GetDeaggregationPoint(simdata->campSlot, &ent);
                round++;
            }

            ShiAssert(
                ptIndexAt); // We must have at least two points (center and toward)
            TranslatePointData(ent, simdata->ptIndex, &simdata->x, &simdata->y);

            // Face toward the "at" point
            dx = PtDataTable[ptIndexAt].yOffset -
                 PtDataTable[simdata->ptIndex]
                     .yOffset; // KCK NOTE: axis' are reversed
            dy = PtDataTable[ptIndexAt].xOffset -
                 PtDataTable[simdata->ptIndex]
                     .xOffset; // KCK NOTE: axis' are reversed
            simdata->heading = (float)atan2(dx, dy);

            // If we reused a point, shift our center point along the at vector
            simdata->x += dx * round;
            simdata->y += dy * round;
        }
        else
        {
            // At sea
            dist = (simdata->vehicleInUnit - 1) >> 2;

            switch ((simdata->vehicleInUnit - 1) bitand 0x3)
            {
            case 0:
                simdata->x = XPos() - 1500.0f - 1500.0f * dist;
                simdata->y = YPos() - 1500.0f - 1500.0f * dist;
                break;

            case 1:
                simdata->x = XPos() + 1500.0f + 1500.0f * dist;
                simdata->y = YPos() - 1500.0f - 1500.0f * dist;
                break;

            case 2:
                simdata->x = XPos() + 1500.0f + 1500.0f * dist;
                simdata->y = YPos() + 1500.0f + 1500.0f * dist;
                break;

            case 3:
            default:
                simdata->x = XPos() - 1500.0f - 1500.0f * dist;
                simdata->y = YPos() + 1500.0f + 1500.0f * dist;
                break;
            }
        }
    }

    // We're always at sea level
    simdata->z = 0.0f;

    // Determine skill (Sim only uses it for anti-air stuff right now, so bow to expedience
    simdata->skill = ((TeamInfo[GetOwner()]->airDefenseExperience - 60) / 10) +
                     rand() % 3 - 1;
    // simdata->skill = ((TeamInfo[GetOwner()]->navalExperience - 60) / 10) + rand()%3 - 1;

    // Clamp it to legal sim side values
    if (simdata->skill > 4)
        simdata->skill = 4;

    if (simdata->skill < 0)
        simdata->skill = 0;

    // Weapon loadout
    for (i = 0; i < HARDPOINT_MAX; i++)
    {
        simdata->weapon[i] = GetUnitWeaponId(i, simdata->campSlot);

        if (simdata->weapon[i])
            simdata->weapons[i] = GetUnitWeaponCount(i, simdata->campSlot);
        else
            simdata->weapons[i] = 0;
    }

    simdata->playerSlot = NO_PILOT;
    simdata->waypointList = CloneWPToList(GetFirstUnitWP(), NULL);

    return MOTION_GND_AI;
}


int TaskForceClass::GetDeaggregationPoint(int slot, CampEntity *installation)
{
    int pt = 0, type;
    static int last_pt, index = 0;

    if (not *installation)
    {
        // We're looking for a new list, so clear statics
        last_pt = index = 0;

        // Check if we care about placement
        if (not Moving())
        {
            // Find the appropriate installation
            GridIndex x, y;
            Objective o;
            GetLocation(&x, &y);
            o = FindNearestObjective(x, y, NULL, 0);
            *installation = o;

            // Find the appropriate list
            if (o)
            {
                ObjClassDataType *oc = o->GetObjectiveClassData();
                index = oc->PtDataIndex;

                while (index)
                {
                    if (PtHeaderDataTable[index].type == DockListType)
                    {
                        // The first time we look, we just want to know if we have a list.
                        // Return now.
                        return index;
                    }

                    index = PtHeaderDataTable[index].nextHeader;
                }

#ifdef DEBUG
                FILE *fp = fopen("PtDatErr.log", "a");

                if (fp)
                {
                    char name[80];
                    o->GetName(name, 79, FALSE);
                    fprintf(fp, "Obj %s @ %d,%d: No header list of type %d.\n",
                            name, x, y, DockListType);
                    fclose(fp);
                }

#endif
            }
        }
    }

    if (index)
    {
        // We have a list, and want to find the correct point
        UnitClassDataType *uc = GetUnitClassData();
        VehicleClassDataType *vc = GetVehicleClassData(uc->VehicleType[slot]);

        // Check which type of point we're looking for
        // TODO: Check ship type here...
        // type = SmallDockPt;
        type = LargeDockPt;

        // Return the next point, if it's the base type
        // NOTE: Log error if we don't have enough points of this type
        if (last_pt)
        {
            last_pt = pt = GetNextPt(last_pt);
#ifdef DEBUG

            if (not pt or PtDataTable[pt].type not_eq type)
            {
                FILE *fp = fopen("PtDatErr.log", "a");

                if (fp)
                {
                    char name[80];
                    GridIndex x, y;
                    (*installation)->GetName(name, 79, FALSE);
                    (*installation)->GetLocation(&x, &y);
                    fprintf(fp,
                            "HeaderList %d (Obj %s @ %d,%d): Insufficient "
                            "points of type %d.\n",
                            index, name, x, y, type);
                    fclose(fp);
                }
            }

#endif
            return pt;
        }

        // Find one of the appropriate type
        pt = GetFirstPt(index);

        while (pt)
        {
            if (PtDataTable[pt].type == type)
            {
                last_pt = pt;
                return pt;
            }

            pt = GetNextPt(pt);
        }

#ifdef DEBUG
        FILE *fp = fopen("PtDatErr.log", "a");

        if (fp)
        {
            char name[80];
            GridIndex x, y;
            (*installation)->GetName(name, 79, FALSE);
            (*installation)->GetLocation(&x, &y);
            fprintf(fp,
                    "HeaderList %d (Obj %s @ %d,%d): No points of type %d.\n",
                    index, name, x, y, type);
            fclose(fp);
        }

#endif
    }

    return pt;
}


// ============================================
// Naval AI (Artscout - 2026)
//
// A ship with no waypoints used to sit in port for ever, or shuttle 20 km north and back. With
// g_nNavalAI set it now plans routes over water squares (A* with the Naval cost table):
//  - warships sortie from port after a rest and patrol out-and-back from where they are; they go
//    to port only when supply drops below 30%, and docking resupplies them;
//  - sea tankers, cargo and supply ships sail from port to port. A tanker that docks tops up the
//    team fuel pool, but only to cover missing refinery output, so it never competes with
//    working refineries (and it is one finite load per voyage plus a rest in port).
// Waypoints carry WPF_REPEAT because ResetCurrentWP skips a flag-less waypoint whose departure
// time has passed, so only a flagged one is sailed to by distance. The in-port rest is the first
// waypoint's station time. orders == NORD_TRANSPORT marks "on a voyage" (saved with the unit).
// ============================================

extern int g_nNavalAI;
extern bool g_bNavalFixes;
extern int g_nNavalTactics;
extern bool g_bNavalConvoys;
extern int g_nNavalConvoyRespawnH;
extern int g_nNavalConvoyLoad;
// campsim NAVAL: [0] voyages/patrols planned over water, [1] plans that found no route, [2] fallbacks to the
// stock straight 20 km patrol (no terrain check on the way), [3] of those, started on a sea-mask land cell
int gNavalDiag[8][8]; // [4] moves onto a sea-mask land cell, [5] of those with the 45-degree turn limit
// bending the heading, [6] routes found only on the grid alone (sea mask relaxed)
int gNavalFixDiag[8][8] = {{0}};
int gNavalConvoyDiag[8][4] = {{0}};
extern int g_nNavalTankerFuel;

void SupplyPortDocked(Objective port, Unit ship); // supply.cpp

static int NavalIsSupportShip(TaskForce tf)
{
    int st = tf->GetSType();
    return st == STYPE_UNIT_SEA_TANKER or st == STYPE_UNIT_SEA_TRANSPORT or
           st == STYPE_UNIT_SEA_SUPPLY;
}

static int NavalFriendlyPort(Objective o, Team shipTeam)
{
    if (not o or o->GetType() not_eq TYPE_PORT)
        return 0;
    if (o->GetTeam() == shipTeam)
        return 1;
    if (g_bNavalFixes and
        GetRoE(o->GetTeam(), shipTeam, ROE_AIR_USE_BASES) == ROE_ALLOWED)
        return 1;
    return 0;
}

// A friendly, working port between mind and maxd grid squares away: the nearest one, or a random one.
static Objective NavalFindPort(TaskForce tf, GridIndex x, GridIndex y,
                               int mind, int maxd, int random)
{
    Objective best = NULL, o;
    float bestd = 1e9F;
    int seen = 0;
    VuListIterator myit(AllObjList);

    o = GetFirstObjective(&myit);

    while (o)
    {
        if (NavalFriendlyPort(o, tf->GetTeam()) and
            o->GetObjectiveStatus() > 0)
        {
            GridIndex ox, oy;
            o->GetLocation(&ox, &oy);
            float d = Distance(x, y, ox, oy);

            if (d >= mind and d <= maxd)
            {
                // NavalFixes: skip inland ports (e.g. fan-made theaters) that have no water within 1 cell
                if (g_bNavalFixes)
                {
                    int hasWater = 0;
                    for (int dy2 = -1; dy2 <= 1 and not hasWater; dy2++)
                    {
                        for (int dx2 = -1; dx2 <= 1 and not hasWater; dx2++)
                        {
                            GridIndex wx = (GridIndex)(ox + dx2), wy = (GridIndex)(oy + dy2);
                            if (wx >= 0 and wy >= 0 and wx < Map_Max_X and wy < Map_Max_Y and
                                ShipWater(wx, wy))
                                hasWater = 1;
                        }
                    }
                    if (not hasWater)
                    {
                        o = GetNextObjective(&myit);
                        continue;
                    }
                }

                if (random)
                {
                    seen++;

                    if (rand() % seen == 0)
                        best = o;
                }
                else if (d < bestd)
                {
                    bestd = d;
                    best = o;
                }
            }
        }

        o = GetNextObjective(&myit);
    }

    return best;
}

// Open-sea water-only A* router on a 2 km grid (no 96-cell PathClass limit, never cuts across
// coastal peninsulas or enters 1-cell inland rivers like the Taedong River).
// Fills `outWps` with direction-change waypoints and returns approximate path length in km (0 = no path).
static int NavalSeaAStar(GridIndex sx, GridIndex sy, GridIndex tx, GridIndex ty,
                         float maxPathKm,
                         std::vector<std::pair<GridIndex, GridIndex>> &outWps)
{
    outWps.clear();
    if (Map_Max_X <= 4 or Map_Max_Y <= 4)
        return 0;

    const int STEP = 2;
    const int GW = (Map_Max_X + STEP - 1) / STEP;
    const int GH = (Map_Max_Y + STEP - 1) / STEP;
    const int N = GW * GH;

    auto snapToWater = [&](GridIndex ix, GridIndex iy, int &ogx, int &ogy) -> bool {
        int gx0 = ix / STEP, gy0 = iy / STEP;
        for (int r = 0; r <= 4; r++)
        {
            for (int dy2 = -r; dy2 <= r; dy2++)
            {
                for (int dx2 = -r; dx2 <= r; dx2++)
                {
                    if (r > 0 and abs(dx2) not_eq r and abs(dy2) not_eq r)
                        continue;
                    int gx = gx0 + dx2, gy = gy0 + dy2;
                    if (gx < 0 or gy < 0 or gx >= GW or gy >= GH)
                        continue;
                    GridIndex wx = (GridIndex)(gx * STEP), wy = (GridIndex)(gy * STEP);
                    if (wx < Map_Max_X and wy < Map_Max_Y and ShipWater(wx, wy))
                    {
                        ogx = gx;
                        ogy = gy;
                        return true;
                    }
                }
            }
        }
        return false;
    };

    int sgx = 0, sgy = 0, tgx = 0, tgy = 0;
    if (not snapToWater(sx, sy, sgx, sgy) or not snapToWater(tx, ty, tgx, tgy))
        return 0;

    if (sgx == tgx and sgy == tgy)
        return 0;

    auto isOpenSea = [&](int gx, int gy) -> bool {
        GridIndex wx = (GridIndex)(gx * STEP), wy = (GridIndex)(gy * STEP);
        if (wx < 0 or wy < 0 or wx >= Map_Max_X or wy >= Map_Max_Y)
            return false;
        if (not ShipWater(wx, wy))
            return false;
        // Near start or goal harbor anchorage: allow narrow harbor entrance cells
        if (abs(gx - sgx) <= 3 and abs(gy - sgy) <= 3)
            return true;
        if (abs(gx - tgx) <= 3 and abs(gy - tgy) <= 3)
            return true;
        // Open-sea clearance: reject 1-cell inland rivers (require at least 5 of 8 1-km neighbors to be water)
        int wn = 0;
        for (int d = 0; d < 8; d++)
        {
            GridIndex nx2 = (GridIndex)(wx + dx[d]), ny2 = (GridIndex)(wy + dy[d]);
            if (nx2 >= 0 and ny2 >= 0 and nx2 < Map_Max_X and ny2 < Map_Max_Y and ShipWater(nx2, ny2))
                wn++;
        }
        return wn >= 5;
    };

    static std::mutex s_mtx;
    static std::vector<unsigned int> s_gen;
    static std::vector<float> s_g;
    static std::vector<int> s_parent;
    static unsigned int s_curGen = 0;

    std::lock_guard<std::mutex> lock(s_mtx);
    if ((int)s_gen.size() < N)
    {
        s_gen.assign(N, 0);
        s_g.assign(N, 1e9F);
        s_parent.assign(N, -1);
    }
    s_curGen++;
    if (s_curGen == 0)
    {
        std::fill(s_gen.begin(), s_gen.end(), 0);
        s_curGen = 1;
    }
    const unsigned int gen = s_curGen;

    struct Node {
        float f;
        int idx;
        bool operator>(const Node &o) const { return f > o.f; }
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> pq;

    const int sIdx = sgy * GW + sgx;
    const int tIdx = tgy * GW + tgx;
    s_gen[sIdx] = gen;
    s_g[sIdx] = 0.0F;
    s_parent[sIdx] = -1;
    float h0 = (float)hypot((double)(tgx - sgx), (double)(tgy - sgy)) * (float)STEP;
    pq.push({h0, sIdx});

    const int ndx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    const int ndy[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    const float ncost[8] = {2.0F, 2.8284F, 2.0F, 2.8284F, 2.0F, 2.8284F, 2.0F, 2.8284F};

    int pops = 0;
    const int MAX_POPS = 22000;
    bool found = false;

    while (not pq.empty() and pops < MAX_POPS)
    {
        Node cur = pq.top();
        pq.pop();
        pops++;

        if (cur.idx == tIdx)
        {
            found = true;
            break;
        }

        const int cx = cur.idx % GW;
        const int cy = cur.idx / GW;
        const float cg = s_g[cur.idx];
        if (cg > maxPathKm)
            continue;

        for (int d = 0; d < 8; d++)
        {
            int nx = cx + ndx[d], ny = cy + ndy[d];
            if (nx < 0 or ny < 0 or nx >= GW or ny >= GH)
                continue;
            int nIdx = ny * GW + nx;
            if (s_gen[nIdx] == gen and s_g[nIdx] <= cg + ncost[d])
                continue;
            if (not isOpenSea(nx, ny))
                continue;

            // Gentle coastal buffer: discourage scraping land by adding +0.8 km if 1-km-adjacent to land
            float extra = 0.0F;
            GridIndex wx = (GridIndex)(nx * STEP), wy = (GridIndex)(ny * STEP);
            if (wx > 1 and wy > 1 and wx + 1 < Map_Max_X and wy + 1 < Map_Max_Y)
            {
                if (not ShipWater((GridIndex)(wx + 1), wy) or not ShipWater((GridIndex)(wx - 1), wy) or
                    not ShipWater(wx, (GridIndex)(wy + 1)) or not ShipWater(wx, (GridIndex)(wy - 1)))
                    extra = 0.8F;
            }

            float ng = cg + ncost[d] + extra;
            if (ng > maxPathKm)
                continue;

            if (s_gen[nIdx] not_eq gen or ng < s_g[nIdx])
            {
                s_gen[nIdx] = gen;
                s_g[nIdx] = ng;
                s_parent[nIdx] = cur.idx;
                float h = (float)hypot((double)(tgx - nx), (double)(tgy - ny)) * (float)STEP;
                pq.push({ng + h, nIdx});
            }
        }
    }

    if (not found)
        return 0;

    // Reconstruct coarse cell path
    std::vector<int> rev;
    for (int p = tIdx; p >= 0; p = s_parent[p])
    {
        rev.push_back(p);
        if (p == sIdx) break;
    }
    if (rev.size() < 2)
        return 0;
    std::reverse(rev.begin(), rev.end());

    // Emit simplified waypoints at direction changes (or every 10 coarse steps = 20 km)
    int lastDx = 0, lastDy = 0, run = 0;
    for (size_t k = 1; k < rev.size(); k++)
    {
        int x0 = rev[k - 1] % GW, y0 = rev[k - 1] / GW;
        int x1 = rev[k] % GW, y1 = rev[k] / GW;
        int ddx = x1 - x0, ddy = y1 - y0;
        if (k > 1 and (ddx not_eq lastDx or ddy not_eq lastDy or run >= 10))
        {
            outWps.push_back({(GridIndex)(x0 * STEP), (GridIndex)(y0 * STEP)});
            run = 0;
        }
        lastDx = ddx;
        lastDy = ddy;
        run++;
    }
    // Final destination anchorage cell (use exact tx, ty if ShipWater, else snapped goal)
    if (ShipWater(tx, ty))
        outWps.push_back({tx, ty});
    else
        outWps.push_back({(GridIndex)(tgx * STEP), (GridIndex)(tgy * STEP)});

    return (int)(s_g[tIdx] + 0.5F);
}

// Lay a water route from (x,y) to (tx,ty) as flagged waypoints, one per change of direction, so a
// straight line between two waypoints is exactly the path the search found. Returns 1 if laid.
// With append set the route is added after the existing waypoints (no rest, current waypoint kept).
static int NavalRoute(TaskForce tf, GridIndex x, GridIndex y, GridIndex tx,
                      GridIndex ty, CampaignTime rest, int append = 0)
{
    PathClass path;
    GridIndex cx = x, cy = y;
    int i, h, last = -1, laid = append ? 1 : 0;
    CampaignTime now = Camp_GetCurrentTime();
    WayPoint w;

    // NavalFixes / NavalConvoys: use open-sea 2-km A* for routes > 50 km (bypasses the 96-cell
    // PathClass truncation limit and keeps ships out of 1-cell inland rivers)
    const float directDist = Distance(x, y, tx, ty);
    if ((g_bNavalFixes or g_bNavalConvoys) and directDist > 50.0F)
    {
        std::vector<std::pair<GridIndex, GridIndex>> wps;
        float maxKm = directDist * 2.1F + 80.0F;
        if (maxKm > 900.0F) maxKm = 900.0F;
        if (NavalSeaAStar(x, y, tx, ty, maxKm, wps) > 0 and not wps.empty())
        {
            if (not append)
                tf->DisposeWayPoints();
            for (size_t k = 0; k < wps.size(); k++)
            {
                w = tf->AddUnitWP(wps[k].first, wps[k].second, 0, 60, now,
                                  laid ? 0 : (int)rest, 0);
                w->SetWPFlags(WPF_REPEAT);
                laid++;
            }
            if (not append)
                tf->SetCurrentWaypoint(1);
            return 1;
        }
    }

    const int found = tf->GetUnitGridPath(&path, x, y, tx, ty);

    if (path.GetLength() < 3)
    {
        // campsim NAVAL: why a route failed (first 40)
        static int logged = 0;

        if (logged < 40)
        {
            logged++;
            printf("NAVALFAIL team %d (%d,%d)->(%d,%d) %.0f km: search %d, path %d, target cost %.0f, start "
                       "mask %d, target mask %d\n", tf->GetTeam(), x, y, tx, ty, Distance(x, y, tx, ty), found,
                       path.GetLength(), GetMovementCost(tx, ty, tf->GetMovementType(), 0, Here),
                       SeaMaskLand(x, y), SeaMaskLand(tx, ty));
        }

        return 0;
    }

    if (not append)
        tf->DisposeWayPoints();

    for (i = 0; i < path.GetLength(); i++)
    {
        h = path.GetDirection(i);

        if (h < 0 or h > 7)
            break;

        if (last >= 0 and h not_eq last)
        {
            w = tf->AddUnitWP(cx, cy, 0, 60, now, laid ? 0 : (int)rest, 0);
            w->SetWPFlags(WPF_REPEAT);
            laid++;
        }

        cx = (GridIndex)(cx + dx[h]);
        cy = (GridIndex)(cy + dy[h]);
        last = h;
    }

    w = tf->AddUnitWP(cx, cy, 0, 60, now, laid ? 0 : (int)rest, 0);
    w->SetWPFlags(WPF_REPEAT);

    if (not append)
        tf->SetCurrentWaypoint(1);

    return 1;
}

static int NavalPortHasWater(GridIndex ox, GridIndex oy)
{
    for (int dy2 = -1; dy2 <= 1; dy2++)
    {
        for (int dx2 = -1; dx2 <= 1; dx2++)
        {
            GridIndex wx = (GridIndex)(ox + dx2), wy = (GridIndex)(oy + dy2);
            if (wx >= 0 and wy >= 0 and wx < Map_Max_X and wy < Map_Max_Y and
                ShipWater(wx, wy))
                return 1;
        }
    }
    return 0;
}

// Forward declarations for real maritime logistics (NavalConvoys)
static int NavalPlanConvoy(TaskForce tf, GridIndex x, GridIndex y, Objective inport, CampaignTime rest);
static void NavalConvoyDeliver(TaskForce tf, Objective port);

// Pick the next leg for a ship that has no waypoints. Returns 1 if it got a route.
static int NavalPlan(TaskForce tf, GridIndex x, GridIndex y, Objective inport)
{
    CampaignTime rest = 0;
    Objective dest = NULL;
    GridIndex tx = 0, ty = 0;
    int tries;

    if (NavalIsSupportShip(tf))
    {
        if (inport)
            rest = (60 + rand() % 90) * CampaignMinutes; // unload and reload

        // Real maritime logistics: purposeful Rear->Front loaded convoys & Front->Rear return legs
        if (g_bNavalConvoys and NavalPlanConvoy(tf, x, y, inport, rest))
            return 1;

        dest = NavalFindPort(tf, x, y, 12, 90, TRUE);

        if (not dest)
            dest = NavalFindPort(tf, x, y, 12, 250, FALSE);

        if (not dest)
            return 0;

        dest->GetLocation(&tx, &ty);

        if (not NavalRoute(tf, x, y, tx, ty, rest))
            return 0;

        tf->SetUnitOrders(NORD_TRANSPORT);
        return 1;
    }

    if (inport)
        rest = (15 + rand() % 105) * CampaignMinutes;
    else if (tf->GetUnitSupply() < 30)
    {
        // Low on ammunition: the only reason a warship goes home
        Objective home = NavalFindPort(tf, x, y, 0, 400, FALSE);

        if (home)
        {
            home->GetLocation(&tx, &ty);

            if (NavalRoute(tf, x, y, tx, ty, 0))
                return 1;
        }
    }

    // Patrol: a loop S -> P1 -> P2 -> S over open water, S being where the ship is now. Every
    // route ends back at S, so the next plan starts from S again and the ship keeps its station
    // without storing one. The points sit on a ring around S (big ships close in, small ones
    // range wider) and are chosen away from the nearest hostile objective, so a patrol does not
    // start by steaming at the enemy coast. It docks only to resupply.
    {
        const int st = tf->GetSType();
        const int big = (st == STYPE_UNIT_CARRIER or st == STYPE_UNIT_CRUISER or
                         st == STYPE_UNIT_BATTLESHIP or
                         st == STYPE_UNIT_AMPHIBIOUS);
        const int rmin = big ? 10 : 15, rspan = big ? 15 : 30;
        float ex = 0.0F, ey = 0.0F, bestd = 150.0F;
        int haveEnemy = 0, k;
        GridIndex px[2] = {0, 0}, py[2] = {0, 0};
        float ang[2] = {0.0F, 0.0F};
        Objective o;
        VuListIterator myit(AllObjList);

        o = GetFirstObjective(&myit);

        while (o)
        {
            if (GetRoE(tf->GetTeam(), o->GetTeam(), ROE_GROUND_FIRE) ==
                ROE_ALLOWED)
            {
                GridIndex ox, oy;
                o->GetLocation(&ox, &oy);
                float d = Distance(x, y, ox, oy);

                if (d < bestd and d > 1.0F)
                {
                    bestd = d;
                    ex = (ox - x) / d;
                    ey = (oy - y) / d;
                    haveEnemy = 1;
                }
            }

            o = GetNextObjective(&myit);
        }

        for (k = 0; k < 2; k++)
        {
            int found = 0;

            for (tries = 0; tries < 16 and not found; tries++)
            {
                float a = (float)(rand() % 360) * 0.0174533F;
                float r = (float)(rmin + rand() % rspan);
                float cx = (float)cos(a), cy = (float)sin(a);
                GridIndex qx = (GridIndex)(x + cx * r),
                          qy = (GridIndex)(y + cy * r);

                if (qx < 0 or qy < 0 or qx >= Map_Max_X or qy >= Map_Max_Y or
                    not ShipWater(qx, qy))
                    continue;

                // Away from the enemy: not within 60 degrees of the way to them (relaxed on the
                // last few tries so a ship boxed in against the enemy coast still gets a patrol)
                if (haveEnemy and tries < 12 and cx * ex + cy * ey > 0.5F)
                    continue;

                // The second point must be well clear of the first
                if (k == 1 and Distance(px[0], py[0], qx, qy) < 10.0F)
                    continue;

                px[k] = qx;
                py[k] = qy;
                ang[k] = a;
                found = 1;
            }

            if (not found)
                break;
        }

        if (k == 2 and NavalRoute(tf, x, y, px[0], py[0], rest))
        {
            NavalRoute(tf, px[0], py[0], px[1], py[1], 0, 1);
            NavalRoute(tf, px[1], py[1], x, y, 0, 1);
            return 1;
        }

        // Could not find two points: out and back to one
        if (k >= 1 and NavalRoute(tf, x, y, px[0], py[0], rest))
        {
            NavalRoute(tf, px[0], py[0], x, y, 0, 1);
            return 1;
        }
    }

    return 0;
}

// A tanker that has docked: add one load to the team fuel pool, scaled by how much refinery
// output is missing (nothing at all while every refinery is working).
static void NavalDeliverFuelToTeam(Team t)
{
    Objective o;
    int n = 0, sum = 0, missing;
    VuListIterator myit(AllObjList);

    if (not TeamInfo[t])
        return;

    o = GetFirstObjective(&myit);

    while (o)
    {
        if (o->GetType() == TYPE_REFINERY and o->GetTeam() == t)
        {
            n++;
            sum += o->GetObjectiveStatus();
        }

        o = GetNextObjective(&myit);
    }

    missing = n ? 100 - sum / n : 100;

    if (missing > 0)
    {
        TeamInfo[t]->SetFuelAvail(TeamInfo[t]->GetFuelAvail() +
                                  g_nNavalTankerFuel * missing / 100);
    }
}

static void NavalDeliverFuel(TaskForce tf, Objective port = NULL)
{
    if (tf->GetSType() not_eq STYPE_UNIT_SEA_TANKER or g_nNavalTankerFuel <= 0)
        return;

    NavalDeliverFuelToTeam(tf->GetTeam());

    // NavalFixes: allied tanker unloading at an allied port also helps cover the port owner's missing refineries
    if (g_bNavalFixes and port and port->GetTeam() not_eq tf->GetTeam())
        NavalDeliverFuelToTeam(port->GetTeam());
}

// ============================================
// Real Maritime Logistics (g_bNavalConvoys)
//
// Support ships run alternating coastal corridors between Rear Source Ports (high DistanceToFront,
// e.g. Najin/Ch'ongjin on NK East Coast, Sinuiju on NK West Coast, Pusan/Mokpo for ROK) and
// Forward Destination Ports (low DistanceToFront, e.g. Wonsan/Kosong/Hungnam/Namp'o/Haeju/Incheon):
//   - Outbound loaded (orders == NORD_TRANSPORT): delivers fuel (tankers) directly to nearby coastal
//     air squadrons + FuelAvail, or ground supply (cargo/supply ships) directly to nearby coastal
//     battalions + SupplyAvail, scaled by surviving hulls and destination port status.
//   - Return empty (orders == NORD_NONE): sails back up the same coast to reload at a rear port.
// ============================================

// Pick a same-coast Rear->Front or Front->Rear leg for a support ship. Returns 1 if routed.
static int NavalPlanConvoy(TaskForce tf, GridIndex x, GridIndex y, Objective inport, CampaignTime rest)
{
    const Team t = tf->GetTeam();
    const float myFront = DistanceToFront(x, y);

    struct PortCand {
        Objective o;
        GridIndex px, py;
        float dist;
        float frontD;
    };
    std::vector<PortCand> fwdCands;
    std::vector<PortCand> rearCands;

    VuListIterator oit(AllObjList);
    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (not NavalFriendlyPort(o, t) or o->GetObjectiveStatus() <= 0)
            continue;
        if (o == inport)
            continue;
        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);
        if (not NavalPortHasWater(ox, oy))
            continue;
        float d = Distance(x, y, ox, oy);
        if (d < 25.0F or d > 480.0F)
            continue;

        float fd = DistanceToFront(ox, oy);
        PortCand pc = {o, ox, oy, d, fd};
        if (fd < myFront - 45.0F)
            fwdCands.push_back(pc);
        else if (fd > myFront + 45.0F)
            rearCands.push_back(pc);
    }

    // Decide direction:
    //  - If at a forward port (no ports much closer to front, or rear ports exist and we're near the front),
    //    sail back north/rear EMPTY (NORD_NONE) to reload.
    //  - Otherwise sail toward a forward port LOADED (NORD_TRANSPORT).
    bool goForward = true;
    if (inport and not rearCands.empty() and (fwdCands.empty() or myFront < 130.0F))
        goForward = false;
    else if (fwdCands.empty())
        goForward = false;

    std::vector<PortCand> &pool = goForward ? fwdCands : rearCands;
    if (pool.empty())
        return 0;

    // Sort: forward wants lowest frontD (closest to the fight); rear wants highest frontD (safest source port)
    for (size_t i = 1; i < pool.size(); i++)
    {
        for (size_t j = i; j > 0; j--)
        {
            bool better = goForward ? (pool[j].frontD < pool[j - 1].frontD)
                                    : (pool[j].frontD > pool[j - 1].frontD);
            if (better)
                std::swap(pool[j], pool[j - 1]);
            else
                break;
        }
    }

    // Try top candidates (slight randomization among top 3 so convoys spread across Wonsan/Kosong/Hungnam etc.)
    int topN = (int)pool.size();
    if (topN > 4) topN = 4;
    int startIdx = (topN > 1) ? (rand() % (topN > 3 ? 3 : topN)) : 0;

    for (int k = 0; k < topN; k++)
    {
        const PortCand &pc = pool[(startIdx + k) % topN];
        // Target an open-water anchorage cell (within 1-2 km of the port) so the convoy never steps onto a cost=99 land cell
        GridIndex ax = pc.px, ay = pc.py;
        if (not ShipWater(ax, ay))
        {
            if (not NavalFindWaterNear(pc.px, pc.py, 1, 2, &ax, &ay))
                continue;
        }
        // Use open-sea A* with same-coast detour cap (bypasses 96-cell PathClass limit!)
        std::vector<std::pair<GridIndex, GridIndex>> wps;
        const float maxKm = pc.dist * 1.95F + 50.0F;
        int pathKm = NavalSeaAStar(x, y, ax, ay, maxKm, wps);
        if (pathKm <= 0 or wps.empty())
            continue;

        tf->DisposeWayPoints();
        CampaignTime now = Camp_GetCurrentTime();
        for (size_t wi = 0; wi < wps.size(); wi++)
        {
            WayPoint w = tf->AddUnitWP(wps[wi].first, wps[wi].second, 0, 60, now,
                                       wi == 0 ? (int)rest : 0, 0);
            w->SetWPFlags(WPF_REPEAT);
        }
        tf->SetCurrentWaypoint(1);
        tf->SetUnitOrders(goForward ? NORD_TRANSPORT : NORD_NONE);
        return 1;
    }

    return 0;
}

// Loaded convoy arrived at destination port: deliver real fuel or ground supply scaled by
// surviving ship fraction and destination port operational status.
static void NavalConvoyDeliver(TaskForce tf, Objective port)
{
    if (not g_bNavalConvoys or not tf or not port or g_nNavalConvoyLoad <= 0)
        return;

    const int st = tf->GetSType();
    if (st not_eq STYPE_UNIT_SEA_TANKER and st not_eq STYPE_UNIT_SEA_SUPPLY and
        st not_eq STYPE_UNIT_SEA_TRANSPORT)
        return;

    int full = tf->GetFullstrengthVehicles();
    int have = tf->GetTotalVehicles();
    if (have <= 0)
        return;
    float hullFrac = (full > 0) ? ((float)have / (float)full) : 1.0F;
    if (hullFrac > 1.0F) hullFrac = 1.0F;

    int portStat = port->GetObjectiveStatus();
    if (portStat <= 0)
        return;
    float portFrac = (float)(portStat > 100 ? 100 : portStat) * 0.01F;

    int load = (int)((float)g_nNavalConvoyLoad * hullFrac * portFrac + 0.5F);
    if (load < 1)
        return;

    Team pt = port->GetTeam();
    if (not TeamInfo[pt])
        pt = tf->GetTeam();
    if (not TeamInfo[pt])
        return;

    GridIndex px, py;
    port->GetLocation(&px, &py);

    if (st == STYPE_UNIT_SEA_TANKER)
    {
        // Fuel convoy: directly top up friendly/allied air squadrons within 65 km of the port,
        // and put the remainder into the port owner's national FuelAvail pool.
        int rem = load;
        VuListIterator sit(AllAirList);
        for (Unit u = GetFirstUnit(&sit); u and rem > 0; u = GetNextUnit(&sit))
        {
            if (not u->IsSquadron() or u->IsDead())
                continue;
            if (u->GetTeam() not_eq pt and
                GetRoE(u->GetTeam(), pt, ROE_AIR_USE_BASES) not_eq ROE_ALLOWED)
                continue;
            GridIndex ux, uy;
            u->GetLocation(&ux, &uy);
            if (Distance(px, py, ux, uy) > 65.0F)
                continue;
            int share = rem / 2;
            if (share < 10) share = rem;
            if (share > rem) share = rem;
            u->SupplyUnit(0, share);
            rem -= share;
        }
        if (rem > 0)
            TeamInfo[pt]->SetFuelAvail(TeamInfo[pt]->GetFuelAvail() + rem);

        gNavalConvoyDiag[pt % 8][1]++;
        gNavalConvoyDiag[pt % 8][3] += load;
    }
    else
    {
        // Supply / Transport convoy: distribute directly to friendly/allied ground battalions
        // within 50 km of the port (nearest first, up to their need), remainder to SupplyAvail.
        struct BatNeed { Unit u; float d; int need; };
        std::vector<BatNeed> needs;
        VuListIterator uit(AllUnitList);
        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        {
            if (not u->IsBattalion() or u->IsDead())
                continue;
            if (GetRoE(u->GetTeam(), pt, ROE_GROUND_FIRE) == ROE_ALLOWED)
                continue;
            if (u->GetTeam() not_eq pt and
                GetRoE(u->GetTeam(), pt, ROE_AIR_USE_BASES) not_eq ROE_ALLOWED)
                continue;
            GridIndex ux, uy;
            u->GetLocation(&ux, &uy);
            float d = Distance(px, py, ux, uy);
            if (d > 50.0F)
                continue;
            int nd = u->GetUnitSupplyNeed(FALSE);
            if (nd > 0)
                needs.push_back({u, d, nd});
        }

        for (size_t i = 1; i < needs.size(); i++)
            for (size_t j = i; j > 0 and needs[j].d < needs[j - 1].d; j--)
                std::swap(needs[j], needs[j - 1]);

        int rem = load;
        for (const BatNeed &bn : needs)
        {
            if (rem <= 0) break;
            int give = (bn.need < rem) ? bn.need : rem;
            if (give > 0)
            {
                bn.u->SupplyUnit(give, 0);
                rem -= give;
            }
        }
        if (rem > 0)
            TeamInfo[pt]->SetSupplyAvail(TeamInfo[pt]->GetSupplyAvail() + rem);

        gNavalConvoyDiag[pt % 8][2]++;
        gNavalConvoyDiag[pt % 8][3] += load;
    }
}

// Find a valid theater-appropriate TaskForce class ID (tid) for STYPE_UNIT_SEA_TANKER or STYPE_UNIT_SEA_SUPPLY.
static ushort NavalFindConvoyTid(Team owner, int wantedStype)
{
    // First prefer cloning an existing friendly TaskForce of the same stype (exact theater 3D model)
    VuListIterator uit(AllRealList);
    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        if (u->IsTaskForce() and not u->IsDead() and u->GetSType() == wantedStype and
            (u->GetTeam() == owner or GetRoE(u->GetTeam(), owner, ROE_AIR_USE_BASES) == ROE_ALLOWED))
            return u->Type();
    }

    // Fallback: pick any existing TaskForce of the same stype in the scenario
    uit = VuListIterator(AllRealList);
    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        if (u->IsTaskForce() and not u->IsDead() and u->GetSType() == wantedStype)
            return u->Type();
    }

    // Last resort: scan Falcon4ClassTable for a populated DOMAIN_SEA TaskForce class of wantedStype
    ushort tid = GetClassID(DOMAIN_SEA, CLASS_UNIT, TYPE_TASKFORCE, wantedStype, SPTYPE_ANY, 0, 0, 0);
    if (tid)
        return (ushort)(tid + VU_LAST_ENTITY_TYPE);

    return 0;
}

// Spawn replacement merchant convoys on under-served Rear->Front coastal corridors (e.g. NK East & West coasts).
void NavalConvoyTick(Team owner)
{
    if (not g_bNavalConvoys or g_nNavalConvoyRespawnH <= 0 or not TeamInfo[owner])
        return;

    const CampaignTime now = TheCampaign.CurrentTime;
    static CampaignTime s_lastReset = 0;
    static CampaignTime s_lastTeamTick[NUM_TEAMS] = {0};
    static std::map<int, CampaignTime> s_corridorLastSpawn;

    if (now < s_lastReset)
    {
        memset(s_lastTeamTick, 0, sizeof(s_lastTeamTick));
        s_corridorLastSpawn.clear();
    }
    s_lastReset = now;

    // Wait 1 hour after campaign start so initial setup settles, and rate-limit to once per 30 min per team
    if (now < 1 * CampaignHours)
        return;
    if (s_lastTeamTick[owner] > 0 and now - s_lastTeamTick[owner] < 30 * CampaignMinutes)
        return;
    s_lastTeamTick[owner] = now;

    // Collect this team's own working water-accessible ports
    struct PortInfo {
        Objective o;
        GridIndex x, y;
        float frontD;
        int status;
    };
    std::vector<PortInfo> myPorts;
    {
        VuListIterator oit(AllObjList);
        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            if (o->GetType() not_eq TYPE_PORT or o->GetTeam() not_eq owner)
                continue;
            int st = o->GetObjectiveStatus();
            if (st <= 0)
                continue;
            GridIndex ox, oy;
            o->GetLocation(&ox, &oy);
            if (not NavalPortHasWater(ox, oy))
                continue;
            myPorts.push_back({o, ox, oy, DistanceToFront(ox, oy), st});
        }
    }
    if (myPorts.size() < 2)
        return;

    // Sort ports farthest-from-front first to pick distinct Rear Source Ports (>160 km apart = distinct coasts)
    for (size_t i = 1; i < myPorts.size(); i++)
        for (size_t j = i; j > 0 and myPorts[j].frontD > myPorts[j - 1].frontD; j--)
            std::swap(myPorts[j], myPorts[j - 1]);

    std::vector<PortInfo> corridors;
    for (const PortInfo &p : myPorts)
    {
        if (p.status <= 25 or p.frontD < 120.0F)
            continue;
        bool dupCoast = false;
        for (const PortInfo &c : corridors)
        {
            if (Distance(p.x, p.y, c.x, c.y) < 160.0F)
            {
                dupCoast = true;
                break;
            }
        }
        if (dupCoast)
            continue;

        // Verify at least one forward port exists on this coast within 480 km and >=70 km closer to front
        bool hasForward = false;
        for (const PortInfo &f : myPorts)
        {
            if (f.frontD < p.frontD - 70.0F and Distance(p.x, p.y, f.x, f.y) <= 480.0F)
            {
                hasForward = true;
                break;
            }
        }
        if (hasForward)
            corridors.push_back(p);
    }

    if (corridors.empty())
        return;

    // Count existing live support ships for this team
    struct SupPos { GridIndex x, y; int st; };
    std::vector<SupPos> existing;
    {
        VuListIterator uit(AllRealList);
        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        {
            if (u->IsTaskForce() and not u->IsDead() and u->GetTeam() == owner and
                NavalIsSupportShip((TaskForce)u))
            {
                GridIndex ux, uy;
                u->GetLocation(&ux, &uy);
                existing.push_back({ux, uy, u->GetSType()});
            }
        }
    }

    // Cap total live support ships per team so we never flood the map
    if ((int)existing.size() >= 8)
        return;

    const CampaignTime cooldown = (CampaignTime)g_nNavalConvoyRespawnH * CampaignHours;

    for (const PortInfo &rear : corridors)
    {
        int key = (owner << 16) | (rear.o->GetCampID() & 0xFFFF);
        auto it = s_corridorLastSpawn.find(key);
        if (it != s_corridorLastSpawn.end() and now - it->second < cooldown)
            continue;

        // Count live tankers & cargo ships already operating on this corridor (within 360 km of rear port)
        int nTanker = 0, nSupply = 0;
        for (const SupPos &sp : existing)
        {
            if (Distance(rear.x, rear.y, sp.x, sp.y) <= 360.0F)
            {
                if (sp.st == STYPE_UNIT_SEA_TANKER) nTanker++;
                else nSupply++;
            }
        }
        if (nTanker >= 1 and nSupply >= 1)
            continue;

        int wantStype = (nTanker == 0) ? STYPE_UNIT_SEA_TANKER : STYPE_UNIT_SEA_SUPPLY;
        ushort tid = NavalFindConvoyTid(owner, wantStype);
        if (not tid)
            continue;

        GridIndex wx = rear.x, wy = rear.y;
        if (not ShipWater(wx, wy))
        {
            if (not NavalFindWaterNear(rear.x, rear.y, 1, 3, &wx, &wy))
                continue;
        }

        TaskForce tf = NewTaskForce(tid);
        if (not tf)
            continue;

        tf->SetOwner(rear.o->GetOwner());
        tf->BuildElements();
        if (tf->GetTotalVehicles() <= 0)
            tf->SetNumVehicles(0, 1);
        tf->ResetLocations(wx, wy);
        tf->ResetDestinations(wx, wy);
        tf->SetUnitSupply(100);
        vuDatabase->Insert(tf);

        // Immediately route it southbound on a loaded convoy run; if no same-coast route exists, clean up
        if (not NavalPlanConvoy(tf, wx, wy, rear.o, 5 * CampaignMinutes))
        {
            tf->KillUnit();
            continue;
        }

        s_corridorLastSpawn[key] = now;
        gNavalConvoyDiag[owner % 8][0]++;
        existing.push_back({wx, wy, wantStype});
    }
}

// Find an open-water cell in the annulus [minR, maxR] around (cx, cy), preferring cells near (minR + maxR)/2
// that stay clear of land. Returns 1 if found.
int NavalFindWaterNear(GridIndex cx, GridIndex cy, int minR, int maxR,
                       GridIndex *outX, GridIndex *outY)
{
    if (minR < 1) minR = 1;
    if (maxR < minR) maxR = minR;

    // Try rings outward from a comfortable standoff radius
    int midR = (minR + maxR) / 2;
    for (int dr = 0; dr <= (maxR - minR); dr++)
    {
        int radii[2] = {midR + dr, midR - dr};
        for (int pass = 0; pass < 2; pass++)
        {
            int r = radii[pass];
            if (r < minR or r > maxR or (dr == 0 and pass == 1))
                continue;
            // Sample 16 bearings around the ring (randomized start so ships spread out)
            int start = rand() % 16;
            for (int k = 0; k < 16; k++)
            {
                float a = (float)((start + k) % 16) * (6.2831853F / 16.0F);
                GridIndex qx = (GridIndex)(cx + (float)cos(a) * (float)r);
                GridIndex qy = (GridIndex)(cy + (float)sin(a) * (float)r);
                if (qx >= 1 and qy >= 1 and qx < Map_Max_X - 1 and qy < Map_Max_Y - 1 and
                    ShipWater(qx, qy))
                {
                    *outX = qx;
                    *outY = qy;
                    return 1;
                }
            }
        }
    }
    return 0;
}

// NTM tactical order: plot an A* water route to (tx, ty) and assign newOrder (NORD_ATTACK / NORD_BOMBARD).
int NavalOrderMove(TaskForce tf, GridIndex tx, GridIndex ty, int newOrder)
{
    GridIndex x, y;
    if (not tf or tf->IsDead())
        return 0;

    if (not ShipWater(tx, ty))
        return 0;

    tf->GetLocation(&x, &y);

    // Already right at target water cell: just set order and hold
    if (Distance(x, y, tx, ty) <= 4.0F)
    {
        tf->DisposeWayPoints();
        tf->SetUnitOrders((uchar)newOrder);
        return 1;
    }

    if (not NavalRoute(tf, x, y, tx, ty, 0))
        return 0;

    tf->SetUnitOrders((uchar)newOrder);
    return 1;
}

int TaskForceOrderStation(TaskForce tf, GridIndex tx, GridIndex ty)
{
    GridIndex x, y;

    if (not tf)
        return 0;

    // The map picture and the campaign's 1 km cover cells do not agree at a coast, so a drop that
    // looks like open water can be a land cell and the other way round. A drop within 3 km of a
    // friendly working port is an order to dock there; any other drop on land is moved to the
    // nearest water cell within 6 km (and refused if there is none).
    if (not ShipWater(tx, ty))
    {
        Objective port = NavalFindPort(tf, tx, ty, 0, 3, FALSE);

        if (port)
            port->GetLocation(&tx, &ty);
        else
        {
            int r, i, j, found = 0;

            for (r = 1; r <= 6 and not found; r++)
            {
                for (j = -r; j <= r and not found; j++)
                {
                    for (i = -r; i <= r and not found; i++)
                    {
                        if (abs(i) not_eq r and abs(j) not_eq r)
                            continue; // the ring only

                        GridIndex qx = (GridIndex)(tx + i), qy = (GridIndex)(ty + j);

                        if (qx >= 0 and qy >= 0 and qx < Map_Max_X and qy < Map_Max_Y and ShipWater(qx, qy))
                        {
                            tx = qx;
                            ty = qy;
                            found = 1;
                        }
                    }
                }
            }

            if (not found)
                return 0;
        }
    }

    tf->GetLocation(&x, &y);

    if (not NavalRoute(tf, x, y, tx, ty, 0))
    {
        // Too close for a route: just stay where we are
        if (Distance(x, y, tx, ty) > 3.0F)
            return 0;

        tf->DisposeWayPoints();
    }

    tf->SetUnitOrders(NORD_STATION);
    return 1;
}

void TaskForceReleaseStation(TaskForce tf)
{
    if (tf and tf->GetUnitOrders() == NORD_STATION)
        tf->SetUnitOrders(NORD_NONE);
}

int TaskForceClass::MoveUnit(CampaignTime time)
{
    GridIndex x = 0, y = 0;
    GridIndex nx = 0, ny = 0;
    GridIndex ox = 0, oy = 0;
    WayPoint w = NULL, ow = NULL;
    Objective o = NULL;
    int moving = 1;
    CampaignHeading h = 0;

    // RV - Biker
    // Naval units now have three modes:
    // (a) Sit still in harbor
    // (b) Do a 20 km track (repeating waypoints)
    // (c) Followy WPs

    GetLocation(&x, &y);

    w = ResetCurrentWP(this);

    FindNearestUnit(x, y, NULL);

    // Check for mode a
    o = FindNearestObjective(x, y, NULL, 1);

    // NavalFixes: run in-port docking (resupply, PortCargoHours, one-shot tanker/convoy unload)
    // BEFORE the NORD_STATION early return so player-ordered "Dock at port" actually works.
    // Check within 3 km (harbor anchorage) so ships don't have to step onto a port's dry-land center cell.
    Objective dockPort = NULL;
    if (g_bNavalFixes and not w)
    {
        if (o and NavalFriendlyPort(o, GetTeam()) and o->GetObjectiveStatus() > 0)
            dockPort = o;
        else
            dockPort = NavalFindPort(this, x, y, 0, 4, FALSE);

        Objective port = dockPort;
        if (port)
        {
            SupplyPortDocked(port, this);

            // Cap rearming by port operational status and draw modestly from port owner's supply pool
            int cap = port->GetObjectiveStatus();
            if (cap > 100) cap = 100;
            if (GetUnitSupply() < cap)
            {
                int need = cap - GetUnitSupply();
                Team pt = port->GetTeam();
                if (TeamInfo[pt])
                {
                    int cost = need / 4;
                    if (cost < 1) cost = 1;
                    int avail = TeamInfo[pt]->GetSupplyAvail();
                    if (avail > 0)
                    {
                        int pay = (cost < avail) ? cost : avail;
                        TeamInfo[pt]->SetSupplyAvail(avail - pay);
                    }
                }
                SetUnitSupply(cap);
                gNavalFixDiag[GetTeam() % 8][7]++;
            }

            // One-shot fuel/supply delivery on arrival (either AI NORD_TRANSPORT or player NORD_STATION finishing waypoints)
            const bool justArrivedStation =
                (GetUnitOrders() == NORD_STATION and GetFirstUnitWP() not_eq NULL);
            if (GetUnitOrders() == NORD_TRANSPORT or justArrivedStation)
            {
                NavalDeliverFuel(this, port);
                NavalConvoyDeliver(this, port);
                if (GetUnitOrders() == NORD_TRANSPORT)
                    SetUnitOrders(NORD_NONE);
                else
                    DisposeWayPoints(); // prevent repeat unload while holding NORD_STATION in port
            }
        }
    }

    // Artscout - 2026: a player-ordered ship holds its station once it has arrived
    if (not w and GetUnitOrders() == NORD_STATION)
        return TRUE;

    // NavalTactics: warships on NORD_BOMBARD hold firing station until NTM retasks them
    // or their ammunition drops below 30% (at which point they return to port to rearm).
    if (g_nNavalTactics > 0 and not w and GetUnitOrders() == NORD_BOMBARD)
    {
        if (GetUnitSupply() >= 30)
            return TRUE;
        SetUnitOrders(NORD_NONE);
    }
    if (g_nNavalTactics > 0 and not w and GetUnitOrders() == NORD_ATTACK)
    {
        SetUnitOrders(NORD_NONE);
    }

    // Artscout - 2026 (NAVAL AI): plan the next leg instead of idling
    if (g_nNavalAI and not w)
    {
        Objective port = dockPort ? dockPort : ((o and o->GetType() == TYPE_PORT) ? o : NULL);

        if (not g_bNavalFixes and port and port->GetTeam() == GetTeam())
        {
            SupplyPortDocked(port, this); // PortCargoHours: this port has seen a cargo ship (supply.cpp)

            // Docking resupplies a ship that is low (never lowers one above 100)
            if (GetUnitSupply() < 100)
                SetUnitSupply(100);

            // A tanker/convoy that has finished a voyage unloads here
            if (GetUnitOrders() == NORD_TRANSPORT)
            {
                NavalDeliverFuel(this, port);
                NavalConvoyDeliver(this, port);
                SetUnitOrders(NORD_NONE);
            }
        }

        extern int gNavalDiag[8][8];

        if (NavalPlan(this, x, y, port))
        {
            w = GetCurrentUnitWP();
            gNavalDiag[GetTeam() % 8][0]++;
        }
        else
            gNavalDiag[GetTeam() % 8][1]++;
    }

    // RV - Biker - If we are in port and have no WPs do nothing
    if (o and o->GetType() == TYPE_PORT and not w)
    {
        return TRUE;
    }

    // If not in port and no WPs... create a repeating path 20 km north and back
    if (not w)
    {
        extern int gNavalDiag[8][8];
        gNavalDiag[GetTeam() % 8][2]++;
        gNavalDiag[GetTeam() % 8][3] += SeaMaskLand(x, y) ? 1 : 0;
        DisposeWayPoints();

        w = AddUnitWP(x, y, 0, 60, TheCampaign.CurrentTime + (rand() % 15), 0,
                      0);
        w->SetWPFlags(WPF_REPEAT);

        // This should prevent naval units to run into ground
        if (ShipWater(x, y + 20))
        {
            w = AddUnitWP(x, y + 20, 0, 60,
                          TheCampaign.CurrentTime +
                              (15 + (rand() % 15)) * CampaignMinutes,
                          0, 0);
        }
        else
        {
            w = AddUnitWP(x, y, 0, 60,
                          TheCampaign.CurrentTime + 15 * CampaignMinutes, 0, 0);
        }

        w->SetWPFlags(WPF_REPEAT);

        w = AddUnitWP(x, y, 0, 60,
                      TheCampaign.CurrentTime +
                          (30 + (rand() % 15)) * CampaignMinutes,
                      0xffffffff, 0);
        w->SetWPFlags(WPF_REPEAT);

        SetCurrentWaypoint(1);
        w = GetCurrentUnitWP();
    }

    w->GetWPLocation(&nx, &ny);

    // RV - Biker - Wait for departure
    if (Camp_GetCurrentTime() < w->GetWPDepartureTime())
    {
        SetUnitLastMove(Camp_GetCurrentTime());
        return 0;
    }

    // Move, if we're not at destination
    if (x not_eq nx or y not_eq ny)
    {
        if (w)
            ow = w->GetPrevWP();

        if (ow)
            ow->GetWPLocation(&ox, &oy);
        else
            GetLocation(&ox, &oy);

        // Artscout - 2026 (g_bNavalMoveFix, 0 = stock): ChangeUnitLocation moves one cell a call, but this
        // loop steered every step of the tick from where the ship was when the tick began -- one compass
        // heading for the whole tick, and the arrival test (DirectionTo returns Here at the waypoint) never
        // saw the waypoint, so ships overshot their turns and cut across coasts.
        extern bool g_bNavalMoveFix;

        while (moving)
        {
            if (g_bNavalMoveFix)
                GetLocation(&x, &y);

            h = DirectionTo(ox, oy, nx, ny, x, y);

            extern bool g_bUnitLogicFixes;
            if (h > 7)
            {
                if (not g_bUnitLogicFixes) { extern int gAudit2D[16]; gAudit2D[12]++; }
                moving = 0;
                h = Here;
            }

            // This is kinda hacky - basically, limit change in direction to 45 deg per move
            if (not g_bUnitLogicFixes or h <= 7)
            {
                if (h > last_direction)
                {
                    if (h - last_direction < 5)
                        h = (last_direction + 1) bitand 0x07;
                    else
                        h = (last_direction + 7) bitand 0x07;
                }

                else if (h < last_direction)
                {
                    if (last_direction - h < 5)
                        h = (last_direction + 7) bitand 0x07;
                    else
                        h = (last_direction + 1) bitand 0x07;
                }
            }

            //this moves the unit
            const int wanted = DirectionTo(ox, oy, nx, ny, x, y); // before the turn limit, for campsim NAVAL

            // NavalFixes: never let the 45-degree turn clamp push a ship onto a cost=99 land cell
            // when the A* waypoint direction itself stays on open water.
            if (g_bNavalFixes and h <= 7 and wanted <= 7 and h not_eq wanted)
            {
                GridIndex hx = (GridIndex)(x + dx[h]), hy = (GridIndex)(y + dy[h]);
                GridIndex wx2 = (GridIndex)(x + dx[wanted]), wy2 = (GridIndex)(y + dy[wanted]);
                if (hx >= 0 and hy >= 0 and hx < Map_Max_X and hy < Map_Max_Y and
                    wx2 >= 0 and wy2 >= 0 and wx2 < Map_Max_X and wy2 < Map_Max_Y and
                    not ShipWater(hx, hy) and ShipWater(wx2, wy2))
                {
                    h = (CampaignHeading)wanted;
                }
            }

            if (ChangeUnitLocation(h) > 0)
            {
                last_direction = h;

                GridIndex mx, my;
                GetLocation(&mx, &my);

                if (SeaMaskLand(mx, my))
                {
                    extern int gNavalDiag[8][8];
                    gNavalDiag[GetTeam() % 8][4]++;
                    gNavalDiag[GetTeam() % 8][5] += (h not_eq wanted) ? 1 : 0;
                }

                // NavalFixes: keep carrier-based squadrons glued to the carrier as it sails
                if (g_bNavalFixes and GetSType() == STYPE_UNIT_CARRIER and
                    GetNumVehicles(0) > 0)
                {
                    VuListIterator sit(AllAirList);
                    for (Unit u = GetFirstUnit(&sit); u; u = GetNextUnit(&sit))
                    {
                        if (u->IsSquadron() and not u->IsDead() and
                            ((Squadron)u)->GetUnitAirbaseID() == Id())
                        {
                            GridIndex sx2, sy2;
                            u->GetLocation(&sx2, &sy2);
                            if (sx2 not_eq mx or sy2 not_eq my)
                            {
                                u->SetLocation(mx, my);
                                gNavalFixDiag[u->GetTeam() % 8][1]++;
                            }
                        }
                    }
                }
            }
            else
            {
                moving = 0;
            }

            // Now do combat
            if (GetCombatTime() > CombatTime())
            {
                DoCombat();
            }
        }
    }

    return 0;
}

int TaskForceClass::DoCombat(void)
{
    int combat;
    SetCombatTime(TheCampaign.CurrentTime);

#if 0 // JPO mthis stuff now done in Choose Target - like Battalion
    // KCK: Super simple targetting (c)
    Team who = GetTeam();
    CampEntity e;
    FalconEntity *react_against = NULL, *air_react_against = NULL;
    int react, spot, best_reaction = 1, best_air_react = 1;
    int search_dist;
    float react_distance, air_react_distance, d;
    react_distance = air_react_distance = 9999.0F;

    SetEngaged(0);
    SetCombat(0);
    SetChecked();

    search_dist = GetDetectionRange(Air);
#ifdef VU_GRID_TREE_Y_MAJOR
    VuGridIterator detit(RealUnitProxList, YPos(), XPos(), (BIG_SCALAR)GridToSim(search_dist));
#else
    VuGridIterator detit(RealUnitProxList, XPos(), YPos(), (BIG_SCALAR)GridToSim(search_dist));
#endif
    e = (CampEntity)detit.GetFirst();

    while (e)
    {
        if (GetRoE(who, e->GetTeam(), ROE_GROUND_FIRE) == ROE_ALLOWED)
        {
            combat = 0;
            react = DetectVs(e, &d, &combat, &spot);

            if ( not e->IsFlight() and react >= best_reaction and d < react_distance)
            {
                // React vs a ground/Naval target
                best_reaction = react;
                react_distance = d;
                react_against = e;
                SetEngaged(1);
                SetCombat(combat);
            }
            else if (e->IsFlight() and react >= best_air_react and d < air_react_distance)
            {
                // React vs an air target -
                best_air_react = react;
                air_react_distance = d;
                air_react_against = e;

                if ( not e->IsAggregate())
                {
                    // Pick a specific aircraft in the flight if it's deaggregated
                    CampEnterCriticalSection();

                    if (e->GetComponents())
                    {
                        VuListIterator cit(e->GetComponents());
                        FalconEntity *fe;
                        float rsq, brsq = FLT_MAX;

                        fe = (FalconEntity *)cit.GetFirst();

                        while (fe)
                        {
                            rsq = DistSqu(XPos(), YPos(), fe->XPos(), fe->YPos());

                            if (rsq < brsq)
                            {
                                air_react_against = fe;
                                air_react_distance = (float)sqrt(rsq);
                                brsq = rsq;
                            }

                            fe = (FalconEntity *)cit.GetNext();
                        }
                    }

                    CampLeaveCriticalSection();
                }

                SetEngaged(1);
                SetCombat(combat);
            }
        }

        e = (CampEntity)detit.GetNext();
    }

    if (air_react_against)
        SetAirTarget(air_react_against);

    if (react_against)
        SetTarget(react_against);

#endif

    if (Engaged())
    {
        FalconEntity *e = GetTarget();
        FalconEntity *a = GetAirTarget();

        // Check vs our Ground Target
        if (not e)
            SetTarget(NULL);
        else
        {
            if (Combat() and IsAggregate())
            {
                combat = ::DoCombat(this, e);

                if (combat <= 0 or Targeted())
                    SetTargeted(0);
            }
        }

        // Check vs our Air Target
        if (not a)
            SetAirTarget(NULL);
        else if (Combat() and IsAggregate())
        {
            combat = ::DoCombat(this, a);

            if (combat < 0)
                SetAirTarget(
                    NULL); // Clear targeting data so we can look for another
        }
    }

    return 0;
}

int TaskForceClass::Reaction(CampEntity e, int knowledge, float range)
{
    int score = 0, enemy_threat_bonus = 1;
    CampEntity et = NULL;
    MoveType tmt, omt;

    if (not e)
        return 0;

    // Some basic info on us.
    omt = GetMovementType();
    tmt = e->GetMovementType();

    // Aircraft on ground are ignored (technically, we could shoot at them.. but..)
    if (e->IsFlight() and not((Flight)e)->Moving())
        return 0;

    // Score their threat to us
    if (knowledge bitand FRIENDLY_DETECTED)
        enemy_threat_bonus++;

    if (knowledge bitand FRIENDLY_IN_RANGE)
        enemy_threat_bonus += 2;

    et = ((Unit)e)->GetCampTarget();

    // All units score vs enemy engaged with this unit
    if (et == this)
        score += e->GetAproxHitChance(omt, 0) / 5 * enemy_threat_bonus;

    // Bonus if we can shoot them
    if (knowledge bitand ENEMY_IN_RANGE)
        score += GetAproxHitChance(tmt, FloatToInt32(range / 2.0F)) / 5;

    // Added bonus for them attacking
    if (et and (tmt == Air or tmt == LowAir))
        score += GetAproxHitChance(tmt, 0) / 5 * enemy_threat_bonus;

    return score;
}

/* 2002-02-11 COMMENTED OUT BY S.G. TOO MANY CHANGES TO TRACK THEM ALL (LIKE FOR OTHER UNIT TYPES)
   int TaskForceClass::DetectVs (AircraftClass *ac, float *d, int *combat, int *spot)
   {
   int react,det = Detected(this,ac,d);
   CampEntity e;

   if ( not (det bitand REACTION_MASK))
   return 0;

   e = ac->GetCampaignObject();
   react = Reaction(e,det,*d);
   if (det bitand ENEMY_IN_RANGE and react)
 *combat = 1;
 if (det bitand FRIENDLY_DETECTED)
 {
 SetSpotted(e->GetTeam(),TheCampaign.CurrentTime);
 *spot = 1;
 }
 return react;
 }
 */

extern int CheckValidType(CampEntity u, CampEntity e);
extern int CanItIdentify(CampEntity us, CampEntity them, float d, int mt);

int TaskForceClass::DetectVs(AircraftClass *ac, float *d, int *combat,
                             int *spot)
{
    int react, det = Detected(this, ac, d);
    CampEntity e;

    e = ac->GetCampaignObject();

    // 2001-03-22 ADDED BY S.G. DETECTION DOESN'T INCLUDED SPOTTED, ONLY THAT THIS ENTITY DETECTED THE OTHER BY ITSELF.
    int detTmp = det;

    // Check type of entity before GCI is used
    if (CheckValidType(this, e))
        detTmp or_eq e->GetSpotted(GetTeam()) ? ENEMY_DETECTED : 0;

    // Check type of entity before GCI is used
    if (CheckValidType(e, this))
        detTmp or_eq GetSpotted(e->GetTeam()) ? FRIENDLY_DETECTED : 0;

    if (not(detTmp bitand REACTION_MASK))
        return 0;

    react = Reaction(e, detTmp, *d);

    if (det bitand ENEMY_IN_RANGE and react)
        *combat = 1;

    // Spotting will be set only if our enemy is aggregated or if he's an AWAC. SensorFusion or GroundClass::Exec will hanlde deaggregated vehicles.
    // I can't let SensorFusion handle the spotting for AWAC because this will put a too big toll on the CPU
    // e has to be a flight since it is derived from an aircraft class so less checks needs to be done here then against flights below
    if (det bitand FRIENDLY_DETECTED)
    {
        // Spotting will be set only if our enemy is aggregated or if he's an AWAC. SensorFusion or GroundClass::Exec will hanlde deaggregated vehicles.
        if ((e->IsAggregate() and CheckValidType(e, this)) or
            (e->IsFlight() and e->GetSType() == STYPE_UNIT_AWACS))
        {
            SetSpotted(
                e->GetTeam(), TheCampaign.CurrentTime,
                CanItIdentify(
                    this, e, *d,
                    e->GetMovementType())); // 2002-02-11 MODIFIED BY S.G. Added 'CanItIdentify' which query if the target can be identified
            *spot = 1;
        }
    }

    return react;
}

/* 2002-02-11 COMMENTED OUT BY S.G. TOO MANY CHANGES TO TRACK THEM ALL (LIKE FOR OTHER UNIT TYPES)
   int TaskForceClass::DetectVs (CampEntity e, float *d, int *combat, int *spot)
   {
   int react,det;

   det = Detected(this,e,d);
   if ( not (det bitand REACTION_MASK))
   return 0;
   react = Reaction(e,det,*d);
   if (det bitand ENEMY_DETECTED)
   e->SetSpotted(GetTeam(),TheCampaign.CurrentTime);
   if (det bitand ENEMY_IN_RANGE and react)
 *combat = 1;
 if (det bitand FRIENDLY_DETECTED)
 {
 SetSpotted(e->GetTeam(),TheCampaign.CurrentTime);
 *spot = 1;
 }

 return react;
 }

 */
int TaskForceClass::DetectVs(CampEntity e, float *d, int *combat, int *spot)
{
    int react, det;

    det = Detected(this, e, d);

    int detTmp = det;

    // Check type of entity before GCI is used
    if (CheckValidType(this, e))
        detTmp or_eq e->GetSpotted(GetTeam()) ? ENEMY_DETECTED : 0;

    // Check type of entity before GCI is used
    if (CheckValidType(e, this))
        detTmp or_eq GetSpotted(e->GetTeam()) ? FRIENDLY_DETECTED : 0;

    if (not(detTmp bitand REACTION_MASK))
        return 0;

    react = Reaction(e, detTmp, *d);

    // We'll spot our enemy if we're not broken
    if (det bitand ENEMY_DETECTED)
    {
        if (IsAggregate() and CheckValidType(this, e))
            e->SetSpotted(
                GetTeam(), TheCampaign.CurrentTime,
                (CanItIdentify(
                    this, e, *d,
                    e->GetMovementType()))); // 2002-02-11 MODIFIED BY S.G. Say 'identified if it has the hability to identify
    }

    if (det bitand ENEMY_IN_RANGE and react)
        *combat = 1;

    if (det bitand FRIENDLY_DETECTED)
    {
        // Spotting will be set only if our enemy is aggregated or if he's an AWAC. SensorFusion or GroundClass::Exec will hanlde deaggregated vehicles.
        if ((e->IsAggregate() and CheckValidType(e, this)) or
            (e->IsFlight() and e->GetSType() == STYPE_UNIT_AWACS))
        {
            SetSpotted(
                e->GetTeam(), TheCampaign.CurrentTime,
                1); // 2002-02-11 Modified by S.G. Ground units are always identified (doesn't change a thing)
            *spot = 1;
        }
    }

    return react;
}


int TaskForceClass::ChooseTactic(void)
{
    return NULL;
}

int TaskForceClass::CheckTactic(int tid)
{
    return 0;
}

CampaignTime TaskForceClass::GetMoveTime(void)
{
    if (last_move and TheCampaign.CurrentTime > last_move)
        return TheCampaign.CurrentTime - last_move;

    last_move = TheCampaign.CurrentTime;

    return 0;
}

void TaskForceClass::GetRealPosition(float *x, float *y, float *z)
{
    // This will use the last move time to determine the real x,y bitand z of the unit
    float movetime =
        (float)(SimLibElapsedTime - last_move) / VU_TICS_PER_SECOND;
    float speed;
    float heading;
    float dist;
    int h = GetNextMoveDirection();
    mlTrig sincos;

    if (h < 0 or h > 7 or SimLibElapsedTime < last_move)
    {
        *x = XPos();
        *y = YPos();
        *z = TheMap.GetMEA(XPos(), YPos());
        return;
    }

    speed = (float)GetUnitSpeed() * KPH_TO_FPS;
    dist = speed * movetime;
    heading = h * 45.0F * DTR;
    mlSinCos(&sincos, heading);
    *x = XPos() + dist * sincos.cos;
    *y = YPos() + dist * sincos.sin;
    *z = TheMap.GetMEA(XPos(), YPos());
}

// ===========================================
// Support Functions
// ===========================================

WayPoint ResetCurrentWP(TaskForce tf)
{
    WayPoint w;
    GridIndex x, y, ux, uy;

    w = tf->GetCurrentUnitWP();

    while (w and w->GetWPDepartureTime() < Camp_GetCurrentTime())
    {
        if (w->GetWPFlags()) // Make sure we actually get here, it's important
        {
            w->GetWPLocation(&x, &y);
            tf->GetLocation(&ux, &uy);

            if (DistSqu(x, y, ux, uy) > 2.0F)
                return w;

            if (DoWPAction(tf, w))
                return tf->GetCurrentUnitWP();
        }

        w = w->GetNextWP();
        tf->SetCurrentUnitWP(w);
    }

    return w;
}

// Unit within operation area, needs to take it's Waypoint's action
// This currently is only called if this waypoint has a flag set
WayPoint DoWPAction(TaskForce tf, WayPoint w)
{
    WayPoint cw;

    if (not w or not tf)
        return NULL;

    // Check Actions
    /* int action = w->GetWPAction();
     switch (action)
     {
     case WP_NOTHING:
     default:
     break;
     }
     */

    // Check Flags
    if (w->GetWPFlags() bitand WPF_REPEAT)
    {
        // Check if we've been here long enough
        if (Camp_GetCurrentTime() > w->GetWPDepartureTime())
        {
            // If so, go on to the next wp (adjust their times from now)
            tf->AdjustWayPoints();
        }
        else
        {
            // If not, restore previous WP and readjust times
            cw = w->GetPrevWP();
            tf->SetCurrentUnitWP(cw);
            tf->AdjustWayPoints();
            return cw;
        }
    }

    return NULL;
}

//MI added function for movement
int TaskForceClass::DetectOnMove(void)
{
    if (not Engaged() and not(GetUnitMoved() % 5))
        return 0;

    return ChooseTarget();
}

// JPO addtions
int TaskForceClass::CanShootWeapon(int wid)
{
    if (WeaponDataTable[wid].GuidanceFlags bitand WEAP_RADAR and
        missiles_flying > 1)
        return FALSE;

    // Check for radar guidance, and make adjustments if necessary
    if (not(WeaponDataTable[wid].GuidanceFlags bitand WEAP_RADAR) or
        GetRadarMode() == FEC_RADAR_GUIDE or
        GetRadarMode() == FEC_RADAR_SEARCH_100)
        return TRUE;

    return FALSE;
}

void TaskForceClass::ReturnToSearch(void)
{
    if (missiles_flying < 1 and IsEmitting())
    {
        radar_mode = search_mode;

        if (radar_mode == FEC_RADAR_OFF)
            SetEmitting(0);
    }
    else if (not IsEmitting())
        radar_mode = FEC_RADAR_OFF;
}

int TaskForceClass::StepRadar(
    int t, int d,
    float range) //me123 modifyed to take tracking/detection parameter
{
    int radMode = GetRadarMode();

    if (IsAggregate())
    {
        // Check if we still have any radar vehicles
        if (class_data->RadarVehicle == 255 or
            not GetNumVehicles(class_data->RadarVehicle))
            return FEC_RADAR_OFF;

        // Check if we're already in our fire state
        if (radMode == FEC_RADAR_GUIDE or radMode == FEC_RADAR_SEARCH_100)
            return radMode;

        // Check for switch over to guide
        if (radMode == FEC_RADAR_AQUIRE)
        {
            SetRadarMode(FEC_RADAR_GUIDE);
            return FEC_RADAR_GUIDE;
        }
        else
        {
            SetRadarMode(FEC_RADAR_AQUIRE);

            // KCK: Good operators could shoot before going to guide mode. Check skill and return TRUE
            if (GetRadarMode() == FEC_RADAR_AQUIRE and
                rand() % 100 < TeamInfo[GetOwner()]->airDefenseExperience -
                                   MINIMUM_EXP_TO_FIRE_PREGUIDE)
                SetRadarMode(FEC_RADAR_GUIDE);

            return GetRadarMode();
        }
    }

    assert(range);
    /*
       FEC_RADAR_OFF 0x00     // Radar always off
       FEC_RADAR_SEARCH_100 0x01     // Search Radar - 100 % of the time (always on)
       FEC_RADAR_SEARCH_1 0x02     // Search Sequence #1
       FEC_RADAR_SEARCH_2 0x03     // Search Sequence #2
       FEC_RADAR_SEARCH_3 0x04     // Search Sequence #3
       FEC_RADAR_AQUIRE 0x05     // Aquire Mode (looking for a target)
       FEC_RADAR_GUIDE 0x06     // Missile in flight. Death is imminent*/


    // Check if we still have any radar vehicles
    if (class_data->RadarVehicle == 255 or
        not GetNumVehicles(class_data->RadarVehicle))
        return FEC_RADAR_OFF;

    assert(radarDatFileTable not_eq NULL);
    RadarDataSet *radarData =
        &radarDatFileTable
            [((VehicleClassDataType *)Falcon4ClassTable
                  [class_data->VehicleType[class_data->RadarVehicle]]
                      .dataPtr)
                 ->RadarType];


    // Check if we're already in our fire state
    if (radMode == FEC_RADAR_SEARCH_100)
        return radMode;

    // Check for switch over to guide
    float skill =
        TeamInfo[GetOwner()]->airDefenseExperience / 30.0f * 1000; // from 1 - 3
    skill *= (float)radarData->Timeskillfactor;
    skill /= 100.0f;
    float timetosearch;
    float timetoaquire;

    if (not d and not t)
        SetRadarMode(search_mode);

    if (GetRadarMode() == FEC_RADAR_CHANGEMODE and
        search_mode >= FEC_RADAR_SEARCH_1)
        SetRadarMode(search_mode); // we are changing mode.. realy not off

    switch (GetRadarMode())
    {
    case FEC_RADAR_OFF:
        timetosearch = radarData->Timetosearch1 - skill;

        if (range <= radarData->Rangetosearch1 and not SEARCHtimer)
            SEARCHtimer = SimLibElapsedTime;
        else if (range >= radarData->Rangetosearch1 or
                 SimLibElapsedTime - SEARCHtimer > timetosearch + 6000.0f)
            SEARCHtimer = 0;

        if (range <= radarData->Rangetosearch1 and SEARCHtimer and
            SimLibElapsedTime - SEARCHtimer > timetosearch)
        {
            SEARCHtimer = SimLibElapsedTime;
            search_mode = FEC_RADAR_SEARCH_1;
            SetRadarMode(FEC_RADAR_SEARCH_1);
        }

        break;

    case FEC_RADAR_SEARCH_1:
        AQUIREtimer = SimLibElapsedTime;

        if (not SEARCHtimer)
            SEARCHtimer = SimLibElapsedTime;

        timetosearch = radarData->Timetosearch1 - skill;

        if (d and range <= radarData->Rangetosearch2 and
            SimLibElapsedTime - SEARCHtimer >= timetosearch)
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            search_mode = FEC_RADAR_SEARCH_2;
            SEARCHtimer = SimLibElapsedTime;
        }

        break;

    case FEC_RADAR_SEARCH_2:
        AQUIREtimer = SimLibElapsedTime;
        timetosearch = radarData->Timetosearch2 - skill;

        if (not SEARCHtimer)
            SEARCHtimer = SimLibElapsedTime;

        if (d and range <= radarData->Rangetosearch3 and
            SimLibElapsedTime - SEARCHtimer >= timetosearch)
        {
            search_mode = FEC_RADAR_SEARCH_3;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            SEARCHtimer = SimLibElapsedTime;
        }
        else if (not d) // no detection step search down
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            search_mode = FEC_RADAR_SEARCH_1;
            SEARCHtimer = SimLibElapsedTime;
        }

        break;

    case FEC_RADAR_SEARCH_3:
        AQUIREtimer = SimLibElapsedTime;
        timetosearch = radarData->Timetosearch3 - skill;

        if (not SEARCHtimer)
            SEARCHtimer = SimLibElapsedTime;

        // goto aquire ?
        if (d and range <= radarData->Rangetoacuire and
            SimLibElapsedTime - SEARCHtimer >= timetosearch)
        {
            search_mode = FEC_RADAR_AQUIRE;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            AQUIREtimer = SimLibElapsedTime;
        }
        else if (not d) //  no detection step search down
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            search_mode = FEC_RADAR_SEARCH_2;
            SEARCHtimer = SimLibElapsedTime;
        }

        break;

    case FEC_RADAR_AQUIRE:
        SEARCHtimer = 0;
        timetoaquire = radarData->Timetoacuire - skill;

        // only allow to be in aquire for the coast amount of time
        if (not t and not d and
            SimLibElapsedTime - AQUIREtimer >= (unsigned)radarData->Timetocoast)
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            search_mode = FEC_RADAR_SEARCH_3;
        }
        else if (t and range <= radarData->Rangetoguide and
                 SimLibElapsedTime - AQUIREtimer >= timetoaquire)
        {
            search_mode = FEC_RADAR_GUIDE;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            return FEC_RADAR_GUIDE;
        }

        break;

    case FEC_RADAR_GUIDE:
        AQUIREtimer = SimLibElapsedTime;
        search_mode = FEC_RADAR_AQUIRE;

        if (not t)
            SetRadarMode(FEC_RADAR_CHANGEMODE);

        break;
    }


    /* else if (SimLibElapsedTime - AQUIREtimer > timetoaquire)
     {
    // KCK: Good operators could shoot before going to guide mode. Check skill and return TRUE
    if (GetRadarMode() == FEC_RADAR_AQUIRE and rand()%100 < TeamInfo[GetOwner()]->airDefenseExperience - MINIMUM_EXP_TO_FIRE_PREGUIDE)
    {
    search_mode = FEC_RADAR_AQUIRE ;
    SetRadarMode(FEC_RADAR_GUIDE);
    }
    }
     */
    int out = GetRadarMode();

    if (out == FEC_RADAR_OFF)
        out = search_mode;

    return out;
}

int TaskForceClass::ChooseTarget(void)
{
    FalconEntity *artTarget, *react_against = NULL, *air_react_against = NULL;
    CampEntity e;
    float d, react_distance, air_react_distance;
    int react, best_reaction = 1, best_air_react = 1, combat, retval = 0,
               pass = 0, spot = 0, estr = 0, capture = 0, nomove = 0;
    int surf_combat = 0, air_combat = 0;
    int search_dist;
    Team who;

    if (IsChecked())
        return Engaged();

    who = GetTeam();
    react_distance = air_react_distance = 9999.0F;

#ifdef DEBUG
    DWORD timec = GetTickCount();
#endif

    // Special case for fire support
    if (Targeted())
        artTarget = GetTarget(); // Save our target
    else
        artTarget = NULL;

    SetEngaged(0);
    SetCombat(0);
    SetChecked();

    search_dist = GetDetectionRange(Air);

    if (search_dist < MAX_GROUND_SEARCH)
        search_dist = MAX_GROUND_SEARCH;

#ifdef VU_GRID_TREE_Y_MAJOR
    VuGridIterator detit(RealUnitProxList, YPos(), XPos(),
                         (BIG_SCALAR)GridToSim(search_dist));
#else
    VuGridIterator detit(RealUnitProxList, XPos(), YPos(),
                         (BIG_SCALAR)GridToSim(search_dist));
#endif
    //  CalculateSOJ(detit); 2002-02-19 REMOVED BY S.G. eFalcon 1.10 SOJ code removed

    e = (CampEntity)detit.GetFirst();

    while (e)
    {
        if (GetRoE(who, e->GetTeam(), ROE_GROUND_FIRE) == ROE_ALLOWED)
        {
            combat = 0;
            react = DetectVs(e, &d, &combat, &spot);

            if (not e->IsFlight() and react >= best_reaction and
                d < react_distance)
            {
                // React vs a ground/Naval target
                best_reaction = react;
                react_distance = d;
                react_against = e;
                SetEngaged(1);
                if (g_bNavalFixes)
                    surf_combat = combat;
                else
                    SetCombat(combat);
            }
            else if (e->IsFlight() and react >= best_air_react and
                     d < air_react_distance)
            {
                // React vs an air target -
                best_air_react = react;
                air_react_distance = d;
                air_react_against = e;

                if (not e->IsAggregate())
                {
                    // Pick a specific aircraft in the flight if it's deaggregated
                    CampEnterCriticalSection();

                    if (e->GetComponents())
                    {
                        VuListIterator cit(e->GetComponents());
                        FalconEntity *fe;
                        float rsq, brsq = FLT_MAX;

                        fe = (FalconEntity *)cit.GetFirst();

                        while (fe)
                        {
                            rsq =
                                DistSqu(XPos(), YPos(), fe->XPos(), fe->YPos());

                            if (rsq < brsq)
                            {
                                air_react_against = fe;
                                air_react_distance = (float)sqrt(rsq);
                                brsq = rsq;
                            }

                            fe = (FalconEntity *)cit.GetNext();
                        }
                    }

                    CampLeaveCriticalSection();
                }

                // Make sure our radar is on (if we have one)
                if (not IsEmitting() and class_data->RadarVehicle < 255 and
                    GetNumVehicles(class_data->RadarVehicle))
                    SetEmitting(1);

                SetEngaged(1);
                if (g_bNavalFixes)
                    air_combat = combat;
                else
                    SetCombat(combat);
            }
        }

        e = (CampEntity)detit.GetNext();
    }

    if (g_bNavalFixes and (surf_combat or air_combat))
        SetCombat(1);

    // NavalFixes: warships on NORD_BOMBARD with no enemy unit in range can shell
    // enemy coastal high-value objectives within weapon range (capped at 40 km).
    if (g_bNavalFixes and not react_against and orders == NORD_BOMBARD and
        GetUnitSupply() >= 30)
    {
        int bomRng = GetAproxWeaponRange(NoMove);
        if (bomRng > 40) bomRng = 40;
        if (bomRng >= 4)
        {
            GridIndex sx, sy, ox, oy;
            GetLocation(&sx, &sy);
            Objective bestObj = NULL;
            float bestScore = -1.0F;
            VuListIterator oit(AllObjList);
            for (Objective obj = GetFirstObjective(&oit); obj; obj = GetNextObjective(&oit))
            {
                if (GetRoE(who, obj->GetTeam(), ROE_NAVAL_BOMBARD) not_eq ROE_ALLOWED)
                    continue;
                if (obj->GetObjectiveStatus() <= 25)
                    continue;
                const int ot = obj->GetType();
                if (ot not_eq TYPE_PORT and ot not_eq TYPE_AIRBASE and
                    ot not_eq TYPE_DEPOT and ot not_eq TYPE_ARMYBASE and
                    ot not_eq TYPE_REFINERY and ot not_eq TYPE_FACTORY and
                    ot not_eq TYPE_RADAR and ot not_eq TYPE_SAM_SITE and
                    ot not_eq TYPE_POWERPLANT and ot not_eq TYPE_COM_CONTROL)
                    continue;
                obj->GetLocation(&ox, &oy);
                float od = Distance(sx, sy, ox, oy);
                if (od <= (float)bomRng)
                {
                    float sc = (float)obj->GetObjectiveStatus() - od;
                    if (ot == TYPE_PORT or ot == TYPE_AIRBASE or ot == TYPE_SAM_SITE)
                        sc += 40.0F;
                    if (sc > bestScore)
                    {
                        bestScore = sc;
                        bestObj = obj;
                    }
                }
            }
            if (bestObj)
            {
                react_against = bestObj;
                SetEngaged(1);
                SetCombat(1);
                gNavalFixDiag[who % 8][5]++;
            }
        }
    }

    SetOdds((GetTotalVehicles() * 10) / (estr + 10));

    if (not Parent() and best_reaction > 1)
        EngageParent(this, react_against);

    if (air_react_against)
    {
        SetAirTarget(air_react_against);
        retval = 1;
    }

    if (react_against)
    {
        SetTarget(react_against);
        SetTargeted(0);
        retval = 1;
    }
    else if (artTarget and
             (not artTarget->IsUnit() or ((Unit)artTarget)->Engaged()) and
             orders == (g_bNavalFixes ? NORD_BOMBARD : GORD_SUPPORT))
    {
        // Keep blowing away this target until the target gets out of range, disengages, or we get new orders
        // (Target will get reset after a null DoCombat result)
        SetTarget(artTarget);
        SetTargeted(1);
        SetEngaged(1);
        SetCombat(1);
        return -1; // We want to sit here and shoot until we can't any longer
    }

    if (nomove)
        return -1;

    return retval;
}
