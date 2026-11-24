#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include "cmpglobl.h"
#include "listadt.h"
#include "f4vu.h"
#include "vutypes.h"
#include "objectiv.h"
#include "strategy.h"
#include "unit.h"
#include "find.h"
#include "path.h"
#include "asearch.h"
#include "campaign.h"
#include "update.h"
#include "f4vu.h"
#include "camplist.h"
#include "gtm.h"
#include "team.h"
#include "gndunit.h"
#include "gtmobj.h"
#include "manager.h"
#include "msginc/navaltaskingmsg.h"
#include "falcsess.h"
#include "classtbl.h"
#include "navunit.h"
#include <vector>
#include <map>
#include <math.h>

//sfr: buffer chks
#include "invalidbufferexception.h"

#include "debuggr.h"

// ======================================================================
// NTM (Naval Tasking Manager) Build ground tasking orders for each team
// ======================================================================

// =====================
// Class Functions
// =====================

// constructors
NavalTaskingManagerClass::NavalTaskingManagerClass(ushort type, Team t)
    : CampManagerClass(type, t)
{
    flags = 0;
    // unitList = new FalconPrivateList(&AllNavalFilter);
    // unitList->Init();
    unitList = NULL;
    tod = 0;
    topPriority = 0;
    done = 0;
}

NavalTaskingManagerClass::NavalTaskingManagerClass(VU_BYTE **stream, long *rem)
    : CampManagerClass(stream, rem)
{
    memcpychk(&flags, stream, sizeof(short), rem);
    // unitList = new FalconPrivateList(&AllNavalFilter);
    // unitList->Init();
    unitList = NULL;
    tod = 0;
    topPriority = 0;
    done = 0;
}

NavalTaskingManagerClass::NavalTaskingManagerClass(FILE *file)
    : CampManagerClass(file)
{
    fread(&flags, sizeof(short), 1, file);
    // unitList = new FalconPrivateList(&AllNavalFilter);
    // unitList->Init();
    unitList = NULL;
    tod = 0;
    topPriority = 0;
    done = 0;
}

NavalTaskingManagerClass::~NavalTaskingManagerClass()
{
    if (unitList)
    {
        unitList->Unregister();
        delete unitList;
    }
}

int NavalTaskingManagerClass::SaveSize(void)
{
    return CampManagerClass::SaveSize() + sizeof(short);
}

int NavalTaskingManagerClass::Save(VU_BYTE **stream)
{
    CampManagerClass::Save(stream);
    memcpy(*stream, &flags, sizeof(short));
    *stream += sizeof(short);
    return NavalTaskingManagerClass::SaveSize();
}

int NavalTaskingManagerClass::Save(FILE *file)
{
    int retval = 0;

    if (not file)
        return 0;

    retval += CampManagerClass::Save(file);
    retval += fwrite(&flags, sizeof(short), 1, file);
    return retval;
}

int NavalTaskingManagerClass::Task(void)
{
    // Real maritime logistics spawner runs whenever NavalConvoys + NavalConvoyRespawnH are set
    NavalConvoyTick(owner);

    extern int g_nNavalTactics;
    if (g_nNavalTactics <= 0 or not TeamInfo[owner])
        return 0;

    // Gather friendly TaskForces and spotted hostile TaskForces once per cycle
    std::vector<TaskForce> friendlyShips;
    std::vector<TaskForce> enemyShips;
    {
        VuListIterator uit(AllRealList);
        for (Unit u = (Unit)uit.GetFirst(); u; u = (Unit)uit.GetNext())
        {
            if (not u->IsTaskForce() or u->IsDead())
                continue;
            if (u->GetTeam() == owner)
                friendlyShips.push_back((TaskForce)u);
            else if (GetRoE(owner, u->GetTeam(), ROE_NAVAL_FIRE) == ROE_ALLOWED and
                     u->GetSpotted(owner))
                enemyShips.push_back((TaskForce)u);
        }
    }

    if (friendlyShips.empty())
        return 0;

    // Collect hostile coastal-candidate objectives (status > 25) once per cycle
    struct BombCand {
        Objective obj;
        GridIndex x, y;
        int status;
        int bonus;
    };
    std::vector<BombCand> hostObjs;
    {
        VuListIterator oit(AllObjList);
        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            if (GetRoE(owner, o->GetTeam(), ROE_NAVAL_BOMBARD) not_eq ROE_ALLOWED)
                continue;
            int st = o->GetObjectiveStatus();
            if (st <= 25)
                continue;
            const int ot = o->GetType();
            if (ot not_eq TYPE_PORT and ot not_eq TYPE_AIRBASE and
                ot not_eq TYPE_DEPOT and ot not_eq TYPE_ARMYBASE and
                ot not_eq TYPE_REFINERY and ot not_eq TYPE_FACTORY and
                ot not_eq TYPE_RADAR and ot not_eq TYPE_SAM_SITE and
                ot not_eq TYPE_POWERPLANT and ot not_eq TYPE_COM_CONTROL)
                continue;
            BombCand bc;
            bc.obj = o;
            o->GetLocation(&bc.x, &bc.y);
            bc.status = st;
            bc.bonus = (ot == TYPE_PORT or ot == TYPE_AIRBASE or ot == TYPE_SAM_SITE) ? 45 : 0;
            hostObjs.push_back(bc);
        }
    }

    std::map<VU_ID, int> objAssigned;
    std::map<VU_ID, int> convoyEscorted;
    int tasked = 0;

    for (TaskForce tf : friendlyShips)
    {
        const int st = tf->GetSType();
        const int ord = tf->GetUnitOrders();

        // Respect support convoys and player-assigned stations
        if (st == STYPE_UNIT_SEA_TANKER or st == STYPE_UNIT_SEA_TRANSPORT or
            st == STYPE_UNIT_SEA_SUPPLY or ord == NORD_STATION)
            continue;

        // Low supply: release tactical order so NavalPlan() routes home to port
        if (tf->GetUnitSupply() < 30)
        {
            if (ord == NORD_ATTACK or ord == NORD_BOMBARD)
            {
                tf->SetUnitOrders(NORD_NONE);
                tf->DisposeWayPoints();
            }
            continue;
        }

        GridIndex sx, sy;
        tf->GetLocation(&sx, &sy);

        // Aircraft Carriers: evade nearby enemy combat warships, never charge the enemy
        if (st == STYPE_UNIT_CARRIER)
        {
            TaskForce threat = NULL;
            float bestD = 55.0F;
            for (TaskForce en : enemyShips)
            {
                const int est = en->GetSType();
                if (est == STYPE_UNIT_SEA_TANKER or est == STYPE_UNIT_SEA_TRANSPORT or
                    est == STYPE_UNIT_SEA_SUPPLY)
                    continue;
                GridIndex ex, ey;
                en->GetLocation(&ex, &ey);
                float d = Distance(sx, sy, ex, ey);
                if (d < bestD and d > 0.5F)
                {
                    bestD = d;
                    threat = en;
                }
            }
            if (threat)
            {
                GridIndex ex, ey, wx = 0, wy = 0;
                threat->GetLocation(&ex, &ey);
                float ux = (sx - ex) / bestD;
                float uy = (sy - ey) / bestD;
                GridIndex goalX = (GridIndex)(sx + ux * 50.0F);
                GridIndex goalY = (GridIndex)(sy + uy * 50.0F);
                if (goalX < 2) goalX = 2;
                if (goalY < 2) goalY = 2;
                if (goalX >= Map_Max_X - 2) goalX = (GridIndex)(Map_Max_X - 3);
                if (goalY >= Map_Max_Y - 2) goalY = (GridIndex)(Map_Max_Y - 3);
                if (NavalFindWaterNear(goalX, goalY, 1, 20, &wx, &wy) and
                    NavalOrderMove(tf, wx, wy, NORD_NONE))
                {
                    gNavalFixDiag[owner % 8][4]++;
                    tasked++;
                }
            }
            continue;
        }

        // Priority 1: Intercept spotted hostile TaskForce (SAG / ASuW)
        const float maxIntercept = (st == STYPE_UNIT_PATROL) ? 65.0F : 130.0F;
        TaskForce bestEn = NULL;
        float bestEnScore = -1e9F;
        float bestEnDist = 0.0F;

        for (TaskForce en : enemyShips)
        {
            GridIndex ex, ey;
            en->GetLocation(&ex, &ey);
            float d = Distance(sx, sy, ex, ey);
            if (d > maxIntercept)
                continue;
            const int est = en->GetSType();
            float val = 70.0F;
            if (est == STYPE_UNIT_CARRIER) val = 125.0F;
            else if (est == STYPE_UNIT_SEA_SUPPLY or est == STYPE_UNIT_SEA_TANKER or
                     est == STYPE_UNIT_SEA_TRANSPORT) val = 95.0F;
            else if (est == STYPE_UNIT_CRUISER or est == STYPE_UNIT_BATTLESHIP) val = 85.0F;
            else if (est == STYPE_UNIT_PATROL) val = 55.0F;

            float sc = val - d * 0.8F;
            if (sc > bestEnScore)
            {
                bestEnScore = sc;
                bestEn = en;
                bestEnDist = d;
            }
        }

        if (bestEn)
        {
            int weapRng = tf->GetAproxWeaponRange(Naval);
            if (weapRng < 8) weapRng = 8;
            if (weapRng > 25) weapRng = 25;

            if (bestEnDist <= (float)weapRng)
            {
                // Already in engagement range: hold NORD_ATTACK without thrashing waypoints
                tf->SetUnitOrders(NORD_ATTACK);
                tasked++;
                continue;
            }

            // If already en route on NORD_ATTACK with waypoints, don't re-plan every cycle unless idle
            if (ord == NORD_ATTACK and tf->GetCurrentUnitWP() not_eq NULL)
                continue;

            GridIndex ex, ey, wx = 0, wy = 0;
            bestEn->GetLocation(&ex, &ey);
            int minR = weapRng / 2;
            if (minR < 4) minR = 4;
            if (NavalFindWaterNear(ex, ey, minR, weapRng, &wx, &wy) and
                NavalOrderMove(tf, wx, wy, NORD_ATTACK))
            {
                gNavalFixDiag[owner % 8][2]++;
                tasked++;
                continue;
            }
        }

        // Priority 2: Shore bombardment / coastal blockade (Cruisers, Battleships, Destroyers, Frigates)
        if (st == STYPE_UNIT_CRUISER or st == STYPE_UNIT_BATTLESHIP or
            st == STYPE_UNIT_DESTROYER or st == STYPE_UNIT_FRIGATE)
        {
            int bomRng = tf->GetAproxWeaponRange(NoMove);
            if (bomRng > 35) bomRng = 35;

            if (bomRng >= 4 and not hostObjs.empty())
            {
                // If already holding NORD_BOMBARD and in range of an active >25% target, stay put
                if (ord == NORD_BOMBARD)
                {
                    if (tf->GetCurrentUnitWP() not_eq NULL)
                        continue;
                    bool hasLiveInRange = false;
                    for (const auto &bc : hostObjs)
                    {
                        if (Distance(sx, sy, bc.x, bc.y) <= (float)(bomRng + 4))
                        {
                            hasLiveInRange = true;
                            break;
                        }
                    }
                    if (hasLiveInRange)
                        continue;
                }

                // Pick top 3 candidate coastal objectives within 140 km (max 2 ships per objective)
                const int TOPK = 3;
                int bestIdx[TOPK] = {-1, -1, -1};
                float bestSc[TOPK] = {-1e9F, -1e9F, -1e9F};
                for (int idx = 0; idx < (int)hostObjs.size(); idx++)
                {
                    const auto &bc = hostObjs[idx];
                    if (objAssigned[bc.obj->Id()] >= 2)
                        continue;
                    float d = Distance(sx, sy, bc.x, bc.y);
                    if (d > 140.0F)
                        continue;
                    float sc = (float)(bc.status + bc.bonus) - d * 0.7F;
                    for (int k = 0; k < TOPK; k++)
                    {
                        if (sc > bestSc[k])
                        {
                            for (int m = TOPK - 1; m > k; m--)
                            {
                                bestSc[m] = bestSc[m - 1];
                                bestIdx[m] = bestIdx[m - 1];
                            }
                            bestSc[k] = sc;
                            bestIdx[k] = idx;
                            break;
                        }
                    }
                }

                bool ordered = false;
                for (int k = 0; k < TOPK and bestIdx[k] >= 0; k++)
                {
                    const auto &bc = hostObjs[bestIdx[k]];
                    GridIndex wx = 0, wy = 0;
                    int minR = (bomRng > 10) ? 6 : 3;
                    if (NavalFindWaterNear(bc.x, bc.y, minR, bomRng, &wx, &wy) and
                        NavalOrderMove(tf, wx, wy, NORD_BOMBARD))
                    {
                        objAssigned[bc.obj->Id()]++;
                        gNavalFixDiag[owner % 8][3]++;
                        tasked++;
                        ordered = true;
                        break;
                    }
                }
                if (ordered)
                    continue;
            }
        }

        // Priority 3: Escort a loaded friendly fuel/supply convoy (1 PATROL or FRIGATE per convoy)
        {
            extern bool g_bNavalConvoys;
            if (g_bNavalConvoys and
                (st == STYPE_UNIT_PATROL or st == STYPE_UNIT_FRIGATE))
            {
                TaskForce bestConvoy = NULL;
                float bestCD = 120.0F;
                for (TaskForce fr : friendlyShips)
                {
                    if (fr == tf or fr->GetUnitOrders() not_eq NORD_TRANSPORT)
                        continue;
                    const int fst = fr->GetSType();
                    if (fst not_eq STYPE_UNIT_SEA_TANKER and
                        fst not_eq STYPE_UNIT_SEA_SUPPLY and
                        fst not_eq STYPE_UNIT_SEA_TRANSPORT)
                        continue;
                    if (convoyEscorted[fr->Id()] >= 1)
                        continue;
                    GridIndex cx, cy;
                    fr->GetLocation(&cx, &cy);
                    float cd = Distance(sx, sy, cx, cy);
                    if (cd < bestCD)
                    {
                        bestCD = cd;
                        bestConvoy = fr;
                    }
                }
                if (bestConvoy)
                {
                    GridIndex cx, cy, wx = 0, wy = 0;
                    bestConvoy->GetLocation(&cx, &cy);
                    if (bestCD <= 12.0F or
                        (NavalFindWaterNear(cx, cy, 2, 10, &wx, &wy) and
                         NavalOrderMove(tf, wx, wy, NORD_NONE)))
                    {
                        convoyEscorted[bestConvoy->Id()]++;
                        tasked++;
                        continue;
                    }
                }
            }
        }

        // No active intercept or bombardment target left: release back to normal patrol
        if (ord == NORD_ATTACK or ord == NORD_BOMBARD)
            tf->SetUnitOrders(NORD_NONE);
    }

    return tasked;
}

void NavalTaskingManagerClass::DoCalculations(void)
{
    MissionRequestClass mis;
    Unit unit;
    int j;
    Objective o;
    extern bool g_bNavalConvoys;

    // Also tick convoy spawner here so NavalConvoys works even when NavalTactics == 0
    NavalConvoyTick(owner);

    // Target all naval units
    VuListIterator mit(AllRealList);
    unit = (Unit)mit.GetFirst();

    while (unit)
    {
        if (unit->IsTaskForce() and
            GetRoE(owner, unit->GetTeam(), ROE_NAVAL_FIRE) == ROE_ALLOWED)
        {
            mis.requesterID = FalconNullId;
            unit->GetLocation(&mis.tx, &mis.ty);
            mis.vs = unit->GetTeam();
            mis.who = owner;
            j = 30 + (rand() + unit->GetCampID()) % 60;
            mis.tot = Camp_GetCurrentTime() + j * CampaignMinutes;
            mis.tot_type = TYPE_NE;
            mis.targetID = unit->Id();
            mis.target_num = 255;
            mis.mission = AMIS_ASHIP;
            mis.roe_check = ROE_NAVAL_FIRE;
            mis.priority = 0;
            // Determine if they're active or static
            o = FindNearestObjective(mis.tx, mis.ty, NULL, 2);

            if (o and o->GetType() == TYPE_PORT)
            {
                if (unit->GetSType() == STYPE_UNIT_SEA_TANKER or
                    unit->GetSType() == STYPE_UNIT_SEA_TRANSPORT or
                    unit->GetSType() == STYPE_UNIT_SEA_SUPPLY)
                {
                    mis.context = enemyNavalForceUnloading;
                    if (g_bNavalConvoys)
                        mis.priority = 30;
                }
                else
                {
                    mis.context = enemyNavalForceStatic;
                }
            }
            else
            {
                mis.context = enemyNavalForceActive;
                // Prioritize loaded enemy fuel/supply convoys at sea for ASuW/TASMO interception
                if (g_bNavalConvoys and unit->GetUnitOrders() == NORD_TRANSPORT and
                    (unit->GetSType() == STYPE_UNIT_SEA_TANKER or
                     unit->GetSType() == STYPE_UNIT_SEA_SUPPLY or
                     unit->GetSType() == STYPE_UNIT_SEA_TRANSPORT))
                    mis.priority = 40;
            }

            mis.RequestMission();
        }

        unit = (Unit)mit.GetNext();
    }
}

// Sends a message to the NTM
void NavalTaskingManagerClass::SendNTMMessage(VU_ID from, short message,
                                              short data1, short data2,
                                              VU_ID data3)
{
    VuTargetEntity *target = (VuTargetEntity *)vuDatabase->Find(OwnerId());
    FalconNavalTaskingMessage *tontm =
        new FalconNavalTaskingMessage(Id(), target);

    if (this)
    {
        tontm->dataBlock.from = from;
        tontm->dataBlock.team = owner;
        tontm->dataBlock.messageType = message;
        tontm->dataBlock.data1 = data1;
        tontm->dataBlock.data2 = data2;
        tontm->dataBlock.enemy = data3;
        FalconSendMessage(tontm, TRUE);
    }
}

int NavalTaskingManagerClass::Handle(VuFullUpdateEvent *event)
{
    NavalTaskingManagerClass *tmpGTM =
        (NavalTaskingManagerClass *)(event->expandedData_.get());

    // Copy in new data
    memcpy(&flags, &tmpGTM->flags, sizeof(short));
    return (VuEntity::Handle(event));
}

// ==================
// Global functions
// ==================
