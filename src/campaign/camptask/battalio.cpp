#include <stdio.h>
#include <conio.h>
#include <stddef.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <math.h>
#include <intrin.h>
#include <vector>
#include "cmpglobl.h"
#include "campterr.h"

// CAMPSIM DIAGNOSTIC (defined with gOrderChangeHook below)
extern int gMoveDiag[][4];
class BattalionClass;
extern void (*gMoveFailHook)(BattalionClass *u, int why, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny);
#include "listadt.h"
#include "campcell.h"
#include "campterr.h"
#include "asearch.h"
#include "path.h"
#include "find.h"
#include "campaign.h"

// g_bGridPathPartial: moves taken on a partial grid path, per team (campsim MOVE line)
int gMovePartial[8] = {0};

// campsim diagnostic: battalion supply % used, per team: [0] moving, [1] firing at aircraft, [2] firing
// at ground/sea targets (unit.cpp CollectWeapons), [3] waiting to move (the "use supply when not moving" rule)
int gSupplyUse[8][4] = {{0}};
extern float gSupplyUseGround[]; // supply.cpp, g_bSupplySplitShares
// campsim diagnostic (SUPACCT), per battalion slot, supply % points: [0] moving, [1] waiting to move, [2] firing,
// [3] received as supply, [4] arriving supply diverted into the ammo pools (in % of the unit), [5] grid steps moved
float gSupAcct[MAX_CAMP_ENTITIES][7];

static inline void SupAcct(int id, int k, float v)
{
    if (id >= 0 and id < MAX_CAMP_ENTITIES)
        gSupAcct[id][k] += v;
}

// campsim research (fueltank=1, movefuel=N; off = stock): a wheeled or tracked battalion gets a fuel tank beside its supply. Every move
// burn event (21 steps, the one that costs supply) also empties the tank by N points; an empty tank stops the unit; the fuel pool refills
// the tank (not half a point of supply, as stock). gFuelDef is the percent of the tank used; diag per team: [0] points burned,
// [1] moves refused for want of fuel.
int g_nFuelTank = 0, g_nMoveFuel = 0;
extern int g_nArtSupport; // campsim artsupport= (defined with the ammo pools below)
void AmmoResetSlot(int id); // ammo pools: clear the per-slot state a new or loaded battalion must not inherit (below)
// fuelslow=AT:MIN (0 = off, the hard stop above): a tank under AT percent slows the battalion linearly, to MIN percent of its speed at empty,
// and an empty tank no longer refuses the move. fuelfight=PCT: the combat strength (AdjustForSupply) of an empty-tank unit falls to
// (100-PCT) percent, linearly with the tank under AT (0 = off).
int g_nFuelSlowAt = 0, g_nFuelMinSpeed = 20, g_nFuelFight = 0;
float gFuelDef[MAX_CAMP_ENTITIES];

// The factor (0..1) a tank at this deficit puts on speed, and (1 - factor) is the shortfall that fuelfight scales into strength.
static float FuelTankFactor(int id)
{
    if (g_nFuelSlowAt <= 0 or id < 0 or id >= MAX_CAMP_ENTITIES)
        return 1.0F;

    const float tank = 100.0F - gFuelDef[id];

    if (tank >= (float)g_nFuelSlowAt)
        return 1.0F;

    const float lo = (float)g_nFuelMinSpeed / 100.0F;
    return lo + (1.0F - lo) * (tank / (float)g_nFuelSlowAt);
}
int gFuelDiag[8][2] = {{0}};
float gFuelBurnTot[MAX_CAMP_ENTITIES]; // fuel points each battalion has burned in all (campsim reads the 24 h difference)

// Does this partial grid path end at least 2 km nearer (nx, ny) than (x, y)? Off -> always no.
static int PartialPathGetsCloser(BasePathClass *p, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny)
{
    extern bool g_bGridPathPartial;

    if (not g_bGridPathPartial or p->GetLength() <= 0)
        return 0;

    GridIndex ex = x, ey = y;

    for (int i = 0; i < p->GetLength(); i++)
    {
        int d = p->GetDirection(i);

        if (d < 0 or d >= 8)
            break;

        ex += dx[d];
        ey += dy[d];
    }

    float before = (float)DistSqu(x, y, nx, ny), after = (float)DistSqu(ex, ey, nx, ny);
    return sqrtf(after) + 2.0F <= sqrtf(before);
}
#include "manager.h"
#include "update.h"
#include "loadout.h"
#include "gndunit.h"
#include "team.h"
#include "battalion.h"
#include "debuggr.h"
#include "gtmobj.h"
#include "msginc/gndtaskingmsg.h"
#include "classtbl.h"
#include "aiinput.h"
#include "ptdata.h"
#include "graphics/include/tmap.h"
#include "camp2sim.h"
#include "falcsess.h"
#include "radar.h"

//include buffer check
#include "invalidbufferexception.h"

#include "graphics/include/drawpnt.h"
#include "graphics/include/tmap.h"

#include "camplib.h"

#define ROBIN_GDEBUG

// ============================================
// Externals
// ============================================

//extern VU_ID_NUMBER vuAssignmentId;
//extern VU_ID_NUMBER vuLowWrapNumber;
//extern VU_ID_NUMBER vuHighWrapNumber;
extern VU_ID_NUMBER lastNonVolatileId;
extern VU_ID_NUMBER lastLowVolitileId;
extern VU_ID_NUMBER lastVolatileId;

#ifdef CAMPTOOL
extern unsigned char SHOWSTATS;
#endif

#include "railnet.h" // Artscout - 2026: trains

#ifdef DEBUG
extern int gDumping;
extern char OrderStr[GORD_LAST][15];
extern int gCheckConstructFunction;

#include "campstr.h"
#define LOG_ERRORS
#endif

#ifdef ROBIN_DEBUG
extern char OrderStr[GORD_LAST][15];
extern uchar TrackingOn[MAX_CAMP_ENTITIES];
#endif

#ifdef DEBUG_TIMING
extern DWORD gAverageBattalionDetectionTime, gAverageBattalionMoveTime;
extern int gBattalionDetects, gBattalionMoves;
#endif

#ifdef CAMPTOOL
// Renaming tool stuff
extern VU_ID_NUMBER RenameTable[65536];
extern int gRenameIds;
#endif

extern int gCampDataVersion;

extern bool g_bOldSamActivity;

extern int GetArrivalSpeed(const UnitClass *u);
extern int FindUnitSupportRole(Unit u);
extern int PositionToSupportUnit(Battalion e);
extern bool g_bArtFollowFront; // F4Config.cpp; see ArtFollowObjective in gndunit.cpp
bool AdFollower(Unit u);       // gndunit.cpp: AdFollowFront
extern void FindVehiclePosition(SimInitDataClass *initData);

// ============================================
// Prototypes
// ============================================

extern FILE *save_log, *load_log;

extern int start_save_stream, start_load_stream;

// ==================================
// Some module globals - to save time
// ==================================

extern int haveWeaps;
extern int ourRange;
extern int ourObjDist;
extern int ourObjOwner;
extern int ourFrontDist;
extern int theirDomain;

// ==================================
// Formation offsets
// ==================================

#ifdef USE_FLANKS
char LeftFlankOffset[3][9][2] = {{{-1, -1},
                                  {-1, 0},
                                  {-1, 1},
                                  {0, 1},
                                  {1, 1},
                                  {1, 0},
                                  {1, -1},
                                  {0, -1},
                                  {0, 0}},
                                 {{-1, 1},
                                  {0, 1},
                                  {1, 1},
                                  {1, 0},
                                  {1, -1},
                                  {0, -1},
                                  {-1, -1},
                                  {-1, 0},
                                  {0, 0}},
                                 {{-1, 0},
                                  {-1, 1},
                                  {0, 1},
                                  {1, 1},
                                  {1, 0},
                                  {1, -1},
                                  {0, -1},
                                  {-1, -1},
                                  {0, 0}}};
char RightFlankOffset[3][9][2] = {{{1, -1},
                                   {0, -1},
                                   {-1, -1},
                                   {-1, 0},
                                   {-1, 1},
                                   {-1, 0},
                                   {1, 1},
                                   {1, 0},
                                   {0, 0}},
                                  {{1, -1},
                                   {0, -1},
                                   {-1, -1},
                                   {-1, 0},
                                   {-1, 1},
                                   {-1, 0},
                                   {1, 1},
                                   {1, 0},
                                   {0, 0}},
                                  {{1, 0},
                                   {1, -1},
                                   {0, -1},
                                   {-1, -1},
                                   {-1, 0},
                                   {-1, 1},
                                   {0, 1},
                                   {1, 1},
                                   {0, 0}}};
#endif

// =================================
// Smart heap pool stuff
// =================================

#ifdef USE_SH_POOLS
MEM_POOL BattalionClass::pool;
#endif

// ============================================
// Battalion class Functions
// ============================================

// KCK: ALL BATTALION CONSTRUCTION SHOULD USE THIS FUNCTION
BattalionClass *NewBattalion(int type, Unit parent)
{
    BattalionClass *new_battalion;
    /*VuEnterCriticalSection();
    lastVolatileId = vuAssignmentId;
    vuAssignmentId = lastNonVolatileId;
    vuLowWrapNumber = FIRST_NON_VOLATILE_VU_ID_NUMBER;
    vuHighWrapNumber = LAST_NON_VOLATILE_VU_ID_NUMBER;*/
    new_battalion = new BattalionClass(type, parent);
    /*lastNonVolatileId = vuAssignmentId;
    vuAssignmentId = lastVolatileId;
    vuLowWrapNumber = FIRST_VOLATILE_VU_ID_NUMBER;
    vuHighWrapNumber = LAST_VOLATILE_VU_ID_NUMBER;
    VuExitCriticalSection();*/
    return new_battalion;
}

// constructors
extern int g_nBattalionReinforceFix;

BattalionClass::BattalionClass(ushort type, Unit parent)
    : GroundUnitClass(type, GetIdFromNamespace(NonVolatileNS))
{
    InitLocalData(parent);
    AmmoResetSlot(GetCampID()); // a new unit can take a dead one's campaign slot: start with full pools
}

BattalionClass::BattalionClass(VU_BYTE **stream, long *rem)
    : GroundUnitClass(stream, rem)
{
    // InitLocalData(NULL) zeroes the release level the base class has just read from the save, so every
    // battalion arrived at the first reinforcement tick whatever hour its scenario gave it (6..96).
    short savedLevel = (short)GetUnitReinforcementLevel();
    InitLocalData(NULL);
    AmmoResetSlot(GetCampID()); // full until AmmoLoadPools (after the units load) restores what the save recorded

    if (g_nBattalionReinforceFix)
        SetReinforcement(savedLevel);

    memcpychk(&last_move, stream, sizeof(CampaignTime), rem);
    memcpychk(&last_combat, stream, sizeof(CampaignTime), rem);
    memcpychk(&parent_id, stream, sizeof(VU_ID), rem);
    memcpychk(&last_obj, stream, sizeof(VU_ID), rem);
#ifdef USE_FLANKS
    memcpychk(&lfx, stream, sizeof(GridIndex), rem);
    memcpychk(&lfy, stream, sizeof(GridIndex), rem);
    memcpychk(&rfx, stream, sizeof(GridIndex), rem);
    memcpychk(&rfy, stream, sizeof(GridIndex), rem);
#endif
    memcpychk(&supply, stream, sizeof(Percentage), rem);
    memcpychk(&fatigue, stream, sizeof(Percentage), rem);
    memcpychk(&morale, stream, sizeof(Percentage), rem);

    memcpychk(&heading, stream, sizeof(uchar), rem);
    memcpychk(&final_heading, stream, sizeof(uchar), rem);

    if (gCampDataVersion < 15)
    {
        uchar dummy;
        memcpychk(&dummy, stream, sizeof(uchar), rem);
    }

    memcpychk(&position, stream, sizeof(uchar), rem);
    fullstrength = 0;

    dirty_battalion = 0;
#ifdef DEBUG
#ifdef USE_FLANKS
    // Flank sanity check
    GridIndex x, y;
    CampBaseClass::GetLocation(&x, &y);

    if (rfx - x > 5 or rfx - x < -5) // 5 km for right flank
        rfx = x;

    if (rfy = y > 5 or rfy - y < -5)
        rfy = y;

    if (lfx - x > 2 or
        lfx - x < -2) // Only 2 for left - since we don't use this for column
        lfx = x;

    if (lfy = y > 2 or lfy - y < -2)
        lfy = y;

#endif
#endif

    deag_data = NULL;

    // KCK Temporary
    if (last_move > Camp_GetCurrentTime())
    {
        last_move = Camp_GetCurrentTime();
    }

    if (GetLastCheck() > Camp_GetCurrentTime())
    {
        SetLastCheck(Camp_GetCurrentTime());
    }

    if (last_combat > Camp_GetCurrentTime())
    {
        last_combat = Camp_GetCurrentTime();
    }

    // KCK: Move this to somewhere load-only
    // We need to add this battalion's vehicles to its primary objective's assigned rating,
    // so we keep our scoring system valid after a load.
    POData pd;
    Objective o;
    o = UnitClass::GetUnitPrimaryObj();

    if (o)
    {
        if (pd = GetPOData(o))
        {
            pd->ground_assigned[GetTeam()] += GetTotalVehicles();
        }
    }


    air_target = FalconNullId;
    search_mode = FEC_RADAR_OFF;
    step_search_mode =
        FEC_RADAR_OFF; // 2002-03-22 ADDED BY S.G. Our radar step search mode var needs to be set as well
    radar_mode = FEC_RADAR_OFF; // JPO init
    missiles_flying = 0;
    SEARCHtimer = 0;
    AQUIREtimer = 0;

    //sfr: path stuff
    // path is not serialized, so we must construct it here
    short x, y, nx, ny;
    GetLocation(&x, &y);
    GetUnitDestination(&nx, &ny);

    if ((x not_eq nx) and (y not_eq ny))
    {
        GetUnitGridPath(path, x, y, nx, ny);
        SetMoving(1);
    }
}

BattalionClass::~BattalionClass(void)
{
    if (IsAwake())
    {
        Sleep();
    }

    if (deag_data)
    {
        delete deag_data;
        deag_data = NULL;
    }

    if (path not_eq NULL)
    {
        delete path;
        path = NULL;
    }
}

void BattalionClass::InitData()
{
    GroundUnitClass::InitData();
    InitLocalData(GetUnitParent());
}

void BattalionClass::InitLocalData(Unit parent)
{
#ifdef USE_FLANKS
    lfx = lfy = rfx = rfy =
        0; // KCK hack.. should be set to starting location (which is unknown here)
#endif
    supply = 100;
    last_move = 0;
    last_combat = 0;
    SetSpottedTime(0);
    fatigue = 0;
    morale = 100;
    // element = 0;
    position = 0;
    fullstrength = 0;
    // Marco Edit - originally wasn't set
    SetRadarMode(FEC_RADAR_OFF);
    // End Marco Edit

    if (parent)
    {
        SetReinforcement(parent->GetReinforcement());
        // Inherit parent's inactive status;
        SetUnitFlags(parent->GetUnitFlags() bitand U_INACTIVE);
    }
    else
    {
        SetReinforcement(0);
    }

    dirty_battalion = 0;
    last_obj = FalconNullId;
    heading = final_heading = North;
    deag_data = NULL;

    if (parent)
    {
        SetUnitParent(parent);
        parent->AddUnitChild(this);
        SetParent(0);
    }
    else
    {
        parent_id = FalconNullId;
        SetParent(1);
    }

    air_target = FalconNullId;
    search_mode = FEC_RADAR_OFF;
    step_search_mode =
        FEC_RADAR_OFF; // 2002-03-22 ADDED BY S.G. Our radar step search mode var needs to be set as well
    radar_mode = FEC_RADAR_OFF; // jpo init
    missiles_flying = 0;
    SEARCHtimer = 0;
    AQUIREtimer = 0;
    //sfr: path
    path = new SmallPathClass();
}


int BattalionClass::SaveSize(void)
{
    return GroundUnitClass::SaveSize() + sizeof(CampaignTime) +
           sizeof(CampaignTime) + sizeof(VU_ID) + sizeof(VU_ID)
#ifdef USE_FLANKS
           + sizeof(GridIndex) + sizeof(GridIndex) + sizeof(GridIndex) +
           sizeof(GridIndex)
#endif
           + sizeof(Percentage) + sizeof(Percentage) +
           sizeof(Percentage)
           //sfr: added path
           //+ path->SaveSize();
           + sizeof(uchar) + sizeof(uchar) + sizeof(uchar);
}

////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////

int BattalionClass::Save(VU_BYTE **stream)
{
    GroundUnitClass::Save(stream);

    if (save_log)
    {
        fprintf(save_log, "%08x BattalionClass ", *stream - start_save_stream);
        fflush(save_log);
    }

    memcpy(*stream, &last_move, sizeof(CampaignTime));
    *stream += sizeof(CampaignTime);
    memcpy(*stream, &last_combat, sizeof(CampaignTime));
    *stream += sizeof(CampaignTime);
#ifdef CAMPTOOL

    if (gRenameIds)
        parent_id.num_ = RenameTable[parent_id.num_];

#endif
    memcpy(*stream, &parent_id, sizeof(VU_ID));
    *stream += sizeof(VU_ID);
#ifdef CAMPTOOL

    if (gRenameIds)
        last_obj.num_ = RenameTable[last_obj.num_];

#endif
    memcpy(*stream, &last_obj, sizeof(VU_ID));
    *stream += sizeof(VU_ID);
#ifdef USE_FLANKS
    memcpy(*stream, &lfx, sizeof(GridIndex));
    *stream += sizeof(GridIndex);
    memcpy(*stream, &lfy, sizeof(GridIndex));
    *stream += sizeof(GridIndex);
    memcpy(*stream, &rfx, sizeof(GridIndex));
    *stream += sizeof(GridIndex);
    memcpy(*stream, &rfy, sizeof(GridIndex));
    *stream += sizeof(GridIndex);
#endif
    memcpy(*stream, &supply, sizeof(Percentage));
    *stream += sizeof(Percentage);
    memcpy(*stream, &fatigue, sizeof(Percentage));
    *stream += sizeof(Percentage);
    memcpy(*stream, &morale, sizeof(Percentage));
    *stream += sizeof(Percentage);
    // sfr: added path
    // path->Save(stream);
    // memcpy(*stream, &pathHist, sizeof(pathtype)); *stream += sizeof(pathtype);
    memcpy(*stream, &heading, sizeof(uchar));
    *stream += sizeof(uchar);
    memcpy(*stream, &final_heading, sizeof(uchar));
    *stream += sizeof(uchar);
    // memcpy(*stream, &element, sizeof(uchar)); *stream += sizeof(uchar);
    memcpy(*stream, &position, sizeof(uchar));
    *stream += sizeof(uchar);
    return SaveSize();
}

////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////

// event handlers
int BattalionClass::Handle(VuFullUpdateEvent *event)
{
    // copy data from temp entity to current entity
    BattalionClass *tmp_ent = (BattalionClass *)(event->expandedData_.get());

    last_move = tmp_ent->last_move;
    last_combat = tmp_ent->last_combat;
#ifdef USE_FLANKS
    lfx = tmp_ent->lfx;
    lfy = tmp_ent->lfy;
    rfx = tmp_ent->rfx;
    rfy = tmp_ent->rfy;
#endif
    supply = tmp_ent->supply;
    fatigue = tmp_ent->fatigue;
    morale = tmp_ent->morale;
    heading = tmp_ent->heading;
    final_heading = tmp_ent->final_heading;
    // element = tmp_ent->element;
    position = tmp_ent->position;
    return (GroundUnitClass::Handle(event));
}

// campsim experiment (neutralnouse=1, off = stock): a battalion of a team that is at war with nobody uses no supply. Stock: China, neutral until its
// join event and fed by no pool, burns supply moving and idling from the first hour (campsim: 100% -> 26% by hour 60 at use x2), so it joins the war
// under half supply and is tasked as reserve only until the North's pool has refilled it, about 30 hours later.
bool g_bNeutralNoUse = false;

// campsim experiment (neutralhold=1, off = stock): a battalion of a team that is at war with nobody stays where it is. Stock: neutral China's own
// tasking, with no front to measure from, hands out reserve orders on its inland secondaries -- campsim: 79 of 86 battalions staged on the Yalu
// were 100+ km back inland by hour 24, so every staging was undone before China joined.
bool g_bNeutralHold = false;

static bool TeamAtWarWithAnyone(int team)
{
    for (int i = 0; i < NUM_TEAMS; i++)
        if (i not_eq team and TeamInfo[i] and GetTTRelations(team, i) == War)
            return true;

    return false;
}

// Nearest objective a unit with no task of its own could act on: an enemy one it may capture (80 km),
// else one of ours it may defend (40 km). Only called for a unit that would otherwise sit still forever.
// Nearest friendly objective on the front line that a unit could move to and hold, for g_bRearToFront.
static Objective NearestFrontObjective(Team team, GridIndex x, GridIndex y)
{
    GroundTaskingManagerClass *gtm = (TeamInfo[team]) ? TeamInfo[team]->gtm : NULL;

    if (not gtm)
        return NULL;

    Objective best = NULL;
    float bestD = 1.0e9F;
    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (o->GetTeam() != team or not gtm->IsValidObjective(GORD_SECURE, o))
            continue;

        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);
        const float d = (float)DistSqu(x, y, ox, oy);

        if (d < bestD)
        {
            bestD = d;
            best = o;
        }
    }

    return best;
}


static Objective SelfTaskObjective(Team team, GridIndex x, GridIndex y, MoveType mt, Objective skip)
{
    GroundTaskingManagerClass *gtm = (TeamInfo[team]) ? TeamInfo[team]->gtm : NULL;

    if (not gtm or mt == NoMove)
        return NULL;

    Objective bestEnemy = NULL, bestOwn = NULL;
    float enemyD = 1.0e9F, ownD = 1.0e9F;
    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (o == skip)
            continue;

        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);

        // A cell this unit cannot enter (a port or island across water) is no target at all: the ground
        // path search rejects it, so the unit would sit with an order it can never execute.
        if (GetMovementCost(ox, oy, mt, PATH_ROADOK, Here) > MAX_COST)
            continue;

        if (GroundSeparated(x, y, ox, oy)) // g_bLandPieces
            continue;

        const float d = (float)DistSqu(x, y, ox, oy);

        if (o->GetTeam() != team)
        {
            if (d < 6400.0F and d < enemyD and gtm->IsValidObjective(GORD_CAPTURE, o))
            {
                enemyD = d;
                bestEnemy = o;
            }
        }
        else if (d < 1600.0F and d < ownD and gtm->IsValidObjective(GORD_DEFEND, o))
        {
            ownD = d;
            bestOwn = o;
        }
    }

    return bestEnemy ? bestEnemy : bestOwn;
}


static bool FuelTankUnit(BattalionClass *b)
{
    const int id = b->GetCampID();
    return g_nFuelTank and id >= 0 and id < MAX_CAMP_ENTITIES and not b->IsTrain() and
           (b->GetMovementType() == Wheeled or b->GetMovementType() == Tracked);
}

int BattalionClass::MoveUnit(CampaignTime time)
{
    GridIndex x, y, nx, ny;
    int moving = 1;
    CampaignHeading h;
    PathClass temp_path;
    WayPoint pw = NULL, w = NULL;
    Objective lo = NULL;

#ifdef DEBUG_TIMING
    DWORD timec = GetTickCount();
#endif

    haveWeaps = -1;

    // Artscout - 2026: a train runs on its rail route, not where the ground planner would send
    // it (railnet.cpp). It has no objective to hold and must not go looking for one.
    if (IsTrain())
    {
        return RailMoveTrain(this);
    }

    // Artscout - 2026: a battalion riding a troop train goes where its train goes (railnet.cpp).
    {
        int ret;

        if (RailMoveRider(this, &ret))
            return ret;
    }

    if (g_bNeutralHold and not TeamAtWarWithAnyone(GetTeam()))
    {
        SetMoving(0);
        SetLastCheck(GetLastCheck() + CampaignMinutes);
        return 0;
    }

    // Check if we have a valid objective
    lo = GetUnitObjective();

    // Artscout - 2026 (g_bLandPieces): an objective on another island or peninsula is no objective for a unit
    // that must walk there -- it was handed out while the unit stood on a water cell, or by a stock
    // nearest-objective shortcut -- and the grid path from it fails every tick. Treat it as none; the unit
    // then falls back to a reachable objective, or sits.
    if (lo and g_bLandPieces and GetDomain() == DOMAIN_LAND and not Cargo() and GetOrders() != GORD_ASSAULT and
        GetOrders() != GORD_AIRBORNE and GetOrders() != GORD_COMMANDO and GetUnitTactic() != GTACTIC_MOVE_AIRBORNE and
        GetUnitTactic() != GTACTIC_MOVE_MARINE)
    {
        GridIndex lx, ly, lox, loy;
        GetLocation(&lx, &ly);
        lo->GetLocation(&lox, &loy);

        if (GroundSeparated(lx, ly, lox, loy))
            lo = NULL;
    }

    // A reserve battalion far behind the front: send it to the front instead of a local holding post.
    {
        extern bool g_bRearToFront;

        if (g_bRearToFront and lo and GetOrders() == GORD_RESERVE and not Broken() and
            GetUnitSupply() >= 50 and (TheCampaign.CurrentTime % CampaignHours) == 0)
        {
            GridIndex rx, ry;
            GetLocation(&rx, &ry);

            if (DistanceToFront(rx, ry) > 60.0F)
            {
                extern int GroundReachable(Unit u, Objective o);
                Objective front = NearestFrontObjective(GetTeam(), rx, ry);

                if (front and GroundReachable(this, front))
                {
                    SetUnitOrders(GORD_SECURE, front->Id());
                    lo = front;
                }
            }
        }
    }

    // An assault or airborne order with no lift: march instead (see g_bGroundAssault above).
    {
        extern bool g_bGroundAssault;

        if (g_bGroundAssault and lo and not Cargo() and lo->GetTeam() != GetTeam() and
            (GetOrders() == GORD_ASSAULT or GetOrders() == GORD_AIRBORNE))
            SetUnitOrders(GORD_CAPTURE, lo->Id());
    }

    // Artscout - 2026 (g_bReserveHold, off = stock): a RESERVE objective is only "valid" if it is a secondary
    // objective, but the fall-back below (FindRetreatPath, 3 links back) lands on a road, junction or bridge
    // ~90% of the time -- invalid again, so the unit fell back again on its next check, and the GTM sent it
    // forward again next cycle. campsim CHURN, ROK day 1: 1843 such hops (~7 per battalion, 11 km each),
    // half of all order changes; driving costs 2% supply per 21 km, which is what emptied rear reserves.
    // With the switch, a reserve unit on one of our objectives away from the front stays put, and a
    // fall-back that lands on a non-secondary objective moves up to its secondary parent.
    extern bool g_bReserveHold;
    const bool holdReserve = g_bReserveHold and lo and GetOrders() == GORD_RESERVE and
                             lo->GetTeam() == GetTeam() and not lo->IsNearfront();

    // Artscout - 2026 (g_bReserveNoPullback, off = stock): a capture order turns invalid the moment its target
    // is ours -- usually because a neighbour took it first -- and stock then fell back 3 links as RESERVE: the
    // winning unit drove ~49 km BACK (campsim CHURN, ROK: CAP -> RES by MoveUnit ~300 a day, the largest
    // pull-back source). A healthy unit whose objective is ours now holds it until the GTM re-tasks it.
    extern bool g_bReserveNoPullback;
    const bool holdWon = g_bReserveNoPullback and lo and lo->GetTeam() == GetTeam() and not Broken() and
                         GetUnitSupply() >= 50;

    // (a player-held unit keeps the objective the player chose even if the GTM would not)
    // Artscout - 2026 (g_bKeepCaptureOrder, on): a unit already executing a capture order keeps it
    // while the objective is still the enemy's. Without this the order is re-checked every tick and
    // dropped as soon as the objective stops being "near front" -- a hop-count flag that flips as
    // neighbouring objectives change hands -- so on a narrow front the unit is re-tasked before it
    // arrives: Taiwan save1 (with a bridgehead at Xiamen) issued 4,242 capture orders for 49
    // objectives taken, 3,985 of them lasting under an hour, and only 3 battalions ever held one.
    extern bool g_bKeepCaptureOrder;
    const bool keepCapture = g_bKeepCaptureOrder and lo and GetOrders() == GORD_CAPTURE and
                             lo->GetTeam() != GetTeam() and not Broken() and
                             GetUnitSupply() >= 20;

    if (not lo or
        (Parent() and not PlayerHeld() and not holdReserve and not holdWon and not keepCapture and
         (FalconLocalGame->GetGameType() == game_Campaign) and
         not TeamInfo[GetTeam()]->gtm->IsValidObjective(GetOrders(), lo)))
    {
        if (Parent())
        {
            lo = FindRetreatPath(this, 3, 0);

            if (g_bReserveHold and lo and not lo->IsSecondary())
            {
                Objective so = lo->GetObjectiveParent();

                extern int GroundReachable(Unit u, Objective o);

                if (so and TeamInfo[GetTeam()]->gtm->IsValidObjective(GORD_RESERVE, so) and GroundReachable(this, so))
                    lo = so;
            }
        }

        if (lo)
        {
            SetUnitOrders(GORD_RESERVE, lo->Id());
        }
        else
        {
            extern bool g_bSelfTask;
            GridIndex sx, sy;
            GetLocation(&sx, &sy);
            Objective st = (g_bSelfTask and (TheCampaign.CurrentTime % CampaignHours) == 0)
                           ? SelfTaskObjective(GetTeam(), sx, sy, GetMovementType(), NULL) : NULL;

            if (st)
            {
                SetUnitOrders(st->GetTeam() == GetTeam() ? GORD_DEFEND : GORD_CAPTURE, st->Id());
            }
            else
            {
#ifdef ROBIN_DEBUG
                MonoPrint(
                    "Error: Battalion %d not assigned - vegitating instead.\n",
                    GetCampID());
#endif
                SetLastCheck(GetLastCheck() + CampaignMinutes);
                return 0;
            }
        }
    }

    // An objective the unit cannot enter -- a port or an island across water -- is a target it can never
    // take, and with no lift it is a battalion parked for the war (save1: the USMC assault battalions and
    // every Air Assault battalion, 0 km in ten days, their capture order pointing across the strait).
    {
        extern bool g_bSelfTask;
        const MoveType mt = GetMovementType();

        // The scan below walks every objective, so only try it at the top of an hour: doing it every
        // tick made a ten-day Korea run five times slower for no benefit.
        if (g_bSelfTask and lo and not Cargo() and mt != NoMove and
            (TheCampaign.CurrentTime % CampaignHours) == 0)
        {
            GridIndex ox, oy, ux, uy;
            lo->GetLocation(&ox, &oy);

            if (GetMovementCost(ox, oy, mt, PATH_ROADOK, Here) > MAX_COST)
            {
                GetLocation(&ux, &uy);
                Objective alt = SelfTaskObjective(GetTeam(), ux, uy, mt, lo);

                if (alt)
                {
                    SetUnitOrders(alt->GetTeam() == GetTeam() ? GORD_DEFEND : GORD_CAPTURE, alt->Id());
                    lo = alt;
                }
            }
        }
    }

    // A battalion with no tactic never gets a destination: give it the one that matches its order.
    {
        extern bool g_bDefaultTactic;

        if (g_bDefaultTactic and GetUnitTactic() == 0)
        {
            switch (GetOrders())
            {
            case GORD_CAPTURE:
            case GORD_SECURE:
            case GORD_RECON:
                SetUnitTactic(GTACTIC_MOVE_COLUMN);
                break;

            case GORD_DEFEND:
                SetUnitTactic(GTACTIC_DEFEND);
                break;

            default:
                break;
            }
        }
    }

    GetLocation(&x, &y);

    // A unit on a cell it cannot enter can never start a path -- see g_bUnstickWater.
    {
        extern bool g_bUnstickWater;
        const MoveType ut = GetMovementType();

        if (g_bUnstickWater and ut != NoMove and
            GetMovementCost(x, y, ut, PATH_ROADOK, Here) > MAX_COST)
        {
            bool done = false;

            for (int r = 1; r <= 3 and not done; r++)
                for (int iy = -r; iy <= r and not done; iy++)
                    for (int ix = -r; ix <= r and not done; ix++)
                        if ((abs(ix) == r or abs(iy) == r) and
                            GetMovementCost((GridIndex)(x + ix), (GridIndex)(y + iy), ut, PATH_ROADOK, Here) <= MAX_COST)
                        {
                            SetLocation((GridIndex)(x + ix), (GridIndex)(y + iy));
                            GetLocation(&x, &y);
                            SetMoving(0);
                            done = true;
                        }
        }
    }

    // VP_changes for tracing DB
    /*
       FILE* deb = fopen("c:/traceA10/dbrain.txt", "a");
       fprintf(deb, "BattalionClass MoveUnit x=%f y=%f \n", x, y );
       fclose(deb);
       */

    // Check if we're being transported
    ShiAssert(not Cargo());

    // Check to make sure our orders and tactics are still valid.
    ChooseTactic();

    // Make some adjustments for certain tactics
    if (GetUnitTactic() == GTACTIC_DELAY_FALLBACK)
    {
        // Keep falling back 1 km until our tactic changes
        lo = FindRetreatPath(this, 1, 0);

        if (not lo)
        {
            // This unit is cut off.
            CheckForSurrender();
        }
        else
        {
            GetLocation(&x, &y);
            lo->GetLocation(&nx, &ny);
            GetUnitGridPath(&temp_path, x, y, nx, ny);
            h = GetNextMoveDirection();
            x += dx[h];
            y += dy[h];
            SetUnitDestination(x, y);
            SetTempDest(1);
        }
    }
    else if (((g_bArtFollowFront and GetUnitNormalRole() == GRO_FIRESUPPORT and not GetUnitParent()) or AdFollower(this)) and
             not Broken() and not Retreating() and not PlayerHeld() and GetUnitSupply() > 30 and // stock "has weapons" (CheckTactic)
             not(Engaged() and GetTarget()))
    {
        // ArtFollowFront: a gun with no brigade moves into range of the nearest friendly attack or defence
        // (PositionToSupportUnit); one that is shooting stays put. Nothing to follow: stock behaviour.
        GridIndex ox, oy, nx2, ny2;
        GetUnitDestination(&ox, &oy);

        if (PositionToSupportUnit(this) == 1)
        {
            GetUnitDestination(&nx2, &ny2);

            // a new destination: the route to the old one is stale (5 km slack: the unit we follow moves every tick)
            if (Distance(ox, oy, nx2, ny2) > 5.0F)
            {
                ClearUnitPath();
                DisposeWayPoints();
            }
        }
    }
    else if (GetUnitTactic() == GTACTIC_SUPPORT_UNIT)
    {
        if (Ordered() and PositionToSupportUnit(this) < 1)
        {
            SetUnitOrders(GORD_RESERVE, GetUnitObjectiveID());
            return 0;
        }
    }
    else if (GetUnitTactic() == GTACTIC_MOVE_BRIGADE_COLUMN and
             GetUnitElement() and not PlayerHeld())
    {
        // We want to follow the previous battalion, unless we're closer to our destination in which
        // case we hang out off the road and wait for the other unit to pass
        Unit u = NULL, brig;
        GridIndex px, py;
        brig = GetUnitParent();

        if (brig)
        {
            u = brig->GetPrevUnitElement(this);
        }

        if (u and (u not_eq this) and
            (u->GetUnitTactic() == GTACTIC_MOVE_BRIGADE_COLUMN))
        {
            pw = u->GetCurrentUnitWP();

            if (pw)
                pw->GetWPLocation(&px, &py);
            else
                u->GetLocation(&px, &py);

            // Artscout - 2026 (g_bWaterObjectiveFix): the element ahead may be passing a port or bridge, whose
            // cell is water; the grid search rejects an impassable destination, so the follower failed the path
            // every tick (campsim MOVE: 1 km "no grid path" for China's landing brigade at Taichung's port).
            // Follow it to the nearest cell we can enter.
            {
                extern bool g_bWaterObjectiveFix;
                const MoveType fmt = GetMovementType();

                if (g_bWaterObjectiveFix and fmt not_eq NoMove and
                    GetMovementCost(px, py, fmt, PATH_ROADOK, Here) > MAX_COST)
                {
                    GridIndex bx = px, by = py;
                    int found = 0;

                    for (int r = 1; r <= 3 and not found; r++)
                        for (int iy = -r; iy <= r and not found; iy++)
                            for (int ix = -r; ix <= r and not found; ix++)
                                if ((abs(ix) == r or abs(iy) == r) and
                                    GetMovementCost(px + ix, py + iy, fmt, PATH_ROADOK, Here) <= MAX_COST)
                                    bx = px + ix, by = py + iy, found = 1;

                    px = bx;
                    py = by;
                }
            }

            // Follow our previous element (temporarily)
            SetUnitDestination(px, py);
            SetTempDest(1);
        }
        else if (TempDest())
        {
            PickFinalLocation();
        }
    }
    else if (TempDest())
    {
        // campsim ARTFOLLOW: a gun that follows the front falling back to its GTM post (how often, how far it re-aims)
        const bool artFollower = (g_bArtFollowFront and GetUnitNormalRole() == GRO_FIRESUPPORT and not GetUnitParent()) or AdFollower(this);
        GridIndex ox, oy, px, py;
        GetUnitDestination(&ox, &oy);

        // ArtFollowFront: a following gun that cannot advance this tick (shooting, supply 30 or less, nothing to follow)
        // holds where it is. Stock sent it back to its GTM post, the old artillery site in the rear, and it marched forward
        // again next tick: ROK's ~30 guns fell back 180-300 times per 6 h, each re-aimed 50-90 km (campsim ARTFOLLOW), and
        // drove 280-300 km a day for a front that moved about 25. Broken, retreating or player-held guns keep stock.
        if (artFollower and not Broken() and not Retreating() and not PlayerHeld())
        {
            SetUnitDestination(x, y);

            if (Distance(ox, oy, x, y) > 5.0F)
            {
                ClearUnitPath();
                DisposeWayPoints();
            }
        }
        else
            PickFinalLocation();

        if (artFollower)
        {
            extern int gArtFollowDiag[8][4];
            GetUnitDestination(&px, &py);
            gArtFollowDiag[GetTeam() % 8][2]++;
            gArtFollowDiag[GetTeam() % 8][3] += FloatToInt32(Distance(ox, oy, px, py));
        }
    }

    GetUnitDestination(&nx, &ny);

    // Artscout - 2026 (g_bWaterObjectiveFix): whatever set it, a destination on a cell this unit cannot enter
    // (a port or bridge cell, open water beside the coast) fails the grid path every tick. campsim MOVE: China's
    // landing brigade beside Taichung's port, 1 km "no grid path" for 6 h. Stop on the nearest enterable cell.
    {
        extern bool g_bWaterObjectiveFix;
        const MoveType wmt = GetMovementType();

        if (g_bWaterObjectiveFix and wmt not_eq NoMove and not MOVE_AIR(wmt) and wmt not_eq Naval and
            nx >= 0 and ny >= 0 and GetMovementCost(nx, ny, wmt, PATH_ROADOK, Here) > MAX_COST)
        {
            int found = 0;

            for (int r = 1; r <= 3 and not found; r++)
                for (int iy = -r; iy <= r and not found; iy++)
                    for (int ix = -r; ix <= r and not found; ix++)
                        if ((abs(ix) == r or abs(iy) == r) and
                            GetMovementCost(nx + ix, ny + iy, wmt, PATH_ROADOK, Here) <= MAX_COST)
                        {
                            nx = nx + ix;
                            ny = ny + iy;
                            found = 1;
                        }

            if (found)
                SetUnitDestination(nx, ny);
        }
    }

    if (Ordered())
    {
        ClearUnitPath();
        DisposeWayPoints();
        SetOrdered(0);
    }

    // Get our next waypoint, or build a set of waypoints if we don't have any
    if ((x not_eq nx) or (y not_eq ny))
    {
        w = GetCurrentUnitWP();

        if (not w)
        {
            // Artscout - 2026: a long march may go by rail instead (RailTroops, railnet.cpp).
            if (RailTryBoard(this, nx, ny))
                return 0;

            if (BuildGroundWP(this) < 0)
            {
                {
                    GridIndex dx2, dy2;
                    GetUnitDestination(&dx2, &dy2);
                    gMoveDiag[GetTeam() % NUM_TEAMS][1]++;

                    if (gMoveFailHook)
                        gMoveFailHook(this, 1, x, y, dx2, dy2);
                }

                // Build a path
                SetUnitObjective(
                    FalconNullId); // We failed for some reason, so clear our objective
                return 0;
            }

            w = GetCurrentUnitWP();
        }

        if (w)
        {
            w->GetWPLocation(&nx, &ny);
        }
    }
    else
    {
        // At the destination the player chose: hand the unit back to the AI.
        if (PlayerHeld())
            SetPlayerHeld(0);

        if (Retreating() and not Engaged())
        {
            // We've retreated to our destination
            SetRetreating(0);
        }

        if (final_heading < 255)
        {
            heading = final_heading;
        }
    }

    // Check if we've arrived at this waypoint, and get next one if so.
    // KCK WARNING: This is duplicated at the bottom of this function -
    // we may be able to remove it from this point.
    if (w and (x == nx) and (y == ny))
    {
        FinishUnitWP();
        w = GetCurrentUnitWP();

        if (w)
        {
            w->GetWPLocation(&nx, &ny);
        }

        // Also set our last objective, if we're on one
        if (lo = GetObjectiveByXY(x, y))
        {
            last_obj = lo->Id();
        }
    }

    // Make some adjustments for certain tactics
    if ((GetUnitTactic() == GTACTIC_MOVE_BRIGADE_COLUMN) and GetUnitElement() and not PlayerHeld())
    {
        Unit u = NULL, brig;
        GridIndex px, py, pwx, pwy;
        // Our next waypoint shouldn't be closer to the brigade's destination than the previous element's
        brig = GetUnitParent();

        if (brig)
        {
            u = brig->GetPrevUnitElement(this);
        }

        if (u)
        {
            u->GetLocation(&px, &py);
            pw = u->GetCurrentUnitWP();

            if (pw)
            {
                pw->GetWPLocation(&pwx, &pwy);

                // Artscout - 2026: only wait for the element ahead while it really is the element ahead.
                // A broke-open column used to deadlock here: this unit parks ON the previous element's
                // next waypoint and waits for it to arrive first, while that element sits tens of km back
                // with different orders. Taiwan save2, 796th Armored (bn 4762): 116 km travelled and 0 km
                // net over days 2-7, 33 km short of Chiayi, because the 57th Reserves never came
                // (TAIWAN-CAMPAIGNS.md). Beyond 8 km there is no column left to wait for: go.
                const float columnAhead = 64.0F; // (8 km)^2 in grid cells

                if (DistSqu(x, y, px, py) < columnAhead and
                    ((DistSqu(x, y, px, py) < 25.0F) or
                     (DistSqu(x, y, pwx, pwy) < DistSqu(px, py, pwx, pwy))))
                {
                    gMoveDiag[GetTeam() % NUM_TEAMS][2]++;
                    nx =
                        x; // Don't move right now - wait for previous element to pass
                    ny = y;
                    w = NULL;
                }
            }
        }
    }
    else if (GetUnitTactic() == GTACTIC_MOVE_HOLD)
    {
        gMoveDiag[GetTeam() % NUM_TEAMS][3]++;
        // Hang out here til we switch tactics
        nx = x;
        ny = y;
    }
    else if (GetUnitTactic() == GTACTIC_MOVE_AIRBORNE)
    {
        if (GetCargoId() == Id())
        {
            // We're in wait mode - either time out or continue waiting
            if (TheCampaign.CurrentTime > last_move + 10 * CampaignMinutes)
            {
                SetRefused(1);
                SetUnitTactic(0);
                SetCargoId(FalconNullId);
            }

            return 0;
        }

        // Otherwise, hang out and wait for the transports
        nx = x;
        ny = y;
    }

#ifdef ROBIN_DEBUG
#ifdef CAMPTOOL

    // Display what we're doing, if it's on..
    if (SHOWSTATS and Engaged() and TrackingOn[GetCampID()])
#endif
    {
        Objective o;
        GridIndex dx, dy;
        CampEntity tar;
        int tid = 0;

        GetUnitDestination(&dx, &dy);
        tar = (CampEntity)GetTarget();

        if (tar)
            tid = tar->GetCampID();

        o = GetUnitObjective();

        if (o)
            MonoPrint(
                "Bat %d: %d,%d->%d,%d (%d @ %d,%d), T:%d, F:%d, E:%d, S:%d",
                GetCampID(), x, y, nx, ny, o->GetCampID(), dx, dy,
                GetUnitTactic(), GetUnitFormation(), tid, GetUnitSpeed());
        else
            MonoPrint("Bat %d: %d,%d->%d,%d (%d,%d), T:%d, F:%d, E:%d, S:%d",
                      GetCampID(), x, y, nx, ny, dx, dy, GetUnitTactic(),
                      GetUnitFormation(), tid, GetUnitSpeed());
    }

#endif

    // Now try to actually move
    if ((x not_eq nx) or (y not_eq ny))
    {
        SetMoving(1);

        if (GetNextMoveDirection() == Here)
        {
            int found = GetUnitGridPath(&temp_path, x, y, nx, ny);

            // Artscout - 2026 (g_bGridPathPartial, off = stock): a grid path is at most MAX_DISTANCE (96)
            // steps and the search stops after GroundPathMax nodes; past either it returns 0 with the
            // partial route so far, which stock discarded -- the unit cleared its waypoints, rebuilt the same
            // far waypoint and failed again, every tick (campsim MOVE: the same battalions failing 100s of
            // times on 70-230 km legs, China's army never leaving the Yalu). The unit only keeps 8 steps
            // anyway (SmallPathClass), so take the partial route when it ends nearer the target than we are.
            if (found <= 0 and PartialPathGetsCloser(&temp_path, x, y, nx, ny))
            {
                gMovePartial[GetTeam() % NUM_TEAMS]++;
                found = 1;
            }

            if (found <= 0)
            {
#ifdef LOG_ERRORS
                char buffer[1280], name1[80], timestr[80];
                FILE *fp;

                sprintf(buffer, "campaign/save/dump/errors.log");
                fp = fopen(buffer, "a");

                if (fp)
                {
                    GetName(name1, 79, FALSE);
                    GetTimeString(TheCampaign.CurrentTime, timestr);
                    sprintf(buffer,
                            "%s (%d) %d,%d couldn't find path to %d,%d @ %s\n",
                            name1, GetCampID(), x, y, nx, ny, timestr);
                    fprintf(fp, buffer);
                    fclose(fp);
                }

#endif
                // Couldn't find a path (usually a destroyed bridge),
                // so clear our waypoints, rebuild and quit (we'll move next time we check)
                gMoveDiag[GetTeam() % NUM_TEAMS][0]++;

                if (gMoveFailHook)
                    gMoveFailHook(this, 0, x, y, nx, ny);

                ClearUnitPath();
                DisposeWayPoints();
                BuildGroundWP(this);
                SetUnitLastMove(time);
                return 0;
            }
            else
            {
                path->CopyPath(&temp_path);
                MakeBattalionDirty(DIRTY_SMALLPATH, SEND_SOON);
            }
        }
    }
    else
    {
        // Clear offensive unit's assigned flags, so they're retasked by the brigade
        if (GetUnitCurrentRole() == GRO_ATTACK)
        {
            Objective o = GetUnitObjective();

            // campsim holdtest (a player-ordered battalion whose objective is gone) hit a null here
            if (o and o->GetTeam() == GetTeam())
            {
                SetAssigned(0);
                o->SetAbandoned(0);
            }
        }

        // Clear the moves in case of residue
        ClearUnitPath();
        SetMoving(0);
    }

    if (not IsAggregate())
    {
        return 0;
    }

    if (g_nMoveFuel > 0 and g_nFuelSlowAt <= 0 and FuelTankUnit(this) and gFuelDef[GetCampID()] >= 100.0F)
    {
        gFuelDiag[GetTeam() % 8][1]++;
        return 0;
    }

    while (moving)
    {
#ifdef DEBUG

        if (not IsAggregate())
        {
            MonoPrint("Updating deaggregate unit #%d.\n", GetCampID());
        }

#endif
        int formation = GetUnitFormation();
        h = GetNextMoveDirection();

        if (h not_eq Here)
        {
            // Below is ok, if we've got time for it - otherwise, we drive through other units.
            // h = GetAlternateHeading(this,x,y,nx,ny,h); // Check if we need to go around
            if (GetUnitTactic() == GTACTIC_DELAY_FALLBACK)
            {
                heading = (h + 4) % 8; // We back up when falling back
            }
            else
            {
                heading = h;
            }
        }

        if ((h < 0) or (h > 7))
        {
            ClearUnitPath();
            ChangeUnitLocation(Here);
            moving = 0;

            if (fatigue > 0) // Regain fatigue (faster if on reserve orders)
            {
                fatigue -=
                    ((GetUnitOrders() == GORD_RESERVE) ? 1 : rand() % 2) *
                    REGAIN_RATE_MULTIPLIER_FOR_TE;
            }
        }

#ifdef USE_FLANKS

        if ((formation == GFORM_WEDGE) or (formation == GFORM_ECHELON) or
            (formation == GFORM_LINE))
        {
            // Move our flanks towards their 'correct' position (This will happen both before and after any move)
            GridIndex tx, ty;
            tx = x + LeftFlankOffset[formation - GFORM_WEDGE][heading]
                                    [0]; // Left flank
            ty = y + LeftFlankOffset[formation - GFORM_WEDGE][heading][1];
            ph = DirectionTo(lfx, lfy, tx, ty);
            lfx += dx[ph];
            lfy += dy[ph];
            tx = x + RightFlankOffset[formation - GFORM_WEDGE][heading]
                                     [0]; // Right flank
            ty = y + RightFlankOffset[formation - GFORM_WEDGE][heading][1];
            ph = DirectionTo(rfx, rfy, tx, ty);
            rfx += dx[ph];
            rfy += dy[ph];
        }
        else if (formation == GFORM_DISPERSED)
        {
            // Just move the flanks to within one of the unit
            if (DistSqu(x, y, lfx, lfy) > 1)
            {
                ph = DirectionTo(lfx, lfy, x, y);
                lfx += dx[ph];
                lfy += dy[ph];
            }

            if (DistSqu(x, y, rfx, rfy) > 1)
            {
                ph = DirectionTo(rfx, rfy, x, y);
                rfx += dx[ph];
                rfy += dy[ph];
            }
        }

#endif

        if (moving and ChangeUnitLocation(h) > 0)
        {
            SupAcct(GetCampID(), 5, 1.0F);
            SetUnitNextMove();
            GetLocation(&x, &y);

            // Store move in path history, in opposite order
            const bool wantFuelBurn = g_nMoveFuel > 0 and GetUnitMoved() > 20 and FuelTankUnit(this) and (not g_bNeutralNoUse or TeamAtWarWithAnyone(GetTeam()));
            if (GetUnitMoved() > 20 and supply > 2 and (not g_bNeutralNoUse or TeamAtWarWithAnyone(GetTeam())))
            {
                // RV - Biker - Reduce supply at higher rate
                //supply--;
                extern int g_nSupplyUseMult, g_nSxAttackUse, g_nSupplyUseTeam, g_nSupplyUseTeamMult;
                int use = 2 * g_nSupplyUseMult * (GetTeam() == g_nSupplyUseTeam ? g_nSupplyUseTeamMult : 1) * ((g_nSxAttackUse > 1 and GetUnitOrders() == GORD_CAPTURE) ? g_nSxAttackUse : 1); // sxattackuse
                supply = (supply > use) ? supply - use : 0;
                gSupplyUse[GetTeam() % 8][0] += use;
                SupAcct(GetCampID(), 0, (float)use);
                gSupplyUseGround[GetTeam() % NUM_TEAMS] += (float)use * GetTotalVehicles() / 100.0F;
                // fatigue++;
                SetUnitMoved(0);
            }

            if (wantFuelBurn)
            {
                float &d = gFuelDef[GetCampID()];
                d = (d + (float)g_nMoveFuel > 100.0F) ? 100.0F : d + (float)g_nMoveFuel;
                gFuelDiag[GetTeam() % 8][0] += g_nMoveFuel;
                gFuelBurnTot[GetCampID()] += (float)g_nMoveFuel;
                SetUnitMoved(0);
            }

#ifdef USE_FLANKS

            if (formation == GFORM_COLUMN or formation == GFORM_OVERWATCH)
            {
                int i;
                // Update flank info - Left flank on unit, right flank 3 km behind
                lfx = rfx = x;
                lfy = rfy = y;

                for (i = 1, ph = 0; ph not_eq Here; i++)
                {
                    ph = (GetPreviousDirection(i) + 4) % 8;

                    if (ph not_eq Here)
                    {
                        rfx += dx[ph];
                        rfy += dy[ph];
                    }
                }
            }

#endif // USE_FLANKS

#ifdef ROBIN_DEBUG
#ifdef CAMPTOOL

            // Display what we're doing, if it's on..
            if (SHOWSTATS and Engaged() and TrackingOn[GetCampID()])
#endif
                MonoPrint(" - Moved");

#endif
        }
        //RV - Biker - Use supply when not moving also
        else
        {
            moving = 0;

            if (GetMoveTime() > 3 * DEG_TO_SEC * SEC_TO_MSEC and supply > 2 and (not g_bNeutralNoUse or TeamAtWarWithAnyone(GetTeam())))
            {
                extern int g_nSupplyUseMult, g_nSxAttackUse, g_nSupplyUseTeam, g_nSupplyUseTeamMult;
                int use = 2 * g_nSupplyUseMult * (GetTeam() == g_nSupplyUseTeam ? g_nSupplyUseTeamMult : 1) * ((g_nSxAttackUse > 1 and GetUnitOrders() == GORD_CAPTURE) ? g_nSxAttackUse : 1); // sxattackuse
                supply = (supply > use) ? supply - use : 0;
                gSupplyUse[GetTeam() % 8][3] += use;
                SupAcct(GetCampID(), 1, (float)use);
                gSupplyUseGround[GetTeam() % NUM_TEAMS] += (float)use * GetTotalVehicles() / 100.0F;
            }
        }
    }

#ifdef ROBIN_DEBUG
#ifdef CAMPTOOL

    // Display what we're doing, if it's on..
    if (SHOWSTATS and Engaged() and TrackingOn[GetCampID()])
#endif
        MonoPrint("\n");

#endif

    // Check once again (after movement) if we've arrived at this waypoint, and increment wp pointer if so.
    if (w and x == nx and y == ny)
    {
        FinishUnitWP();

        // Also set our last objective, if we're on one
        if (lo = GetObjectiveByXY(x, y))
        {
            last_obj = lo->Id();
        }
    }

#ifdef DEBUG_TIMING
    gBattalionMoves++;
    gAverageBattalionMoveTime =
        (gAverageBattalionMoveTime * (gBattalionMoves - 1) + GetTickCount() -
         timec) /
        gBattalionMoves;
#endif

    return 0;
}

int BattalionClass::DoCombat()
{
    int combat;

    SetCombatTime(TheCampaign.CurrentTime);

    extern float gFireAcct[][16]; // campsim FIRECOST: combat checks, ... with a ground target, ... fought
    float *fa = (GetCampID() >= 0 and GetCampID() < MAX_CAMP_ENTITIES) ? gFireAcct[GetCampID()] : NULL;

    if (fa)
        fa[5] += 1.0F;

    if (Engaged())
    {
        FalconEntity *e = GetTarget();
        FalconEntity *a = GetAirTarget();

        if (fa and e)
            fa[6] += 1.0F;

        // Check vs our Ground Target
        if (not e)
        {
            SetTargeted(0);
            SetTarget(NULL);
        }
        else
        {
            if (Combat() and IsAggregate())
            {
                if (fa)
                    fa[7] += 1.0F;

                combat = ::DoCombat(this, e);

                if (combat <= 0 or Targeted())
                {
                    SetTarget(
                        NULL); // Clear targeting data so we can look for another
                    SetTargeted(0);
                }
            }

            // campsim readout (ARTCALL): odds of the battalion we shoot at, per its team: <10, 10-19, 20-39, 40+, already supported
            if (e->IsUnit() and e->GetDomain() == DOMAIN_LAND)
            {
                extern int gArtOddsHist[8][5];
                const int o = ((Unit)e)->GetOdds();
                gArtOddsHist[e->GetTeam() % 8][((Unit)e)->Supported() ? 4 : o < 10 ? 0 : o < 20 ? 1 : o < 40 ? 2 : 3]++;
            }

            // Check if our target should call in Artillery/CAS against us (Only for enemy battalions with bad odds)
            if (e->IsUnit() and e->GetDomain() == DOMAIN_LAND and
                ((Unit)e)->GetOdds() < 20 and not((Unit)e)->Supported())
            {
                // Look for artillery or air support
                if (RequestSupport((Unit)e, this))
                    ((Unit)e)->SetSupported(1);
            }
            // campsim experiment (artsupport=1/2, 0 = stock): 1 = the battalion we fight calls its artillery on us at any odds
            // (artillery only, no extra CAS requests); 2 = also we call our own artillery on our target
            else if (g_nArtSupport and e->IsUnit() and e->GetDomain() == DOMAIN_LAND and not((Unit)e)->Supported())
            {
                if (RequestArtillerySupport((Unit)e, this))
                    ((Unit)e)->SetSupported(1);
            }

            if (g_nArtSupport >= 2 and e->IsUnit() and e->GetDomain() == DOMAIN_LAND and not Supported())
                RequestArtillerySupport(this, (Unit)e);
        }

        SetSupported(0); // Clear supported flag so we can ask again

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

        // KCK HACK: Ground units engaged with air targets AND ground units were shooting much more often
        // because their last combat time was being adjusted during the radar aquisition phase. This
        // will simply force the combat time to current time if we're ever engaged with a ground unit
        if (e)
            SetCombatTime(TheCampaign.CurrentTime);

        // End HACK:
    }
    else if (Losses())
    {
        SetLosses(0); // Clear losses flag when we disengage
        SetSupported(0); // Clear supported flag so we can ask again
    }

    return 0;
}

CampaignHeading FindBestHeading(Objective o, int type, int own)
{
    Int32 bd = 9999, d, i, count = 0;
    GridIndex x, y, nx, ny;
    CampaignHeading h = 0, nh;
    Objective n;

    if (not o)
        return Here;

    o->GetLocation(&x, &y);

    // Collect neighbor information
    for (i = 0; i < o->NumLinks(); i++)
    {
        n = o->GetNeighbor(i);

        if (n)
        {
            n->GetLocation(&nx, &ny);
            d = FloatToInt32(DistanceToFront(nx, ny) * type);

            if (n->GetTeam() == own)
                d += type;

            if (d < bd) // This objective is more important to face
            {
                h = DirectionTo(x, y, nx, ny);
                bd = d;
                count = 1;
            }
            else if (d == bd) // This objective is equally important to face
            {
                count++;

                if (count >
                    2) // To many choices, we're going to sit on the actual objective
                    return Here;

                nh = DirectionTo(x, y, nx, ny);

                if (abs(nh - h) <= 2)
                    h = (CampaignHeading)((h + nh) /
                                          2); // We can split the difference
                else if (abs(nh - h) >= 6)
                    h = (CampaignHeading)((((h + nh) / 2) + 4) % 8);
                else
                    return Here; // Fuck it - we're going to sit on the actual objective
            }
        }
    }

    return h;
}

// Artscout - 2026: player ground orders that stick. When the player drags a battalion on the
// campaign map, the UI sets gPlayerOrdering around its SetUnitOrders call and then marks the
// unit U_PLAYER_HELD. While held, every AI re-tasking (GTM, the brigade, the battalion's own
// objective-validity check) is refused, so the player's order lasts until the unit arrives
// (released in MoveUnit) or breaks (released here, so it can retreat). Measured before this:
// a re-ordered battalion's order lasted a median of 3 h, a quarter of them under 1 h.
// FFViper.cfg: set g_bPlayerGroundHold 0 for the stock behaviour.
int gPlayerOrdering = 0;
extern bool g_bPlayerGroundHold;

// CAMPSIM DIAGNOSTIC: called on every effective battalion order change with the caller's return
// address, so tools/campsim can say WHO took a unit off its orders. Null (unused) in the game.
void (*gOrderChangeHook)(BattalionClass *u, int oldOrders, int newOrders, VU_ID oid, void *caller) = NULL;

// CAMPSIM DIAGNOSTIC (read only by tools/campsim): why a battalion that wants to move does not, per
// team: [0] no grid path to its next waypoint, [1] no waypoints could be built, [2] waiting in a brigade
// column, [3] holding (GTACTIC_MOVE_HOLD). The hook gets from/to of each path failure (0 and 1).
int gMoveDiag[NUM_TEAMS][4] = {{0}};

// Artscout - 2026: a battalion already executing a capture order keeps it while the objective is
// still the enemy's, instead of losing it the moment the objective drops off the front-line hop count
// (see MoveUnit). Stock behaviour is to re-validate every tick; set this false to get it back.
bool g_bKeepCaptureOrder = true;

// Artscout - 2026: a battalion the GTM left with no objective at all used to vegetate for the rest of the
// war ("not assigned"), even with enemy ground a few km away -- save1's USMC assault battalions sat at
// 0 km for ten days with GORD_ASSAULT and no target. With this it takes the nearest enemy objective it
// could capture, or the nearest friendly one to hold.
bool g_bSelfTask = true;

// Artscout - 2026: an assault/airborne order means "wait for the boats / helicopters"; in these converted
// campaigns neither ever comes, so the unit stands for the whole war (save1: the USMC assault battalions and
// every Air Assault battalion, 0 km in ten days, with an objective across water). Not cargoed, not lifted:
// treat it as a ground capture of the same objective.
bool g_bGroundAssault = true;

// Artscout - 2026: a battalion the brigade never gave a tactic (0) keeps its objective but never picks a
// destination -- 7 such battalions in save1, 10 in save0, all at 0 km with a CAPTURE order. Give it the
// tactic that matches its order so it marches like any other battalion.
bool g_bDefaultTactic = true;

// Artscout - 2026: a unit standing on a cell it cannot enter (a beach cell, a port, or a unit the conversion
// put offshore) can never start a path: every route search fails and it holds position for the whole war.
// save1's USMC assault battalions sat this way at (395,517) -- and the 27th Mech, which normally covers 56 km,
// did 0 km when placed on exactly that cell. Nudge such a unit to the nearest cell it can stand on.
bool g_bUnstickWater = true;

// Artscout - 2026: a healthy reserve battalion far behind the front is given a local holding post and sits
// there for the whole war -- save1's Putian group moved 5-24 km net in ten days while the fighting was 150 km
// away. With this it is sent to the nearest friendly front-line objective instead, so it marches to the war.
bool g_bRearToFront = true;

void (*gMoveFailHook)(BattalionClass *u, int why, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny) = NULL;

void BattalionClass::SetUnitOrders(int neworders, VU_ID oid)
{
    if (PlayerHeld() and not gPlayerOrdering)
    {
        // sxconvoys (supply.cpp): a supply column keeps its route unless it breaks -- without this the first AI order re-tasked it
        // (campsim: 150-270 columns a war never arrived, re-tasked within 0-3 h of setting out)
        extern int g_nSxConvoys;
        const bool convoy = g_nSxConvoys > 0 and Scripted() and GetSType() == STYPE_UNIT_SUPPLY and not IsTrain();

        if ((g_bPlayerGroundHold or convoy) and not Broken())
            return;

        SetPlayerHeld(0); // broken (or the feature is off): the AI takes it back
    }

#ifdef DEBUG

    if (gDumping)
    {
        FILE *fp;
        int id1;
        char buffer[256];
        char name1[80], name2[80], timestr[80];
        Objective o = (Objective)vuDatabase->Find(oid);

        sprintf(buffer, "campaign/save/dump/%d.BAT", GetCampID());

        fp = fopen(buffer, "a");

        if (fp)
        {
            if (o)
            {
                o->GetName(name1, 79, FALSE);
                id1 = o->GetCampID();
            }
            else
            {
                sprintf(name1, "NONE");
                id1 = 0;
            }

            GetName(name2, 79, FALSE);
            GetTimeString(TheCampaign.CurrentTime, timestr);
            sprintf(buffer, "%s (%d) ordered to %s %s (%d) @ %s.\n", name2,
                    GetCampID(), OrderStr[neworders], name1, id1, timestr);
            fprintf(fp, buffer);
            fclose(fp);
        }
        else
            gDumping = 0;
    }

#endif

    if (neworders == GetOrders() and oid == GetUnitObjectiveID())
        return;

    if (gOrderChangeHook)
        gOrderChangeHook(this, GetOrders(), neworders, oid, _ReturnAddress());

    /* if (Cargo() or cargo_id not_eq FalconNullId)
     {
    // KCK: We're in mid-transport, or waiting for pickup what o-what to do?
    // Probably be cool if we re-routed the transports to new location.
    // For now, ignore.
    return;
    }
    */

    SetRefused(0);
    SetUnitObjective(oid);
    SetUnitLastMove(Camp_GetCurrentTime());
    // Force an immediate check
    SetLastCheck(0);

    // If we've received new orders, and arn't engaged, let's halt our retreat
    if (Retreating() and (not Engaged() or neworders not_eq GORD_RESERVE))
        SetRetreating(0);

    GroundUnitClass::SetUnitOrders(neworders);

    PickFinalLocation();

    SetOrdered(1);
}

void BattalionClass::PickFinalLocation(void)
{
    Objective o;
    CampaignHeading h;
    GridIndex x, y, dx, dy;

    DisposeWayPoints();
    o = GetUnitObjective();

    if (not o)
    {
        // KCK: We should pick a retreat path during the next cycle.
        return;
    }

    o->GetLocation(&x, &y);
    o->GetLocation(&dx, &dy);

    // Figure out where we want to hang out to complete our orders for this objective
    switch (GetUnitOrders())
    {
        // For these, we want to sit in front of the objective
    case GORD_DEFEND:
    case GORD_RECON:
        if (o->GetTeam() not_eq GetTeam()) // Counter attack
        {
            SetUnitOrders(GORD_CAPTURE, o->Id());
            return;
        }

        // campsim experiment (defendon=1, off = stock): garrison the objective's own cell. Stock picks
        // the best cover within a km or so of it, and capture only happens from the objective's cell, so
        // a "defended" town could be walked into and taken while its defender stood next to it.
        {
            extern bool g_bDefendOccupy;

            if (g_bDefendOccupy)
            {
                final_heading = 255; // as GORD_CAPTURE: sit on the objective itself
                break;
            }
        }

        h = FindBestHeading(o, 1, GetTeam());

        if (h < 8)
            final_heading = h;
        else
            final_heading = 255;

        FindBestCover(x, y, h, &dx, &dy, TRUE);
        break;

        // For these, we want to sit behind the objective
    case GORD_SUPPORT:
    case GORD_AIRDEFENSE:
    case GORD_RADAR:

        // In the case of us being artillery/SAM/radar sits on our objective type, we sit on objective
        if (o->ArtillerySite() and GetUnitNormalRole() == GRO_FIRESUPPORT)
        {
            final_heading = 255;
            break;
        }

        if (o->SamSite() and GetUnitNormalRole() == GRO_AIRDEFENSE)
        {
            final_heading = 255;
            break;
        }

        if (o->RadarSite() and GetUnitNormalRole() == GRO_RECON)
        {
            final_heading = 255;
            break;
        }

        // Otherwise do as reserve
    case GORD_RESERVE:
    case GORD_COMMANDO:
        // We want to face forward, but be positioned behind.
        h = FindBestHeading(o, -1, GetTeam());
        final_heading = (h + 4) % 8;
        FindBestCover(x, y, h, &dx, &dy, FALSE);
        break;

        // For these, we want to sit on the objective
    case GORD_CAPTURE:
    case GORD_SECURE:
    case GORD_ASSAULT:
    case GORD_AIRBORNE:
        final_heading = 255;
        break;

        // case GORD_AIRDEFENSE:
    case GORD_REPAIR:
    default:
        final_heading = Here;
        break;
    }

    // Artscout - 2026 (g_bWaterObjectiveFix, off = stock): never aim at a cell we cannot enter (a port
    // or coastal objective on water): the grid path search rejects an impassable destination outright,
    // so the unit retried forever. Stop on the nearest enterable cell instead; DetectVs lets it take the
    // objective from there.
    {
        extern bool g_bWaterObjectiveFix;
        const MoveType mt = GetMovementType();

        if (g_bWaterObjectiveFix and mt not_eq NoMove and GetMovementCost(dx, dy, mt, PATH_ROADOK, Here) > MAX_COST)
        {
            GridIndex bx = dx, by = dy;
            int found = 0;

            for (int r = 1; r <= 3 and not found; r++)
                for (int iy = -r; iy <= r and not found; iy++)
                    for (int ix = -r; ix <= r and not found; ix++)
                        if ((abs(ix) == r or abs(iy) == r) and
                            GetMovementCost(dx + ix, dy + iy, mt, PATH_ROADOK, Here) <= MAX_COST)
                            bx = dx + ix, by = dy + iy, found = 1;

            dx = bx;
            dy = by;
        }
    }

    GetLocation(&x, &y);

    if ((x not_eq dx or y not_eq dy) and GetMovementType() not_eq NoMove)
        SetMoving(1);
    else
        GetLocation(&dx, &dy);

    SetUnitDestination(dx, dy);
    SetTempDest(0);
}

float BattalionClass::GetSpeedModifier() const
{
    float d;

    // 2001-04-10 MODIFIED BY S.G. TimeOfDay RETURNS THE TIME OF THE DAY
    // IN MILISECONDS THAT'S NOT WHAT WE WANT... TimeOfDayGeneral WILL DO WHAT WE WANT
    // switch (TimeOfDay()) // Time of day modifiers
    switch (TimeOfDayGeneral()) // Time of day modifiers
    {
    case TOD_NIGHT:
        d = 0.7F;
        break;

    case TOD_DAWNDUSK:
        d = 0.85F;
        break;

    default:
        d = 1.0F;
        break;
    }

    switch (GetUnitFormation()) // Unit's movement mode modifier
    {
    case GFORM_DISPERSED:
        d *= 1.5F;
        break;

    case GFORM_WEDGE:
    case GFORM_ECHELON:
        d *= 0.8F;
        break;

    default:
        break;
    }

    if (g_nFuelSlowAt > 0 and g_nFuelTank)
    {
        BattalionClass *self = const_cast<BattalionClass *>(this);

        if (FuelTankUnit(self))
            d *= FuelTankFactor(self->GetCampID());
    }

    return d;
}

// This is our cruise speed (from entity table)
int BattalionClass::GetCruiseSpeed() const
{
    return FloatToInt32(0.8F * class_data->MovementSpeed * GetSpeedModifier());
}

int BattalionClass::GetCombatSpeed() const
{
    return FloatToInt32(0.6F * class_data->MovementSpeed * GetSpeedModifier());
}

// Max speed (from entity table)
int BattalionClass::GetMaxSpeed() const
{
    return FloatToInt32(class_data->MovementSpeed * GetSpeedModifier());
}

// This is the speed we're actually going
int BattalionClass::GetUnitSpeed() const
{
    int mspeed, cspeed, aspeed;
    Brigade brig = NULL;

    mspeed = GetMaxSpeed(); // Fastest we can go

    if (GetUnitTactic() == GTACTIC_MOVE_BRIGADE_COLUMN)
        brig = (Brigade)GetUnitParent();

    if (brig)
        cspeed = brig->GetUnitSpeed(); // Brigade cruise speed
    else
        cspeed = GetCruiseSpeed(); // Cruise speed

    if (Broken())
    {
        mspeed *= 2; // We get a bonus when we're running away.
        cspeed *= 2;
    }
    else if (Engaged())
    {
        cspeed = mspeed = GetCombatSpeed();

        if (GetUnitCurrentRole() == GRO_ATTACK)
        {
            mspeed /=
                2; // When we're offensively engaged, we must slow down, period.
            cspeed /= 2;
        }
    }

    aspeed = GetArrivalSpeed(this); // Rough guess as to how fast we need to go.

    if (cspeed > aspeed)
        return cspeed; // Use cruise speed if it's fast enough

    return mspeed; // Otherwise, use max speed
}

#if HOTSPOT_FIX
CampaignTime BattalionClass::MaxUpdateTime() const
#else
CampaignTime BattalionClass::UpdateTime(void)
#endif
{
    // sfr: make these functions const for holy cow sake...
    BattalionClass *tb = const_cast<BattalionClass *>(this);

    switch (tb->GetMovementType())
    {
    case NoMove:
    default:
        return CampaignDay;

    case Air:
    case LowAir:
        return FLIGHT_MOVE_CHECK_INTERVAL * CampaignSeconds;

    case Naval:
        return NAVAL_MOVE_CHECK_INTERVAL * CampaignSeconds;

    case Foot:
        return FOOT_MOVE_CHECK_INTERVAL * CampaignSeconds;

    case Tracked:
    case Wheeled:
    case Rail:
        return TRACKED_MOVE_CHECK_INTERVAL * CampaignSeconds;
    }

    return GROUND_UPDATE_CHECK_INTERVAL * CampaignSeconds;
}


// campsim experiment (ammopools=1, off = stock): per-battalion ammunition pools for the weapons that matter. A battalion's supply % is
// spent on every round it fires, divided by its WHOLE load, small arms included, so an SA-2 site (8 missiles among ~1,000 rifle
// rounds) could fire hundreds of missiles before running low. With the switch, guided weapons (pool 0) and guns of 75 mm or more
// (pool 1) are counted against the unit's own load of that class: an empty pool cannot fire, a low one fires in proportion. A
// pool's empty part is added to the battalion's supply need (ammoweight=PCT of the unit's vehicles per empty pool, default 100), so
// the national pool, depots, delivery losses and strikes decide how fast it refills; supply that arrives fills the pools first.
// gAmmoDef is the percent of each pool used (0 = full); not saved.
bool g_bAmmoPools = false;
int g_nAmmoWeight = 100;
// ammoload=PCT (default 100): each pool holds PCT % of the rounds the vehicle data lists, so the same fire empties it sooner.
int g_nAmmoLoad = 100;
int g_nArtSupport = 0; // artsupport= (see the support check in the combat update)
int gArtOddsHist[8][5] = {{0}}; // campsim ARTCALL readout (see the support check in the combat update)
// rounds each battalion has fired from each pool since the start (campsim AMMOTYPE readout); not saved
float gAmmoFired[MAX_CAMP_ENTITIES][2];
float gAmmoDef[MAX_CAMP_ENTITIES][2];
int gAmmoDiag[8][4] = {{0}}; // per team: [0] pooled rounds fired, [1] shots refused for an empty pool, [2] supply points spent refilling

int AmmoPoolOf(int wid)
{
    static signed char cache[8192];
    static bool init = false;

    if (not init)
    {
        memset(cache, 9, sizeof(cache));
        init = true;
    }

    if (wid <= 0 or wid >= 8192 or not WeaponDataTable)
        return -1;

    if (cache[wid] != 9)
        return cache[wid];

    const WeaponClassDataType &w = WeaponDataTable[wid];
    int p = -1;

    if (w.GuidanceFlags or strstr(w.Name, "FROG"))
        p = 0;
    else
    {
        const char *mm = strstr(w.Name, "mm");

        if (mm)
        {
            const char *d = mm;

            while (d > w.Name and d[-1] >= '0' and d[-1] <= '9')
                d--;

            if (d < mm and atoi(d) >= 75)
                p = 1;
        }
    }

    cache[wid] = (signed char)p;
    return p;
}

// Rounds of pool p the unit carries at full supply with the vehicles it has now
float AmmoPoolRounds(UnitClass *u, int p)
{
    UnitClassDataType *uc = u->GetUnitClassData();
    float n = 0.0F;

    if (not uc)
        return 0.0F;

    for (int i = 0; i < VEHICLE_GROUPS_PER_UNIT; i++)
    {
        const int k = u->GetNumVehicles(i);

        if (k <= 0 or not uc->VehicleType[i])
            continue;

        VehicleClassDataType *vc = GetVehicleClassData(uc->VehicleType[i]);

        if (not vc)
            continue;

        for (int h = 0; h < HARDPOINT_MAX; h++)
            if (vc->Weapons[h] > 0 and vc->Weapon[h] > 0 and AmmoPoolOf(vc->Weapon[h]) == p)
                n += (float)k * vc->Weapons[h];
    }

    if (n > 0.0F and g_nAmmoLoad != 100)
    {
        n = n * g_nAmmoLoad / 100.0F;

        if (n < 1.0F)
            n = 1.0F;
    }

    return n;
}

static bool AmmoUnit(UnitClass *u)
{
    const int id = u->GetCampID();
    return g_bAmmoPools and u->IsBattalion() and id >= 0 and id < MAX_CAMP_ENTITIES;
}

// campsim experiment (samintel=HOURS, 0 = stock): a battalion whose missile pool has been empty for HOURS drops out of the SAM
// threat map the air tasking and routing read (ScoreThreatFast), so the other side learns of it at a lag and plans as if it were
// not there; it comes back the moment a refill puts missiles in the pool. gAmmoEmptySince: when the pool last ran dry (0 = not).
int g_nSamIntel = 0;
CampaignTime gAmmoEmptySince[MAX_CAMP_ENTITIES];

void AmmoNoteState(UnitClass *u)
{
    if (not AmmoUnit(u))
        return;

    const int id = u->GetCampID();

    if (gAmmoDef[id][0] >= 100.0F)
    {
        if (not gAmmoEmptySince[id])
            gAmmoEmptySince[id] = TheCampaign.CurrentTime | 1;
    }
    else
        gAmmoEmptySince[id] = 0;
}

bool AmmoKnownEmpty(UnitClass *u)
{
    if (not g_nSamIntel or not AmmoUnit(u))
        return false;

    const CampaignTime t = gAmmoEmptySince[u->GetCampID()];
    return t and TheCampaign.CurrentTime - t >= (CampaignTime)g_nSamIntel * CampaignHours and AmmoPoolRounds(u, 0) > 0.0F;
}

void AmmoResetSlot(int id)
{
    if (id < 0 or id >= MAX_CAMP_ENTITIES)
        return;

    gAmmoDef[id][0] = gAmmoDef[id][1] = 0.0F;
    gAmmoFired[id][0] = gAmmoFired[id][1] = 0.0F;
    gAmmoEmptySince[id] = 0;
}

// The pools are saved as their own record in the campaign save ("amo"), keyed by each battalion's VU_ID, so the unit record
// (the save and network layout) is unchanged and older saves load with full pools. Only battalions with a used pool are written.
static const int AMMO_SAVE_MAGIC = 0x314F4D41; // "AMO1"

struct AmmoSaveRec
{
    VU_ID id;
    float def[2];
    CampaignTime emptySince;
};

void AmmoSavePools(char *scenario)
{
    if (not g_bAmmoPools)
        return;

    std::vector<AmmoSaveRec> recs;
    VuListIterator uit(AllUnitList);

    for (VuEntity *e = uit.GetFirst(); e; e = uit.GetNext())
    {
        if (GetEntityClass(e) not_eq CLASS_UNIT)
            continue;

        Unit u = (Unit)e;
        const int id = u->GetCampID();

        if (not u->IsBattalion() or id < 0 or id >= MAX_CAMP_ENTITIES)
            continue;

        if (gAmmoDef[id][0] <= 0.0F and gAmmoDef[id][1] <= 0.0F and not gAmmoEmptySince[id])
            continue;

        AmmoSaveRec r;
        memset(&r, 0, sizeof(r));
        r.id = u->Id();
        r.def[0] = gAmmoDef[id][0];
        r.def[1] = gAmmoDef[id][1];
        r.emptySince = gAmmoEmptySince[id];
        recs.push_back(r);
    }

    FILE *fp = OpenCampFile(scenario, "amo", "wb");

    if (not fp)
        return;

    const int magic = AMMO_SAVE_MAGIC, count = (int)recs.size(), recSize = (int)sizeof(AmmoSaveRec);
    fwrite(&magic, sizeof magic, 1, fp);
    fwrite(&recSize, sizeof recSize, 1, fp);
    fwrite(&count, sizeof count, 1, fp);

    if (count)
        fwrite(recs.data(), sizeof(AmmoSaveRec), count, fp);

    CloseCampFile(fp);
}

// After the units load. A save without the record (older, or made with pools off) leaves every pool full.
int AmmoLoadPools(char *scenario)
{
    CampaignData cd = ReadCampFile(scenario, "amo");

    if (cd.dataSize <= 0 or not cd.data)
        return 0;

    const char *p = cd.data;
    const long size = cd.dataSize - 1; // ReadCampFile adds a terminating byte
    int magic = 0, recSize = 0, count = 0, applied = 0;

    if (size >= 3 * (long)sizeof(int))
    {
        memcpy(&magic, p, sizeof magic);
        memcpy(&recSize, p + 4, sizeof recSize);
        memcpy(&count, p + 8, sizeof count);
    }

    if (magic == AMMO_SAVE_MAGIC and recSize == (int)sizeof(AmmoSaveRec) and count >= 0 and
        12 + (long)count * recSize <= size)
    {
        const AmmoSaveRec *recs = (const AmmoSaveRec *)(p + 12);
        VuListIterator uit(AllUnitList);

        for (VuEntity *e = uit.GetFirst(); e; e = uit.GetNext())
        {
            if (GetEntityClass(e) not_eq CLASS_UNIT)
                continue;

            Unit u = (Unit)e;
            const int id = u->GetCampID();

            if (not u->IsBattalion() or id < 0 or id >= MAX_CAMP_ENTITIES)
                continue;

            for (int i = 0; i < count; i++)
            {
                AmmoSaveRec r;
                memcpy(&r, recs + i, sizeof r);

                if (r.id == u->Id())
                {
                    gAmmoDef[id][0] = (r.def[0] < 0.0F ? 0.0F : r.def[0] > 100.0F ? 100.0F : r.def[0]);
                    gAmmoDef[id][1] = (r.def[1] < 0.0F ? 0.0F : r.def[1] > 100.0F ? 100.0F : r.def[1]);
                    gAmmoEmptySince[id] = r.emptySince;
                    applied++;
                    break;
                }
            }
        }
    }

    delete[] cd.data;
    return applied;
}

int BattalionClass::GetUnitSupplyNeed(int have)
{
    if (have)
        return (GetTotalVehicles() * GetUnitSupply()) / 100;

    int need = (GetTotalVehicles() * (100 - GetUnitSupply())) / 100;

    if (AmmoUnit(this)) // ammopools: an empty pool counts like the unit at 0% supply (x ammoweight)
        for (int p = 0; p < 2; p++)
            if (gAmmoDef[GetCampID()][p] > 0.0F and AmmoPoolRounds(this, p) > 0.0F)
                need += (int)(GetTotalVehicles() * gAmmoDef[GetCampID()][p] / 100.0F * g_nAmmoWeight / 100.0F + 0.5F);

    return need;
}

int BattalionClass::GetUnitFuelNeed(int have)
{
    // RV - Biker - Infantry battalions could also have vehivles which need fuel
    int vehicles = 0;

    for (int v = 0; v < VEHICLE_GROUPS_PER_UNIT; v++)
    {
        if (class_data->VehicleClass[v][2] == TYPE_WHEELED or
            class_data->VehicleClass[v][2] == TYPE_TRACKED)
            vehicles += this->GetNumVehicles(v);
    }

    if (FuelTankUnit(this)) // fueltank: the need is the empty part of the tank, not the supply shortfall
    {
        const int def = (int)gFuelDef[GetCampID()];
        return have ? (vehicles * (100 - def)) / 100 : (vehicles * def) / 100;
    }

    if (have)
        return (vehicles * GetUnitSupply()) / 100;
    else
        return (vehicles * (100 - GetUnitSupply())) / 100;

    //if (GetMovementType() == Wheeled or GetMovementType() == Tracked)
    // if (have)
    // return (GetTotalVehicles() * GetUnitSupply())/100*1000;
    // else
    // return (GetTotalVehicles() * (100 - GetUnitSupply()))/100*1000;
    //}
    //return 0;
}

void BattalionClass::SupplyUnit(int supply, int fuel)
{
    int got;

    if (g_nFuelTank and FuelTankUnit(this))
    {
        // fueltank: fuel goes into the tank, in percent of the unit's fuel-burning vehicles; supply is supply only
        int vehicles = 0;

        for (int v = 0; v < VEHICLE_GROUPS_PER_UNIT; v++)
            if (class_data->VehicleClass[v][2] == TYPE_WHEELED or class_data->VehicleClass[v][2] == TYPE_TRACKED)
                vehicles += GetNumVehicles(v);

        if (vehicles > 0 and fuel > 0)
        {
            float &d = gFuelDef[GetCampID()];
            d -= (float)(fuel * 100) / (float)vehicles;

            if (d < 0.0F)
                d = 0.0F;
        }
    }
    else if (GetMovementType() == Wheeled or GetMovementType() == Tracked)
    {
        extern int g_nProdCutTeam, g_nProdCutPct;
        extern bool g_bProdCutGndFuel;

        // ProdCutGndFuel: the cut team's ground units also get only ProdCutPct % of their fuel top-up (aircraft fuel untouched)
        if (g_bProdCutGndFuel and g_nProdCutPct >= 0 and g_nProdCutPct < 100 and (GetTeam() == g_nProdCutTeam or g_nProdCutTeam == 8))
            fuel = fuel * g_nProdCutPct / 100;

        extern bool g_bSupplyLogicFixes;
        if (not g_bSupplyLogicFixes)
            supply = supply + fuel / 2;
    }

    if (AmmoUnit(this) and supply > 0) // ammopools: arriving supply refills the pools first
    {
        const float veh = (float)GetTotalVehicles() * g_nAmmoWeight / 100.0F;

        for (int p = 0; p < 2 and supply > 0 and veh > 0.0F; p++)
        {
            float &d = gAmmoDef[GetCampID()][p];

            if (d <= 0.0F or AmmoPoolRounds(this, p) <= 0.0F)
                continue;

            const int cost = (int)(veh * d / 100.0F + 0.999F), take = cost < supply ? cost : supply;
            d -= take * 100.0F / veh;

            if (d < 0.0F)
                d = 0.0F;

            supply -= take;
            gAmmoDiag[GetTeam() % 8][2] += take;
            SupAcct(GetCampID(), 4, take * 100.0F / (float)GetTotalVehicles());
        }

        AmmoNoteState(this);
    }

    got = (supply * 100) / GetTotalVehicles();
    SupAcct(GetCampID(), 3, (float)got);
    SetUnitSupply(GetUnitSupply() + got);
}

int BattalionClass::GetDetectionRange(int mt)
{
    int dr = 0;
    UnitClassDataType *uc;

    uc = GetUnitClassData();
    ShiAssert(uc);

    if (IsEmitting() and uc->RadarVehicle < 255 and
        GetNumVehicles(uc->RadarVehicle))
        // 2001-04-21 MODIFIED BY S.G. ABOVE 250 HAS A NEW MEANING SO USE THE UNIT ELECTRONIC DETECTION RANGE INSTEAD...
        // dr = uc->Detection[mt];
        dr = GetElectronicDetectionRange(mt);
    else
        SetEmitting(0);

    if (dr < VisualDetectionRange[mt])
        dr = GetVisualDetectionRange(mt);

    return dr;
}

int BattalionClass::GetElectronicDetectionRange(int mt)
{
    if (class_data->RadarVehicle < 255 and
        GetNumVehicles(class_data->RadarVehicle))
    // 2001-04-21 MODIFIED BY S.G. ABOVE 250 HAS A NEW MEANING SO USE THE UNIT ELECTRONIC DETECTION RANGE INSTEAD...
    // return class_data->Detection[mt];
    {
        if (class_data->Detection[mt] > 250)
        {
            return 250 + (class_data->Detection[mt] - 250) * 50;
        }

        return class_data->Detection[mt];
    }

    return 0;
}

void BattalionClass::ReturnToSearch(void)
{
    if (missiles_flying < 1 and IsEmitting())
    {
        // 2002-04-08 MN fix - this must also use Sylvain's new step_search_mode, not the old search_mode, or we will fall back from guide to search...
        // 2002-04-11 ADDED BY S.G. If we have no missiles in the air anymore and we were off originally, switch back off, otherwise use the interim guidance step
        if (search_mode == FEC_RADAR_OFF)
            radar_mode = FEC_RADAR_OFF;
        else
            // END OF ADDED SECTION
            radar_mode = step_search_mode; // search_mode

        if (radar_mode == FEC_RADAR_OFF)
            SetEmitting(0);
    }
    else if (not IsEmitting())
        radar_mode = FEC_RADAR_OFF;
}

int BattalionClass::CanShootWeapon(int wid)
{
    if (class_data->RadarVehicle < 255 and
        (class_data->VehicleType
             [class_data
                  ->RadarVehicle])) // 2002-02-07 MODIFIED BY S,G. Added check for RadarVehicle being less than 255 since 255 means 'no radar' and can cause a CTD if not checked.
    {
        RadarDataSet *radarData =
            &radarDatFileTable
                [((VehicleClassDataType *)Falcon4ClassTable
                      [class_data->VehicleType[class_data->RadarVehicle]]
                          .dataPtr)
                     ->RadarType];

        if (radarData and
            WeaponDataTable[wid].GuidanceFlags bitand WEAP_RADAR and
            missiles_flying >= radarData->Maxmissilesintheair)
            return FALSE;
    }
    else if (WeaponDataTable[wid].GuidanceFlags bitand WEAP_RADAR and
             missiles_flying >= 1)
        return FALSE;

    // Check for radar guidance, and make adjustments if necessary
    if (not(WeaponDataTable[wid].GuidanceFlags bitand WEAP_RADAR) or
        GetRadarMode() == FEC_RADAR_GUIDE or
        GetRadarMode() == FEC_RADAR_SEARCH_100)
        return TRUE;

    return FALSE;
}

int BattalionClass::StepRadar(
    int t, int d,
    float range) //me123 modifyed to take tracking/detection parameter
{
#ifdef DEBUG
    char label[40] = "AGG -";
#endif
    int radMode = GetRadarMode();
    int newMode =
        FEC_RADAR_OFF; // 2002-03-21 ADDED BY S.G. In order to accomodate the radar label, I'm using a var to hold the return value instead of calling 'return' for the if body themself. 'else' were also added in front of the 'if' so they are exclusive

    if (IsAggregate() or g_bOldSamActivity)
    {
        // Check if we still have any radar vehicles
        if (class_data->RadarVehicle == 255 or
            not GetNumVehicles(class_data->RadarVehicle))
            newMode = FEC_RADAR_OFF;

        // Check if we're already in our fire state
        else if (radMode == FEC_RADAR_GUIDE or radMode == FEC_RADAR_SEARCH_100)
            newMode = radMode;

        // Check for switch over to guide
        else if (radMode == FEC_RADAR_AQUIRE)
        {
            SetRadarMode(FEC_RADAR_GUIDE);
            newMode = FEC_RADAR_GUIDE;
        }
        else
        {
            SetRadarMode(FEC_RADAR_AQUIRE);

            // KCK: Good operators could shoot before going to guide mode. Check skill and return TRUE
            if (GetRadarMode() == FEC_RADAR_AQUIRE and
                rand() % 100 < TeamInfo[GetOwner()]->airDefenseExperience -
                                   MINIMUM_EXP_TO_FIRE_PREGUIDE)
            {
                SetRadarMode(FEC_RADAR_GUIDE);
            }

            newMode = GetRadarMode();
        }

#ifdef DEBUG
        extern int g_nShowDebugLabels;

        if (g_nShowDebugLabels bitand 0x04)
        {
            switch (newMode)
            {
            case FEC_RADAR_SEARCH_100:
                strcat(label, " S100");
                break;

            case FEC_RADAR_SEARCH_1:
                strcat(label, " S1");
                break;

            case FEC_RADAR_SEARCH_2:
                strcat(label, " S2");
                break;

            case FEC_RADAR_SEARCH_3:
                strcat(label, " S3");
                break;

            case FEC_RADAR_GUIDE:
                strcat(label, " Guide");
                break;

            case FEC_RADAR_AQUIRE:
                strcat(label, " Acquire");
                break;

            case FEC_RADAR_CHANGEMODE: // do nothing
                strcat(label, " Changemode");
                break;

            default:
                // No emissions this time
                strcat(label, " OFF");
                break;
            }

            if (draw_pointer)
            {
                if (g_nShowDebugLabels bitand 0x04)
                    draw_pointer->SetLabel(label, draw_pointer->LabelColor());
                else
                {
                    sprintf(label, " ");
                    draw_pointer->SetLabel(label, draw_pointer->LabelColor());
                }
            }
        }

#endif
        return newMode;
    }

    assert(range);

    /*FEC_RADAR_OFF 0x00     // Radar always off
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
        SetRadarMode(step_search_mode);

    if (GetRadarMode() == FEC_RADAR_CHANGEMODE and
        step_search_mode >= FEC_RADAR_SEARCH_1)
        SetRadarMode(step_search_mode); // we are changing mode.. realy not off

    switch (GetRadarMode())
    {
    case FEC_RADAR_OFF:
        timetosearch = radarData->Timetosearch1 - skill;

        if (range <= radarData->Rangetosearch1 and not SEARCHtimer)
        {
            SEARCHtimer = SimLibElapsedTime;
        }
        else if (range >= radarData->Rangetosearch1 or
                 SimLibElapsedTime - SEARCHtimer > timetosearch + 6000.0f)
        {
            SEARCHtimer = 0;
        }

        if (range <= radarData->Rangetosearch1 and SEARCHtimer and
            SimLibElapsedTime - SEARCHtimer > timetosearch)
        {
            SEARCHtimer = SimLibElapsedTime;
            step_search_mode = FEC_RADAR_SEARCH_1;
            SetRadarMode(FEC_RADAR_SEARCH_1);
        }

        break;

    case FEC_RADAR_SEARCH_1:
        AQUIREtimer = SimLibElapsedTime;

        if (not SEARCHtimer)
        {
            SEARCHtimer = SimLibElapsedTime;
        }

        timetosearch = radarData->Timetosearch1 - skill;

        if (d and range <= radarData->Rangetosearch2 and
            SimLibElapsedTime - SEARCHtimer >= timetosearch)
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            step_search_mode = FEC_RADAR_SEARCH_2;
            SEARCHtimer = SimLibElapsedTime;
        }

        break;

    case FEC_RADAR_SEARCH_2:
        AQUIREtimer = SimLibElapsedTime;
        timetosearch = radarData->Timetosearch2 - skill;

        if (not SEARCHtimer)
        {
            SEARCHtimer = SimLibElapsedTime;
        }

        if (d and range <= radarData->Rangetosearch3 and
            SimLibElapsedTime - SEARCHtimer >= timetosearch)
        {
            step_search_mode = FEC_RADAR_SEARCH_3;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            SEARCHtimer = SimLibElapsedTime;
        }
        else if (not d) // no detection step search down
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            step_search_mode = FEC_RADAR_SEARCH_1;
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
            step_search_mode = FEC_RADAR_AQUIRE;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            AQUIREtimer = SimLibElapsedTime;
        }
        else if (not d) //  no detection step search down
        {
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            step_search_mode = FEC_RADAR_SEARCH_2;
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
            step_search_mode = FEC_RADAR_SEARCH_3;
        }
        else if (t and range <= radarData->Rangetoguide and
                 SimLibElapsedTime - AQUIREtimer >= timetoaquire)
        {
            step_search_mode = FEC_RADAR_GUIDE;
            SetRadarMode(FEC_RADAR_CHANGEMODE);
            return FEC_RADAR_GUIDE;
        }

        break;

    case FEC_RADAR_GUIDE:
        AQUIREtimer = SimLibElapsedTime;
        step_search_mode = FEC_RADAR_AQUIRE;

        if (not t)
            SetRadarMode(FEC_RADAR_CHANGEMODE);

        break;
    }


    /* else if (SimLibElapsedTime - AQUIREtimer > timetoaquire)
     {
    // KCK: Good operators could shoot before going to guide mode. Check skill and return TRUE
    if (
     GetRadarMode() == FEC_RADAR_AQUIRE and 
     rand()%100 < TeamInfo[GetOwner()]->airDefenseExperience - MINIMUM_EXP_TO_FIRE_PREGUIDE
    )
    {
     search_mode = FEC_RADAR_AQUIRE ;
     SetRadarMode(FEC_RADAR_GUIDE);
    }
    }
    */
    int out = GetRadarMode();

    if (out == FEC_RADAR_OFF)
        out = step_search_mode;

    return out;
}

int BattalionClass::GetVehicleDeagData(SimInitDataClass *simdata, int remote)
{
    static CampEntity ent;
    static int round;
    int i;

    // Reinitialize static vars upon query of first vehicle
    if (simdata->vehicleInUnit < 0)
    {
        simdata->vehicleInUnit = 0;
        ent = NULL;

        if (not remote)
        {
            simdata->ptIndex = GetDeaggregationPoint(0, &ent);

            if (simdata->ptIndex)
            {
                // Yuck  The first call returns only the list index, NOT a real point index.
                // To ensure we have at least one point we have to actually query for it
                // then reset again...
                simdata->ptIndex = GetDeaggregationPoint(0, &ent);
                ent = NULL;
                GetDeaggregationPoint(0, &ent);
            }

            round = 0;

            if (simdata->ptIndex == DPT_ERROR_NOT_READY)
                return -1;
            else if (simdata->ptIndex == DPT_ERROR_CANT_PLACE)
            {
                ShiAssert(0);
                KillUnit();
                return -1;
            }
        }
    }
    else
        simdata->vehicleInUnit++;

    // Three positioning schemes
    if (not remote)
    {
        if (deag_data) // Place in our last location
        {
            int vis;
            vis = GetNumVehicles(simdata->campSlot) - simdata->inSlot;
            simdata->x =
                deag_data->position_data[simdata->campSlot * 3 + vis - 1].x;
            simdata->y =
                deag_data->position_data[simdata->campSlot * 3 + vis - 1].y;
            simdata->z = 0.0F; // We don't store data for air units
            simdata->ptIndex = 0;
            simdata->heading =
                deag_data->position_data[simdata->campSlot * 3 + vis - 1]
                    .heading;
        }
        else if (simdata->ptIndex) // Place on a ground point, facing outward
        {
            float bx = simdata->x, by = simdata->y;
            // Find the next point
            simdata->ptIndex = GetDeaggregationPoint(simdata->campSlot, &ent);

            if (not simdata->ptIndex)
            {
                // Reuse the old points, but with an offset
                ent = NULL;
                GetDeaggregationPoint(simdata->campSlot, &ent); // Reset
                simdata->ptIndex =
                    GetDeaggregationPoint(simdata->campSlot, &ent);
                round++;
            }

            //ShiAssert( simdata->ptIndex ); // Point list with none of the point we wanted
            // HACK to tolerate bad data -- Shouldn't have to test this.
            if (simdata->ptIndex)
            {
                TranslatePointData(ent, simdata->ptIndex, &simdata->x,
                                   &simdata->y);
                // RV - Biker - Give some greater offset in X and Y
                //simdata->y += round*50.0F;
                simdata->y += round * ((rand() % 50) + 200.0f);
                simdata->x += round * ((rand() % 500) - 250.0f);
                // Face away from center - NOTE: may need to use different facing sceme by pt type
                simdata->heading =
                    (float)atan2(simdata->x - bx, simdata->y - by);
            }
            else
            {
                // We're stuck -- no data for the points we needed, so let the ground AI decide...
                simdata->heading = 45.0F * DTR * heading;
                FindVehiclePosition(simdata);
            }

            simdata->z = 0.0F;
        }
        else // KCK: Let the ground AI decide where to put them
        {
            simdata->heading = 45.0F * DTR * heading;
            FindVehiclePosition(simdata);
        }
    }

    // Determine skill (Sim only uses it for anti-air stuff right now, so bow to expedience)
    // if (GetRClass() == RCLASS_AIRDEFENSE)
    simdata->skill = ((TeamInfo[GetOwner()]->airDefenseExperience - 60) / 10) +
                     rand() % 3 - 1;
    // else
    // simdata->skill = ((TeamInfo[GetOwner()]->groundExperience - 60) / 10) + rand()%3 - 1;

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
    return MOTION_GND_AI;
}

int BattalionClass::GetUnitElement(void)
{
    Brigade brig = (Brigade)GetUnitParent();

    if (brig)
    {
        for (int i = 0; i < MAX_UNIT_CHILDREN; i++)
        {
            if (Id() == brig->GetElement(i))
                return i;
        }

        ShiAssert(0);
    }

    return 0;
}

// campsim experiment (starvemorale=, percentage points of morale per hour at 0 supply; 0 = stock): a battalion below half supply
// does not regain morale -- it loses it, in proportion to how far below half it is -- and a battalion whose morale has run out breaks
// (a broken unit takes the WITHDRAW tactic, runs at twice the speed and is tasked as reserve only). Stock: supply never feeds morale.
int g_nStarveMorale = 0, g_nStarveBreak = 30;

// campsim experiment (strikeshock=G[:KM], points of morale an hour; 0 = stock): a battalion loses morale while its own side's supply,
// production, depot, port, airbase or bridge objectives within KM (default 60) are damaged -- 'the rear is burning' -- in proportion to
// how much damage and how near, and it breaks under g_nStarveBreak. Stock: morale only changes when the unit itself is shot at.
int g_nStrikeShock = 0, g_nStrikeShockKm = 60;
static int sShockN = 0;
static short sShockX[2000], sShockY[2000];
static uchar sShockW[2000], sShockTeam[2000];
static CampaignTime sShockStamp = 0;

static void RefreshShockList(void)
{
    if (sShockStamp and TheCampaign.CurrentTime - sShockStamp < CampaignHours)
        return;

    sShockStamp = TheCampaign.CurrentTime;
    sShockN = 0;
    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o and sShockN < 2000; o = GetNextObjective(&oit))
    {
        int t = o->GetType();

        if (t not_eq TYPE_FACTORY and t not_eq TYPE_REFINERY and t not_eq TYPE_POWERPLANT and t not_eq TYPE_NUCLEAR and
            t not_eq TYPE_DEPOT and t not_eq TYPE_ARMYBASE and t not_eq TYPE_PORT and t not_eq TYPE_AIRBASE and t not_eq TYPE_BRIDGE)
            continue;

        int st = o->GetObjectiveStatus();

        if (st >= 75)
            continue;

        GridIndex x, y;
        o->GetLocation(&x, &y);
        sShockX[sShockN] = x;
        sShockY[sShockN] = y;
        sShockW[sShockN] = (uchar)(100 - st);
        sShockTeam[sShockN] = (uchar)o->GetTeam();
        sShockN++;
    }
}

int BattalionClass::RallyUnit(int minutes)
{
    int maxMorale, increase;

    if (not fullstrength)
        fullstrength = GetFullstrengthVehicles();

    if (fullstrength)
        maxMorale = (GetTotalVehicles() * 100) / fullstrength;
    else
        maxMorale = 0; // MLR 6/26/2004 - 0 er?

    if (g_nStrikeShock > 0 and IsBattalion() and not Broken())
    {
        RefreshShockList();
        GridIndex ux, uy;
        GetLocation(&ux, &uy);
        float press = 0.0F;

        for (int i = 0; i < sShockN; i++)
        {
            if (sShockTeam[i] not_eq GetTeam())
                continue;

            float d = Distance(ux, uy, sShockX[i], sShockY[i]);

            if (d < g_nStrikeShockKm)
                press += (sShockW[i] / 100.0F) * (1.0F - d / g_nStrikeShockKm);
        }

        if (press > 0.0F)
        {
            if (press > 2.0F)
                press = 2.0F;

            int lose = FloatToInt32(g_nStrikeShock * press * minutes / 60.0F);

            if (lose < 1)
                lose = 1;

            int m = GetUnitMorale() - lose;

            if (m < 1)
                m = 1;

            SetUnitMorale(m);

            if (m < g_nStarveBreak)
            {
                SetBroken(1);
                ChooseTactic();
            }

            return Broken();
        }
    }

    if (g_nStarveMorale > 0 and GetUnitSupply() < 50 and IsBattalion())
    {
        int lose = (g_nStarveMorale * (50 - GetUnitSupply()) * minutes) / (50 * 60);

        if (lose < 1)
            lose = 1;

        int m = GetUnitMorale() - lose;

        if (m < 1)
            m = 1;

        SetUnitMorale(m);

        if (m < g_nStarveBreak and not Broken())
        {
            SetBroken(1);
            ChooseTactic();
        }

        return Broken();
    }

    // Regain MORALE_REGAIN_RATE % of maxMorale each hour we've been waiting
    if (/* not Engaged() and */ GetUnitMorale() < maxMorale)
    {
        increase = (MORALE_REGAIN_RATE * minutes * maxMorale) / 6000;

        if (increase < 1)
            increase = 1;

        SetUnitMorale(GetUnitMorale() + increase);
    }

    if (GetUnitMorale() >= maxMorale)
    {
        SetUnitMorale(maxMorale);
        SetBroken(0);
    }

    return Broken();
}

// Note: getting the pointer clears the data
UnitDeaggregationData *BattalionClass::GetUnitDeaggregationData(void)
{
    UnitDeaggregationData *deagDataPtr = deag_data;
    deag_data = NULL;
    return deagDataPtr;
}

void BattalionClass::ClearDeaggregationData(void)
{
    if (deag_data)
    {
        delete deag_data;
    }

    deag_data = NULL;
}

int BattalionClass::GetDeaggregationPoint(int slot, CampEntity *installation)
{
    int pt = 0, type;
    static int last_SAM_pt, last_AAA_pt, last_support_pt, last_art_pt,
        ptListType, index = 0;

    if (not *installation)
    {
        // We're looking for a new list, so clear statics
        last_SAM_pt = last_AAA_pt = last_support_pt = last_art_pt = ptListType =
            index = 0;

        // Check if we care about placement
        if (not Moving())
        {
            // RV - Biker - Check if we want some special index type
            if (GetUnitClassData()->PtDataIndex)
            {
                ptListType = GetUnitClassData()->PtDataIndex;
            }
            else
            {
                if (GetUnitNormalRole() == GRO_AIRDEFENSE)
                {
                    ptListType = SAMListType;
                }
                else if (GetUnitNormalRole() == GRO_FIRESUPPORT)
                {
                    ptListType = ArtListType;
                }
            }
        }

        if (ptListType)
        {
            // Find the appropriate installation
            GridIndex x, y;
            Objective o;
            GetLocation(&x, &y);
            o = FindNearestObjective(x, y, NULL, 1);
            *installation = o;

            // Find the appropriate list
            if (o)
            {
                ObjClassDataType *oc = o->GetObjectiveClassData();
                index = oc->PtDataIndex;

                while (index)
                {
                    if (PtHeaderDataTable[index].type == ptListType)
                    {
                        // The first time we look, we just want to know if we have a list.
                        // Return now.
                        return index;
                    }

                    index = PtHeaderDataTable[index].nextHeader;
                }

                // RV - Biker - OK looks like we did not find AAAListType then search for SAMListType
                index = oc->PtDataIndex;

                while (index)
                {
                    if (PtHeaderDataTable[index].type == SAMListType)
                    {
                        return index;
                    }

                    index = PtHeaderDataTable[index].nextHeader;
                }
            }
        }
    }

    // We have a list
    if (index)
    {
        // We have a list, and want to find the correct point
        UnitClassDataType *uc = GetUnitClassData();
        VehicleClassDataType *vc = GetVehicleClassData(uc->VehicleType[slot]);

        // Check which type of point we're looking for
        if (ptListType == SAMListType and slot == uc->RadarVehicle)
            type = RadarPt;
        else if (ptListType == AAAListType and slot == uc->RadarVehicle)
            type = RadarPt;
        else if (ptListType == SAMListType and
                 (vc->Flags bitand VEH_IS_AIR_DEFENSE))
            type = SAMPt;
        else if (ptListType == AAAListType and
                 (vc->Flags bitand VEH_IS_AIR_DEFENSE))
            type = AAAPt;
        else if (ptListType == ArtListType and
                 (vc->Flags bitand VEH_IS_ARTILLERY))
            type = ArtilleryPt;
        else
            type = SupportPt;

        // Return the next point, if it's the base type
        // NOTE: Log error if we don't have enough points of this type

        // RV - Biker - Search for SAM pt
        if (last_SAM_pt and ptListType == SAMListType and type == SAMPt)
        {
            last_SAM_pt = pt = GetNextPt(last_SAM_pt);

            while (pt and PtDataTable[pt].type not_eq SAMPt)
            {
                last_SAM_pt = pt = GetNextPt(last_SAM_pt);
            }

            return pt;
        }

        // RV - Biker - Search for AAA pt
        if (last_AAA_pt and ptListType == AAAListType and type == AAAPt)
        {
            last_AAA_pt = pt = GetNextPt(last_AAA_pt);

            while (pt and PtDataTable[pt].type not_eq AAAPt)
            {
                last_AAA_pt = pt = GetNextPt(last_AAA_pt);
            }

            return pt;
        }

        // RV - Biker - Search for artillery pt
        if (last_art_pt and ptListType == ArtListType and type == ArtilleryPt)
        {
            last_art_pt = pt = GetNextPt(last_art_pt);

            while (pt and PtDataTable[pt].type not_eq ArtilleryPt)
            {
                last_art_pt = pt = GetNextPt(last_art_pt);
            }

            return pt;
        }

        // RV - Biker - Search for support pt
        if (last_support_pt and type == SupportPt)
        {
            last_support_pt = pt = GetNextPt(last_support_pt);

            while (pt and PtDataTable[pt].type not_eq SupportPt)
            {
                last_support_pt = pt = GetNextPt(last_support_pt);
            }

            return pt;
        }

        // RV - Biker - This is for the first vehicle in unit also for radar vehicles and if we sitch pt type
        pt = GetFirstPt(index);

        while (pt)
        {
            if (PtDataTable[pt].type == type)
            {
                if (ptListType == SAMListType and type == SAMPt)
                    last_SAM_pt = pt;

                if (ptListType == AAAListType and type == AAAPt)
                    last_AAA_pt = pt;

                if (ptListType == ArtListType and type == ArtilleryPt)
                    last_art_pt = pt;

                if (type == SupportPt)
                    last_support_pt = pt;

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

int BattalionClass::Reaction(CampEntity e, int knowledge, float range)
{
    int score = 0, neworders, enemy_threat_bonus = 1;
    CampEntity et = NULL; // enemy's target
    MoveType tmt, omt;
    GridIndex x, y, ex, ey;

    if (not e or e->IsObjective()) // Ignore objectives for target canidates
        return 0;

    // Some basic info on us.
    omt = GetMovementType();
    tmt = e->GetMovementType();
    neworders = GetUnitOrders();

    // Aircraft on ground are ignored (technically, we could shoot at them.. but..)
    if (e->IsFlight() and not((Flight)e)->Moving())
        return 0;

    // KCK HACK: Don't shoot at FAC aircraft.
    if (e->IsFlight() and ((Flight)e)->GetUnitMission() == AMIS_FAC)
        return 0;

    // Score their threat to us
    if (knowledge bitand FRIENDLY_DETECTED)
        enemy_threat_bonus++;

    if (knowledge bitand FRIENDLY_IN_RANGE)
        enemy_threat_bonus += 2;

    et = ((Unit)e)->GetCampTarget();

    // All units score vs player units
    if (e->IsPlayer())
    {
        //we just want to make sure we get some score, so we are at least considered as a target
        score += 1;
        //score += (GetAproxHitChance(tmt,0)*enemy_threat_bonus)/5;
    }

    // All units score vs enemy engaged with this unit
    if (et == this)
        score += (e->GetAproxHitChance(omt, 0) * enemy_threat_bonus) / 5;

    // Bonus if we can shoot them
    if (knowledge bitand ENEMY_IN_RANGE)
        score += (GetAproxHitChance(tmt, FloatToInt32(range / 2.0F)) + 4) / 5;

    // Bonus for them being our target
    GetUnitDestination(&x, &y);
    e->GetLocation(&ex, &ey);

    if (x == ex and y == ey and e->IsUnit())
        score += 2 + GetAproxHitChance(tmt, FloatToInt32(range / 2.0F)) / 5;

    // Now score for our ability to kill them, if we're on that sort of mission type
    switch (neworders)
    {
    case GORD_CAPTURE:
    case GORD_SECURE:

        // Added bonus for them being engaged with any unit
        if (et and et->IsUnit())
            score += (e->GetAproxHitChance(omt, 0) * enemy_threat_bonus) / 5;

        break;

    case GORD_AIRDEFENSE:

        // Added bonus for them attacking
        if (et and (tmt == Air or tmt == LowAir))
            score += (GetAproxHitChance(tmt, 0) * enemy_threat_bonus) / 5;

        break;

    case GORD_DEFEND:

        // Added bonus for them attacking
        if (((Unit)e)->Engaged())
            score += (e->GetAproxHitChance(omt, 0) * enemy_threat_bonus) / 5;

        break;

    case GORD_RESERVE:
    case GORD_SUPPORT:
    case GORD_REPAIR:
    case GORD_RECON:
    case GORD_RADAR:
        // The worst threat scores highest
        score += (e->GetAproxHitChance(omt, 0) * enemy_threat_bonus) / 5;
        break;

    default:
        break;
    }

    // Minimal reaction against broken units
    if (e->IsBattalion() and ((Unit)e)->Broken())
        score = 1;

    return score;
}

int BattalionClass::ChooseTactic(void)
{
    int priority = 0, tid;
    {
        extern int gAudit2D[16];
        extern bool g_bUnitLogicFixes;
        if (g_bUnitLogicFixes)
            haveWeaps = -1;
        else if (haveWeaps >= 0)
            gAudit2D[9]++;
    }

    tid = FirstGroundTactic;

    while ((tid < FirstGroundTactic + GroundTactics) and (priority < 2))
    {
        priority = CheckTactic(tid) + rand() % 2;

        if (priority < 2)
            tid++;
    }

    if (tid not_eq GetTactic())
        SetOrdered(1);

    // Make Adjustments due to tactic
    if (tid == GTACTIC_WITHDRAW)
    {
        SetAssigned(0);

        if (GetUnitTactic() not_eq GTACTIC_WITHDRAW)
        {
            Objective o;
            Brigade brigade;

            // Check for objective abandonment (possibly only if we're nearby)
            if (GetUnitOrders() == GORD_DEFEND and ourObjDist < 5)
            {
                o = GetUnitObjective();

                if (o)
                    o->SetAbandoned(1);
            }

            //MonoPrint ("Retreating\n");

            SetRetreating(1);
            // Re-request orders from our brigade, if we have one
            brigade = (Brigade)GetUnitParent();

            if (brigade)
                // Force the brigade to reassign us immediately
                brigade->SetLastCheck(0);
            else
            {
                // Otherwise, retreat as best we can
                o = FindRetreatPath(this, 3, 0);

                if (o)
                    SetUnitOrders(GORD_RESERVE, o->Id());
            }
        }
    }

#ifdef ROBIN_DEBUG

    if (GetUnitTactic() not_eq tid and TrackingOn[GetCampID()] or
        (GetUnitParent() and TrackingOn[GetUnitParent()->GetCampID()]))
    {
        CampEntity target = (CampEntity)GetTarget();
        MonoPrint("Battalion %d (%s) chose tactic %s vs %d.\n", GetCampID(),
                  OrderStr[GetUnitOrders()], TacticsTable[tid].name,
                  (target) ? target->GetCampID() : 0);
    }

#endif
    SetUnitTactic(tid);

    return tid;
}

int BattalionClass::CheckTactic(int tid)
{
    if (haveWeaps < 0)
    {
        GridIndex x, y, dx, dy;
        Objective o;
        FalconEntity *e = GetTarget();

        if (Engaged() and not e)
            SetEngaged(0);

        if (GetUnitSupply() > 30)
            haveWeaps = 1;
        else
            haveWeaps = 0;

        GetLocation(&x, &y);
        o = GetUnitObjective();
        ourObjOwner = 0;

        if (o and o->GetTeam() == GetTeam())
            ourObjOwner = 1;

        if (o)
            o->GetLocation(&dx, &dy);
        else
            GetUnitDestination(&dx, &dy);

        ourObjDist = FloatToInt32(Distance(x, y, dx, dy));
    }

    if (not CheckUnitType(tid, GetDomain(), GetType()))
        return 0;

    if (not CheckTeam(tid, GetTeam()))
        return 0;

    if (not CheckEngaged(tid, Engaged()))
        return 0;

    if (not CheckCombat(tid, Combat()))
        return 0;

    if (not CheckLosses(tid, Losses()))
        return 0;

    if (not CheckRetreating(tid, Retreating()))
        return 0;

    if (not CheckAction(tid, GetUnitOrders()))
        return 0;

    if (not CheckOwned(tid, ourObjOwner))
        return 0;

    if (not CheckRange(tid, ourObjDist))
        return 0;

    // if ( not CheckDistToFront(tid,ourFrontDist))
    // return 0;
    if (not CheckStatus(tid, Broken()))
        return 0;

    if (not CheckOdds(tid, GetOdds()))
        return 0;

    if (CheckWeapons(tid) == 1 and not haveWeaps)
        return 0;

    if (not CheckRole(tid, GetUnitNormalRole()))
        return 0;

    if (CheckSpecial(tid) == 1 and GetUnitParentID() == FalconNullId)
        return 0; // Check if part of a brigade

    if (CheckSpecial(tid) == 2 and
        TeamInfo[GetTeam()]->GetGroundAction()->actionType not_eq
            GACTION_OFFENSIVE)
        return 0; // KCK Check if our offensive's started yet.

    // Refused() means our request was refused. These are no longer valid tactics
    if (not CheckAirborne(tid, not Refused()))
        return 0;

    if (not CheckMarine(tid, not Refused()))
        return 0;

    return GetTacticPriority(tid);
}

float BattalionClass::AdjustForSupply(void)
{
    float fuel = 1.0F;

    if (g_nFuelFight > 0 and g_nFuelSlowAt > 0 and FuelTankUnit(this))
        fuel = 1.0F - ((float)g_nFuelFight / 100.0F) * (1.0F - (FuelTankFactor(GetCampID()) - (float)g_nFuelMinSpeed / 100.0F) / (1.0F - (float)g_nFuelMinSpeed / 100.0F));

    return (supply / 100.0F) * ((100 - fatigue) / 100.0F) * (morale / 100.0F) * fuel *
           GroundExperienceAdjustment(GetOwner());
}

void BattalionClass::SimSetLocation(float x, float y, float z)
{
    GridIndex cx, cy, nx, ny;

    // Check if battalion has moved, or needs to do detection
    GetLocation(&cx, &cy);
    // sfr: xy order
    //nx = SimToGrid(y);
    //ny = SimToGrid(x);
    ::vector pos = {x, y};
    ConvertSimToGrid(&pos, &nx, &ny);

    if (cx not_eq nx or cy not_eq ny)
    {
        SetPosition(x, y, z);
        //MakeCampBaseDirty (DIRTY_POSITION, DDP[90].priority);
        MakeCampBaseDirty(DIRTY_POSITION, SEND_SOON);
        //MakeCampBaseDirty (DIRTY_ALTITUDE, DDP[91].priority);
        MakeCampBaseDirty(DIRTY_ALTITUDE, SEND_SOON);
        SetUnitNextMove();
        SetUnitLastMove(Camp_GetCurrentTime());
        DetectOnMove();
    }

    // Currently, we're going to assume we'll do detection on Campaign thread
}

void BattalionClass::GetRealPosition(float *x, float *y, float *z)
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
        ;
        return;
    }

    speed = (float)GetUnitSpeed() * KPH_TO_FPS;
    dist = speed * movetime;
    heading = h * 45.0F * DTR;
    mlSinCos(&sincos, heading);
    *x = XPos() + dist * sincos.cos;
    *y = YPos() + dist * sincos.sin;
    *z = TheMap.GetMEA(*x, *y);
}

void BattalionClass::HandleRequestReceipt(int type, int them, VU_ID flight)
{
    switch (type)
    {
    case AMIS_AIRCAV:
        SetCargoId(flight);
        break;

    default:
        break;
    }
}

CampaignTime BattalionClass::GetMoveTime(void)
{
    if (last_move and TheCampaign.CurrentTime > last_move)
        return TheCampaign.CurrentTime - last_move;

    last_move = TheCampaign.CurrentTime;

    return 0;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::SetFullStrength(uchar fs)
{
    fullstrength = fs;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::SetUnitMorale(int m)
{
    if (m > 100)
        m = 100;

    if (m < 0)
        m = 0;

    morale = m;
    MakeBattalionDirty(DIRTY_MORALE, DDP[92].priority);
    // MakeBattalionDirty (DIRTY_MORALE, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::SetUnitFatigue(int f)
{
    if (f > 100)
        f = 100;

    if (f < 0)
        f = 0;

    fatigue = f;
    MakeBattalionDirty(DIRTY_FATIGUE, DDP[93].priority);
    // MakeBattalionDirty (DIRTY_FATIGUE, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::SetUnitSupply(int s)
{
    if (s > 100)
        s = 100;

    if (s < 0)
        s = 0;

    supply = s;
    MakeBattalionDirty(DIRTY_SUPPLY, DDP[94].priority);
    // MakeBattalionDirty (DIRTY_SUPPLY, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::MakeBattalionDirty(Dirty_Battalion bits, Dirtyness score)
{
    if ((not IsLocal()) or (VuState() not_eq VU_MEM_ACTIVE))
    {
        return;
    }

    if (not IsAggregate() and (score not_eq SEND_RELIABLEANDOOB))
    {
        score = static_cast<Dirtyness>(score << 4);
    }

    dirty_battalion or_eq bits;

    MakeDirty(DIRTY_BATTALION, score);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::WriteDirty(unsigned char **stream)
{
    unsigned char *ptr;

    ptr = *stream;

    //MonoPrint ("  BC %08x", dirty_battalion);

    // Encode it up
    // dirty bits
    *(uchar *)ptr = (uchar)dirty_battalion;
    ptr += sizeof(uchar);

    if (dirty_battalion bitand DIRTY_SUPPLY)
    {
        *(Percentage *)ptr = supply;
        ptr += sizeof(Percentage);
    }

    if (dirty_battalion bitand DIRTY_MORALE)
    {
        *(Percentage *)ptr = morale;
        ptr += sizeof(Percentage);
    }

    if (dirty_battalion bitand DIRTY_FATIGUE)
    {
        *(Percentage *)ptr = fatigue;
        ptr += sizeof(Percentage);
    }

    /*
    if (dirty_battalion bitand DIRTY_SMALLPATH){
     // this call updates stream
     path->Save(stream);
    }*/

    dirty_battalion = 0;
    //sfr: was buggy here, were not updating stream
    *stream = ptr;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void BattalionClass::ReadDirty(VU_BYTE **stream, long *rem)
{
    unsigned char bits;

    memcpychk(&bits, stream, sizeof(unsigned char), rem);


    if (bits bitand DIRTY_SUPPLY)
    {
        memcpychk(&supply, stream, sizeof(Percentage), rem);
    }

    if (bits bitand DIRTY_MORALE)
    {
        memcpychk(&morale, stream, sizeof(Percentage), rem);
    }

    if (bits bitand DIRTY_FATIGUE)
    {
        memcpychk(&fatigue, stream, sizeof(Percentage), rem);
    }

    // sfr: dirty smallpath: recompute it
    if (bits bitand DIRTY_SMALLPATH)
    {
        short x, y, nx, ny;
        GetLocation(&x, &y);
        GetUnitDestination(&nx, &ny);

        if ((x not_eq nx) and (y not_eq ny))
        {
            GetUnitGridPath(path, x, y, nx, ny);
            SetMoving(1);
        } /*

 delete path;
 path = new SmallPathClass(stream, rem);
 */
    }
}
