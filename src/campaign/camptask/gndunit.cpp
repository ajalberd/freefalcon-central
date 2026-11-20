#include <stdio.h>
#include <conio.h>
#include <stddef.h>
#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <math.h>
#include <float.h>
#include "cmpglobl.h"
#include "listadt.h"
#include "campcell.h"
#include "campterr.h"
#include "asearch.h"
#include "path.h"
#include "find.h"
#include "campaign.h"
#include "update.h"
#include "loadout.h"
#include "gndunit.h"
#include "team.h"
#include "gtm.h"
#include "msginc/gndtaskingmsg.h"
#include "aiinput.h"
#include "mission.h"
#include "classtbl.h"
#include "aircrft.h"
#include "falcsess.h"
#include <map>
#include <vector>

//sfr: buffer checks
#include "invalidbufferexception.h"


// ============================================
// Externals
// ============================================

extern int HDelta[7];
extern MissionDataType MissionData[AMIS_OTHER];
extern int FriendlyTerritory(GridIndex x, GridIndex y, int team);
extern int maxSearch;

#ifdef DEBUG
#include "campstr.h"
extern DWORD gAverageBattalionDetectionTime;
extern int gBattalionDetects;
#define LOG_ERRORS
#endif DEBUG

#ifdef CAMPTOOL
// Renaming tool stuff
extern VU_ID_NUMBER RenameTable[65536];
extern int gRenameIds;
#endif

// KCK: Move to AIInput eventually
#define MIN_RETREAT_DISTANCE_IF_BEHIND_LINES 20 // In km

// ============================================
// Prototypes
// ============================================

int RequestAirborneTransport(Unit u);
int RequestMarineTransport(Unit u);
int GroundReachable(Unit u, Objective o);

// ==================================
// Some module globals - to save time
// ==================================

extern int haveWeaps;
extern int ourRange;
extern int theirDomain;

extern FILE *save_log, *load_log;

extern int start_save_stream, start_load_stream;

// ============================================
// Globals
// ============================================

int OrderPriority[GORD_LAST] = {2, 10, 9, 8, 8, 7, 6, 4, 4, 4, 5, 3};

// ============================================
// Ground Unit class
// ============================================

// constructors
GroundUnitClass::GroundUnitClass(ushort type, VU_ID_NUMBER id)
    : UnitClass(type, id)
{
    orders = 0;
    division = 0;
    pobj = FalconNullId;
    sobj = FalconNullId;
    aobj = FalconNullId;
    dirty_ground_unit = 0;
}

GroundUnitClass::GroundUnitClass(VU_BYTE **stream, long *rem)
    : UnitClass(stream, rem)
{
    Objective o;

    if (load_log)
    {
        fprintf(load_log, "%08x GroundUnitClass ", *stream - start_load_stream);
        fflush(load_log);
    }

    dirty_ground_unit = 0;
    memcpychk(&orders, stream, sizeof(uchar), rem);
    memcpychk(&division, stream, sizeof(short), rem);
    memcpychk(&aobj, stream, sizeof(VU_ID), rem);
#ifdef DEBUG
    aobj.num_ and_eq 0xffff;
#endif
    o = FindObjective(aobj);

    // Find Secondary objective from actual
    if (o and not o->IsSecondary() and not o->IsPrimary())
        o = o->GetObjectiveParent();

    if (o)
        sobj = o->Id();
    else
        sobj = FalconNullId;

    // Find Primary objective from seconday
    if (o and not o->IsPrimary())
        o = o->GetObjectiveParent();

    if (o)
        pobj = o->Id();
    else
        pobj = FalconNullId;
}

GroundUnitClass::~GroundUnitClass(void)
{
}

int GroundUnitClass::SaveSize(void)
{
    return UnitClass::SaveSize() + sizeof(uchar) + sizeof(VU_ID) +
           sizeof(short);
}

int GroundUnitClass::Save(VU_BYTE **stream)
{
    UnitClass::Save(stream);

    if (save_log)
    {
        fprintf(save_log, "%08x GroundUnitClass ", *stream - start_save_stream);
        fflush(save_log);
    }

    memcpy(*stream, &orders, sizeof(uchar));
    *stream += sizeof(uchar);
    memcpy(*stream, &division, sizeof(short));
    *stream += sizeof(short);
#ifdef CAMPTOOL

    if (gRenameIds)
        aobj.num_ = RenameTable[aobj.num_];

#endif
    memcpy(*stream, &aobj, sizeof(VU_ID));
    *stream += sizeof(VU_ID);
    return GroundUnitClass::SaveSize();
}

// event handlers
int GroundUnitClass::Handle(VuFullUpdateEvent *event)
{
    // copy data from temp entity to current entity
    GroundUnitClass *tmp_ent = (GroundUnitClass *)(event->expandedData_.get());

    orders = tmp_ent->orders;
    aobj = tmp_ent->aobj;
    sobj = tmp_ent->sobj;
    pobj = tmp_ent->pobj;
    return (UnitClass::Handle(event));
}

MoveType GroundUnitClass::GetMovementType(void)
{
    UnitClassDataType *uc;

    /* if (GetUnitTactic() == GTACTIC_MOVE_AIRBORNE)
     return LowAir;
     else if (GetUnitTactic() == GTACTIC_MOVE_MARINE)
     return Naval;
     */
    uc = GetUnitClassData();

    ShiAssert(uc);

    return uc->MovementType;
}

// This returns the best possible movement type between these two objectives
MoveType GroundUnitClass::GetObjMovementType(Objective o, int n)
{
    float cost, acost;
    UnitClassDataType *uc;
    MoveType amt;

    if (GetSType() not_eq STYPE_UNIT_AIRMOBILE and
        GetSType() not_eq STYPE_UNIT_MARINE)
        return GetMovementType();

    uc = GetUnitClassData();

    if (not uc)
        return Tracked;

    amt = uc->MovementType;
    cost = o->GetNeighborCost(n, amt);

    if (GetSType() == STYPE_UNIT_AIRMOBILE)
        amt = LowAir;

    if (GetSType() == STYPE_UNIT_MARINE)
        amt = Naval;

    acost = o->GetNeighborCost(n, amt);

    if (acost < cost)
        return amt;

    return uc->MovementType;
}

// Detects other units. Returns 0 if nothing detected, 1 if detected, -1 on error (movement blocked)
int GroundUnitClass::DetectOnMove(void)
{
    Objective o;
    Team who;
    float d;
    int combat = 0, retval = 0, spot = 0, estr = 0, capture, nomove = 0;
    GridIndex x, y;

    // Check for collision vs enemy units
    retval = ChooseTarget();

    if (retval < 0)
        return -1;

    // Check if our offensive has started yet.
    // Defense-in-depth: guard against a country that resolves to an unloaded team slot
    // (TeamInfo[team] == NULL) instead of dereferencing a NULL team.
    Team myTeam = GetTeam();

    if (retval and GetUnitCurrentRole() == GRO_ATTACK and myTeam < NUM_TEAMS and
        TeamInfo[myTeam] and
        TheCampaign.CurrentTime <
            TeamInfo[myTeam]->GetGroundAction()->actionTime)
        return -1;

    // Skip detection every third move until in enemy territory
    who = GetTeam();
    GetLocation(&x, &y);

    if (not(GetUnitMoved() % 3) and FriendlyTerritory(x, y, who))
        return 0;

    // Now check vs enemy objectives for detection purposes
#ifdef VU_GRID_TREE_Y_MAJOR
    VuGridIterator detit(ObjProxList, YPos(), XPos(),
                         (BIG_SCALAR)GridToSim(MAX_GROUND_SEARCH));
#else
    VuGridIterator detit(ObjProxList, XPos(), YPos(),
                         (BIG_SCALAR)GridToSim(MAX_GROUND_SEARCH));
#endif
    o = (Objective)detit.GetFirst();

    while (o)
    {
        if (o->GetTeam() not_eq who)
        {
            capture = 0;
            DetectVs(o, &d, &combat, &spot, &capture, &nomove, &estr);

            if (nomove)
                return -1;

            // SupportNoCapture (cfg, campsim supnocap=1, off = stock): artillery and air-defence battalions do not take ground. Stock
            // flips an objective to any unit that steps into its cell; with guns and air defence following the front they retook
            // towns behind it (campsim: AdFollowFront raised the North's captures by 34%, mostly in passing, and Blue's win came 21 h
            // later; DPRK guns sat on Kaesong capturing it).
            {
                extern bool g_bSupportNoCapture;

                if (capture and g_bSupportNoCapture and IsBattalion() and
                    (GetUnitNormalRole() == GRO_FIRESUPPORT or GetUnitNormalRole() == GRO_AIRDEFENSE))
                {
                    extern int gSupNoCap[NUM_TEAMS];
                    gSupNoCap[GetTeam() % NUM_TEAMS]++;
                    capture = 0;
                }
            }

            if (capture)
            {
                Team oldTeam = o->GetTeam();

                // campsim experiment (garblock=1, off = stock): a defender in the objective's own cell holds
                // it. Stock flips the objective to whoever walks in, so a garrison cannot hold a town at all:
                // measured on save1 with defendon=1 (88% of DEFEND battalions on their objective's cell) the
                // towns still fell at the stock rate.
                {
                    extern bool g_bGarrisonBlocks;

                    if (g_bGarrisonBlocks)
                    {
                        GridIndex ox, oy;
                        int held = 0;

                        o->GetLocation(&ox, &oy);

                        VuListIterator hit(AllUnitList);
                        Unit h = GetFirstUnit(&hit);

                        while (h and not held)
                        {
                            if (h->IsBattalion() and h->GetTeam() == oldTeam and not h->Broken())
                            {
                                GridIndex hx, hy;

                                h->GetLocation(&hx, &hy);

                                if (abs((int)hx - (int)ox) <= 1 and abs((int)hy - (int)oy) <= 1)
                                    held = 1;
                            }

                            h = GetNextUnit(&hit);
                        }

                        if (held)
                            capture = 0;
                    }
                }

                if (capture)
                    CaptureObjective(o, GetOwner(), this);

                if (not capture)
                {
                    o = (Objective)detit.GetNext();
                    continue;
                }

                // campsim experiment (counterloss=KM, 0 = stock): the defenders of an objective that just
                // fell go back for it. Stock only re-checks the counter-attack branch in
                // BattalionClass::PickFinalLocation when a unit's orders change, so a battalion ordered to
                // defend a town it then loses sits beside it for the rest of the war (save1's 2nd Infantry
                // at Sunch'ang: captured at h55, ordered to defend, 1 km short; one DPRK battalion retook it
                // at h71 and the defender was never re-tasked).
                {
                    extern float g_fCounterLossKm;

                    if (g_fCounterLossKm > 0.0F)
                    {
                        GridIndex ox, oy;

                        o->GetLocation(&ox, &oy);

                        VuListIterator dit(AllUnitList);
                        Unit def = GetFirstUnit(&dit);

                        while (def)
                        {
                            if (def not_eq this and def->IsBattalion() and
                                    def->GetTeam() == oldTeam and
                                    def->GetUnitObjectiveID() == o->Id() and
                                    def->GetUnitOrders() == GORD_DEFEND)
                            {
                                GridIndex ux, uy;
                                const int r = (int)(g_fCounterLossKm + 0.5F);

                                def->GetLocation(&ux, &uy);

                                // campaign cells are 1 km: stay within the knob's range
                                if (abs((int)ux - (int)ox) <= r and abs((int)uy - (int)oy) <= r)
                                    def->SetUnitOrders(GORD_CAPTURE, o->Id());
                            }

                            def = GetNextUnit(&dit);
                        }
                    }
                }

                if (not Parent())
                {
                    Unit parent = GetUnitParent();
                    ShiAssert(parent);

                    if (parent) // JB 010710 CTD
                        parent->SetOrdered(1);
                }
            }
        }

        o = (Objective)detit.GetNext();
    }

    return retval;
}
// 2000-11-17 THIS FUNCTION WAS BROUGHT BACK TO ITS ORIGINAL STATE. THE CODE I ADDED WAS WORKING AS EXPECTED.

int g_nTargetInRange = 0;   // TargetInRange (campsim tgtrange=1, cfg "TargetInRange"): see ChooseTarget
int gTgtSwitch[8] = {0};    // campsim: picks switched to an enemy in weapon range, per team
int g_nZoc = 0;             // ZoneOfControl (campsim zoc=1, cfg "ZoneOfControl"): see ChooseTarget
int gZocStops[8] = {0};     // campsim ZOC readout: steps stopped by a zone of control, per team
int gZocWhy[8][2] = {{0}};  // ... [0] only the enemy could shoot us, [1] we could shoot it
float gZocKm[8][2] = {{0}}; // ... sum of km to the nearest enemy that stopped us
int gZocRetarget[8] = {0};  // zoc=2: stops that switched the target to the enemy that stopped us
int Detected(Unit u, FalconEntity *e, float *range);

int GroundUnitClass::ChooseTarget(void)
{
    FalconEntity *artTarget, *react_against = NULL, *air_react_against = NULL;
    CampEntity e;
    float d, react_distance, air_react_distance;
    int react, best_reaction = 1, best_air_react = 1, combat, retval = 0,
               pass = 0, spot = 0, estr = 0, capture = 0, nomove = 0;
    int search_dist;
    int groundCombat = 0, anyInRange = 0; // campsim FIRECOST
    float nearestEnemy = 9999.0F;
    int zocHit = 0, zocDet = 0, zocWe = 0;
    CampEntity inEnt = NULL; // TargetInRange: the best ground enemy we can shoot
    int inReact = 0;
    float inD = 9999.0F;
    float zocKm = 0.0F;
    CampEntity zocEnt = NULL;
    const bool zocMover = g_nZoc and IsBattalion() and not Broken() and not Retreating() and
                          GetUnitNormalRole() not_eq GRO_FIRESUPPORT and GetUnitNormalRole() not_eq GRO_AIRDEFENSE;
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
    // CalculateSOJ(detit); 2002-02-19 REMOVED BY S.G. eFalcon 1.10 SOJ code removed

    e = (CampEntity)detit.GetFirst();

    while (e)
    {
        if (GetRoE(who, e->GetTeam(), ROE_GROUND_FIRE) == ROE_ALLOWED)
        {
            combat = 0;
            const int nomoveWas = nomove;
            react = DetectVs(e, &d, &combat, &spot, &capture, &nomove, &estr);

            // campsim SAMEHEX: a step blocked by an enemy battalion in the same cell, by the blocker's role
            if (nomove and not nomoveWas and e->IsBattalion())
            {
                extern int gSameHex[NUM_TEAMS][3];
                const int r = ((Unit)e)->GetUnitNormalRole();
                gSameHex[GetTeam() % NUM_TEAMS][r == GRO_AIRDEFENSE ? 0 : r == GRO_FIRESUPPORT ? 1 : 2]++;
            }
            zocDet = g_nZoc and zocMover and not e->IsFlight() ? Detected(this, e, &d) : 0;

            if (not e->IsFlight() and e->IsUnit())
            {
                if (combat)
                    anyInRange = 1;

                if (combat and react > 0 and (react > inReact or (react == inReact and d < inD)))
                    inEnt = e, inReact = react, inD = d;

                // ZoneOfControl (zoc=1, off = stock): a battalion on the move that is in contact with an enemy battalion -- either can
                // shoot the other -- stops and fights instead of walking past (stock stops only for an enemy in the same 1 km cell).
                // The mover is exempt when it is fire support, air defence, broken or retreating; an enemy that is fire support, air
                // defence or broken exerts no zone, so long-range guns do not pin everything.
                if (g_nZoc and zocMover and e->IsBattalion() and e->OnGround() and not((Unit)e)->Broken() and
                    ((Unit)e)->GetUnitNormalRole() not_eq GRO_FIRESUPPORT and ((Unit)e)->GetUnitNormalRole() not_eq GRO_AIRDEFENSE and
                    GetRoE(who, e->GetTeam(), ROE_GROUND_FIRE) == ROE_ALLOWED and
                    (combat or (g_nZoc == 1 and (zocDet bitand FRIENDLY_IN_RANGE))))
                {
                    if (not zocHit or d < zocKm)
                        zocKm = d, zocWe = combat ? 1 : 0, zocEnt = combat ? e : zocEnt;

                    zocHit = 1;
                }

                if (d < nearestEnemy)
                    nearestEnemy = d;
            }

            if (not e->IsFlight() and react >= best_reaction and
                d < react_distance)
            {
                // React vs a ground/Naval target
                best_reaction = react;
                react_distance = d;
                react_against = e;
                groundCombat = combat;
                SetEngaged(1);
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
                {
                    SetEmitting(1);

                    // 2002-03-22 ADDED BY S.G. Since someone else was searching for us (that's why we were off), make sure the next radar step will be FEC_RADAR_AQUIRE
                    if (GetRadarMode() < FEC_RADAR_AQUIRE and
                        GetRadarMode() not_eq FEC_RADAR_SEARCH_100)
                    {
                        SetStepSearchMode(FEC_RADAR_AQUIRE);
                        SetRadarMode(FEC_RADAR_CHANGEMODE);
                        SetAQUIREtimer(SimLibElapsedTime);
                        SetSEARCHtimer(SimLibElapsedTime);
                    }
                }

                SetEngaged(1);
                SetCombat(combat);
            }
        }

        e = (CampEntity)detit.GetNext();
    }

    // TargetInRange (tgtrange=1, off = stock): stock keeps the enemy with the highest reaction score and only then the nearest, so a
    // battalion in the same cell as an enemy often picks a higher-scoring one 30 km away and never fights the one beside it (campsim
    // CLOSEPAIR: enemy pairs within 2 km target each other ~10% of the time). With the switch, an enemy within weapon range wins.
    if (g_nTargetInRange and inEnt and react_against not_eq inEnt)
    {
        react_against = inEnt;
        react_distance = inD;
        groundCombat = 1;
        SetEngaged(1);
        SetCombat(1);
        gTgtSwitch[GetTeam() % 8]++;
    }

    SetOdds((GetTotalVehicles() * 10) / (estr + 10));

    // campsim FIRECOST: how often the ground target picked is in weapon range, and how often an air target then clears the flag
    if (react_against and IsBattalion() and GetCampID() >= 0 and GetCampID() < MAX_CAMP_ENTITIES)
    {
        extern float gFireAcct[][16];
        float *fa = gFireAcct[GetCampID()];
        fa[8] += 1.0F, fa[9] += groundCombat ? 1.0F : 0.0F, fa[10] += (groundCombat and not Combat()) ? 1.0F : 0.0F;
        fa[11] += react_distance;
        fa[12] += anyInRange ? 1.0F : 0.0F, fa[13] += (anyInRange and not groundCombat) ? 1.0F : 0.0F;

        if (nearestEnemy < 9000.0F)
            fa[14] += nearestEnemy, fa[15] += 1.0F;
    }

    /* This is outdated by the check vs deaggregated flights above
    // Check vs all players if we're an airdefense thingy, capible of at least some range
    if (GetAproxWeaponRange(LowAir))
    {
    FalconSessionEntity *session;
    VuSessionsIterator sit(FalconLocalGame);
    session = (FalconSessionEntity*) sit.GetFirst();
    while (session)
    {
    AircraftClass *player = (AircraftClass*) session->GetPlayerEntity();
    if (player and GetRoE(who,session->GetTeam(),ROE_AIR_FIRE) == ROE_ALLOWED and player->IsAirplane())
    {
    combat = 0;
    react = DetectVs(player,&d,&combat,&spot,&capture,&nomove,&estr);
    if (react >= best_air_react and d < air_react_distance)
    {
    best_air_react = react;
    air_react_distance = d;
    air_react_against = player;
    SetEngaged(1);
    SetCombat(combat);
    }
    }
    session = (FalconSessionEntity*) sit.GetNext();
    }
    }
     */

    if (not Parent() and best_reaction > 1)
        EngageParent(this, react_against);

#ifdef DEBUG
    gBattalionDetects++;
    gAverageBattalionDetectionTime =
        (gAverageBattalionDetectionTime * (gBattalionDetects - 1) +
         GetTickCount() - timec) /
        gBattalionDetects;
#endif

    if (air_react_against)
    {
        // KCK: Yet another reason to make this whole function Battalion ONLY
        ShiAssert(IsBattalion());
        ((Battalion)this)->SetAirTarget(air_react_against);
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
             orders == GORD_SUPPORT)
    {
        // Keep blowing away this target until the target gets out of range, disengages, or we get new orders
        // (Target will get reset after a null DoCombat result)
        SetTarget(artTarget);
        SetTargeted(1);
        SetEngaged(1);
        SetCombat(1);
        return -1; // We want to sit here and shoot until we can't any longer
    }

    // zoc=2: stop only for an enemy we can shoot, and shoot the one that stopped us (zoc=1 also stopped for an enemy that could only
    // shoot us, and left the unit's pick -- often a farther, out-of-range unit -- as its target, so it stopped without firing)
    if (g_nZoc >= 2 and zocHit and Moving() and zocEnt and react_against not_eq zocEnt)
    {
        SetTarget(zocEnt);
        SetTargeted(0);
        SetEngaged(1);
        SetCombat(1);
        gZocRetarget[GetTeam() % 8]++;
    }

    if (zocHit and Moving())
    {
        gZocStops[GetTeam() % 8]++;
        gZocWhy[GetTeam() % 8][zocWe]++, gZocKm[GetTeam() % 8][zocWe] += zocKm;
        nomove = 1;
    }

    if (nomove)
        return -1;

    return retval;
}

/* 2001-03-31 COMMENTED OUT BY S.G. TOO MANY CHANGES TO TRACK THEM ALL
   int GroundUnitClass::DetectVs (AircraftClass *ac, float *d, int *combat, int *spot, int *capture, int *nomove, int *estr)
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

int GroundUnitClass::DetectVs(AircraftClass *ac, float *d, int *combat,
                              int *spot, int *capture, int *nomove, int *estr)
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

/* 2001-03-31 COMMENTED OUT BY S.G. TOO MANY CHANGES TO TRACK THEM ALL
   int GroundUnitClass::DetectVs (CampEntity e, float *d, int *combat, int *spot, int *capture, int *nomove, int *estr)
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
 if (det bitand FRIENDLY_IN_RANGE and ((Unit)e)->GetTargetID() == Id())
 *estr += ((Unit)e)->GetTotalVehicles();
 if (det bitand ENEMY_SAME_HEX)
 {
 if (e->IsBattalion())
 *nomove = 1; // retval = -1;
 if (e->IsObjective())
 *capture = 1;
 }

 return react;
 }
 */
int GroundUnitClass::DetectVs(CampEntity e, float *d, int *combat, int *spot,
                              int *capture, int *nomove, int *estr)
{
    int react, det;

    det = Detected(this, e, d);

    // Artscout - 2026 (g_bWaterObjectiveFix, off = stock): capture needs the unit in the objective's own
    // 1 km cell, but ports, coastal plants and some river objectives sit on cells a ground unit cannot
    // enter -- so they could never be taken, and the battalions sent at them retried a path to them
    // every tick forever (campsim MOVE log: 5 battalions stuck beside Wonsan's coastal plant #615).
    // Such an objective is taken from the next cell.
    {
        extern bool g_bWaterObjectiveFix;

        if (g_bWaterObjectiveFix and e->IsObjective() and *d < 2.5F)
        {
            GridIndex ox, oy;
            e->GetLocation(&ox, &oy);

            if (GetMovementCost(ox, oy, GetMovementType(), PATH_ROADOK, Here) > MAX_COST) // roads/bridges count as enterable
                *capture = 1;
        }
    }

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
                (not e->IsFlight() or
                 CanItIdentify(
                     this, e, *d,
                     e->GetMovementType()))); // 2002-02-11 MODIFIED BY S.G. Say 'identified if it's not a flight or it has the hability to identify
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

    extern bool g_bUnitLogicFixes;
    if (det bitand FRIENDLY_IN_RANGE and not e->IsUnit() and not g_bUnitLogicFixes)
    { extern int gAudit2D[16]; gAudit2D[10]++; }
    if (det bitand FRIENDLY_IN_RANGE and (not g_bUnitLogicFixes or e->IsUnit()) and ((Unit)e)->GetTargetID() == Id())
        *estr += ((Unit)e)->GetTotalVehicles();

    if (det bitand ENEMY_SAME_HEX)
    {
        if (e->IsBattalion())
            *nomove = 1; // retval = -1;

        if (e->IsObjective())
            *capture = 1;
    }

    return react;
}

#if 0 // eFalcon 1.10
int GroundUnitClass::DetectVs(CampEntity e, float *d, int *combat, int *spot, int *capture, int *nomove, int *estr)
{
    int react = 0;
    int det;

    det = Detected(this, e, d);

    if ( not (det bitand REACTION_MASK))
        return 0;

    // JB SOJ Don't react unless we can detect
    if (det bitand ENEMY_DETECTED)
    {
        react = Reaction(e, det, *d);
        e->SetSpotted(GetTeam(), TheCampaign.CurrentTime);

        if (det bitand ENEMY_IN_RANGE and react)
            *combat = 1;
    }

    // JB SOJ

    if (det bitand FRIENDLY_DETECTED)
    {
        SetSpotted(e->GetTeam(), TheCampaign.CurrentTime);
        *spot = 1;
    }

    extern bool g_bUnitLogicFixes;
    if (det bitand FRIENDLY_IN_RANGE and not e->IsUnit() and not g_bUnitLogicFixes)
    { extern int gAudit2D[16]; gAudit2D[10]++; }
    if (det bitand FRIENDLY_IN_RANGE and (not g_bUnitLogicFixes or e->IsUnit()) and ((Unit)e)->GetTargetID() == Id())
        *estr += ((Unit)e)->GetTotalVehicles();

    if (det bitand ENEMY_SAME_HEX)
    {
        if (e->IsBattalion())
            *nomove = 1; // retval = -1;

        if (e->IsObjective())
            *capture = 1;
    }

    return react;
}
#endif

// Core functions
int GroundUnitClass::CheckForSurrender(void)
{
    GridIndex x, y;

    // If we got here, we assume we're cut off.
    // What we do is sit tight and call for help.
    // However, if our morale breaks, we'll surrender
    if (Broken() or (IsBattalion() and not MoraleCheck(4, 0)))
    {
        KillUnit();
        return 0; // Zero is we surrendered
    }

    // Otherwise, hang out until we're rescued
    GetLocation(&x, &y);
    SetUnitDestination(x, y);
    SetTempDest(1);
    // KCK TODO: Request an air mission here with proper context
    return 1;
}

int GroundUnitClass::GetUnitNormalRole(void)
{
    UnitClassDataType *uc;

    uc = GetUnitClassData();

    if (not uc)
        return 0;

    return uc->Role;
}

int GroundUnitClass::GetUnitCurrentRole() const
{
    return GetGroundRole(orders);
}

int GroundUnitClass::BuildMission(void)
{
    return BuildGroundWP(this);
}

// ============================
// Ground unit global functions
// ============================

Unit BestElement(Unit u, int at, int role)
{
    Unit e, be = NULL;
    int s, bs = -1;
    UnitClassDataType *uc;

    e = u->GetFirstUnitElement();

    while (e)
    {
        // s = e->GetCombatStrength(at,0) * (e->GetUnitClassData())->Scores[role];
        uc = e->GetUnitClassData();

        if (uc)
        {
            switch (role)
            {
            case GRO_AIRDEFENSE:
            case GRO_FIRESUPPORT:
            case GRO_ENGINEER:
                if (uc->Role not_eq role)
                    s = -1;
                else
                    s = e->GetTotalVehicles() *
                        uc->Scores[role]; // s = e->GetUnitGROScore(role)

                break;

            case GRO_RESERVE:
            case GRO_ATTACK:
            case GRO_DEFENSE:
            case GRO_RECON:
            default:
                if (uc->Role == GRO_AIRDEFENSE or uc->Role == GRO_FIRESUPPORT or
                    uc->Role == GRO_ENGINEER)
                    s = -1;
                else
                    s = e->GetTotalVehicles() * uc->Scores[role];

                break;
            }
        }
        else
            s = 0;

        s -= FloatToInt32(0.1F * s) *
             e->GetUnitElement(); // Keep elements from switching friviously

        if (e->Retreating())
            s /= 2;

        if (not e->Assigned() and s > bs and
            (role == GRO_RESERVE or not e->Broken()))
        {
            be = e;
            bs = s;
        }

        e = u->GetNextUnitElement();
    }

    if (be)
        be->SetAssigned(1);

    return be;
}

int FindNextBest(int d, int pos[])
{
    if (d % 2) // if diagonal
    {
        if (not pos[(d + 10) % 16])
            return (d + 10) % 16;

        if (not pos[d + 8])
            return d + 8;
    }

    if (not pos[(d + 1) % 8])
        return (d + 1) % 8;

    if (not pos[(d + 7) % 8])
        return (d + 7) % 8;

    if (not pos[(d + 2) % 8])
        return (d + 2) % 8;

    if (not pos[(d + 6) % 8])
        return (d + 6) % 8;

    return Here;
}

int GetThisWPAction(Unit u, Objective o, Objective n, int d, Team us,
                    float *cost)
{
    int action;

    if (o->GetType() == TYPE_SEA or n->GetType() == TYPE_SEA)
    {
        action = WP_AMPHIBIOUS;
        *cost = o->GetNeighborCost(d, Naval);
    }
    else if (GetRoE(us, n->GetTeam(), ROE_GROUND_FIRE))
        action = WP_MOVEOPPOSED;
    else if (u->GetUnitNormalRole() == GRO_AIRBORNE)
    {
        action = WP_AIRBORNE;
        *cost = o->GetNeighborCost(d, LowAir);
    }
    else
        action = WP_MOVEUNOPPOSED;

    return action;
}

// Artscout - 2026 (g_bWaterObjectiveFix, off = stock): some objectives' map points are a cell out to sea
// (Togwon-ni Nuclear Power Plant #615 sits at (487,599), 1 km off the Wonsan shore; ports such as Sagon-ni
// #993 and Nachodka #3494 likewise). They are nodes of the objective network, so a route past them puts a
// waypoint on water, the grid search rejects an impassable destination, and the unit retried every tick
// forever (campsim MOVE log: 155 failures per 6 h in the Wonsan cluster). Put such a waypoint on the
// nearest cell the unit can enter instead.
static void NudgeToEnterable(Unit u, GridIndex *x, GridIndex *y)
{
    extern bool g_bWaterObjectiveFix;
    const MoveType mt = u->GetMovementType();

    if (not g_bWaterObjectiveFix or mt == NoMove or MOVE_AIR(mt) or mt == Naval or
        GetMovementCost(*x, *y, mt, PATH_ROADOK, Here) <= MAX_COST)
        return;

    for (int r = 1; r <= 3; r++)
        for (int iy = -r; iy <= r; iy++)
            for (int ix = -r; ix <= r; ix++)
                if ((abs(ix) == r or abs(iy) == r) and
                    GetMovementCost(*x + ix, *y + iy, mt, PATH_ROADOK, Here) <= MAX_COST)
                {
                    *x += ix;
                    *y += iy;
                    return;
                }
}

// g_bGridPathPartial: waypoint routes laid along a partial objective route, per team (campsim MOVE line)
int gMoveObjPartial[8] = {0};
// BuildGroundWP failures by cause, per team: [0] objective route, [1] grid path to the first waypoint
int gWPFail[8][2] = {{0}};
int gWPFailLeg[3] = {0}; // the last first-leg failure: first waypoint x, y and its objective


// Does this partial objective route end at least 5 km nearer t than o? Off -> always no.
static int PartialObjPathGetsCloser(BasePathClass *p, Objective o, Objective t)
{
    extern bool g_bGridPathPartial;

    if (not g_bGridPathPartial or p->GetLength() <= 0)
        return 0;

    Objective e = o;

    for (int i = 0; i < p->GetLength() and e; i++)
        e = e->GetNeighbor(p->GetDirection(i));

    if (not e)
        return 0;

    GridIndex ox, oy, ex, ey, tx, ty;
    o->GetLocation(&ox, &oy);
    e->GetLocation(&ex, &ey);
    t->GetLocation(&tx, &ty);
    return Distance(ex, ey, tx, ty) + 5.0F <= Distance(ox, oy, tx, ty);
}

// campsim only (gWPFailDiag): why the objective route failed, per team. [0] the unit cannot move, [1] no
// link route even ignoring every rule, [2] rules of engagement close it, [3] a broken bridge closes it,
// [4] a route exists but is longer than the path buffer, [5] a route exists within the rules and the
// search still missed it, [6] the search finds it with the whole node pool. The first failures are kept
// in gWPSample: unit, team, from, to, code, hops, link cost of the first hop, the big-pool result.
int gWPFailDiag = 0;
int gWPWhy[8][8] = {{0}};
int gWPSample[24][8];
int gWPSampleN = 0;
int gWPPair[256][7]; // team, from, to, code, tactic, orders, count
int gWPPairN = 0;

static int ObjRouteHops(Objective o, Objective t, Team team, int stage)
{
    std::map<Objective, int> seen;
    std::vector<Objective> q;

    seen[o] = 0;
    q.push_back(o);

    for (size_t i = 0; i < q.size(); i++)
    {
        Objective c = q[i];

        if (c == t)
            return seen[c];

        for (int k = 0; k < c->static_data.links; k++)
        {
            Objective n = c->GetNeighbor(k);

            if (not n or seen.count(n) or c->GetNeighborCost(k, NoMove) >= 255.0F)
                continue;

            if (stage >= 1 and not GetRoE(team, (Team)n->GetTeam(), ROE_GROUND_MOVE))
                continue;

            if (stage >= 2 and n->GetType() == TYPE_BRIDGE and not n->GetObjectiveStatus())
                continue;

            seen[n] = seen[c] + 1;
            q.push_back(n);
        }
    }

    return -1;
}

static void DiagObjRouteFail(Unit u, Objective o, Objective t)
{
    PathClass big;
    int code = 5, hops = -1, bigfound = -2;
    float first = -1.0F;
    const Team team = (Team)u->GetTeam();

    if (u->GetMovementType() == NoMove)
        code = 0;
    else if (ObjRouteHops(o, t, team, 0) < 0)
        code = 1;
    else if (ObjRouteHops(o, t, team, 1) < 0)
        code = 2;
    else if ((hops = ObjRouteHops(o, t, team, 2)) < 0)
        code = 3;
    else if (hops >= big.GetMaxLength())
        code = 4;
    else
    {
        const int saved = maxSearch;
        int flags = PATH_ROADOK bitor PATH_ENEMYOK bitor PATH_ENEMYCOST;

        if (u->GetUnitNormalRole() == GRO_ENGINEER)
            flags or_eq PATH_ENGINEER;

        maxSearch = MAX_SEARCH;
        bigfound = GetObjectivePath(&big, o, t, u->GetMovementType(), u->GetTeam(), flags);
        maxSearch = saved;

        if (bigfound == 1)
            code = 6;
    }

    if (hops == 1)
        for (int k = 0; k < o->static_data.links; k++)
            if (o->GetNeighbor(k) == t)
                first = o->GetNeighborCost(k, NoMove);

    gWPWhy[u->GetTeam() % 8][code]++;

    // every distinct (team, from, to) with its tactic and orders, cumulative: campsim prints the commonest
    {
        int i = 0;

        for (; i < gWPPairN; i++)
            if (gWPPair[i][0] == u->GetTeam() and gWPPair[i][1] == o->GetCampID() and gWPPair[i][2] == t->GetCampID())
                break;

        if (i < 256)
        {
            if (i == gWPPairN)
            {
                gWPPairN++;
                gWPPair[i][0] = u->GetTeam(), gWPPair[i][1] = o->GetCampID(), gWPPair[i][2] = t->GetCampID();
                gWPPair[i][3] = code, gWPPair[i][4] = u->GetUnitTactic(), gWPPair[i][5] = u->GetUnitOrders();
                gWPPair[i][6] = 0;
            }

            gWPPair[i][6]++;
        }
    }

    if (gWPSampleN < 24)
    {
        int *s = gWPSample[gWPSampleN++];
        s[0] = u->GetCampID(), s[1] = u->GetTeam(), s[2] = o->GetCampID(), s[3] = t->GetCampID();
        s[4] = code, s[5] = hops, s[6] = (int)first, s[7] = bigfound;
    }
}

int BuildGroundWP(Unit u)
{
    PathClass path, path2;
    Objective n, o, t;
    GridIndex ux, uy, ox, oy, nx, ny, tx, ty, bx = 0, by = 0;
    int i, d, speed, us, action, didcas = 0;
    float cost, dist, bai_dist = MAX_BAI_DIST;
    CampaignTime time, bai_time = Camp_GetCurrentTime();
    Brigade brig;

    u->DisposeWayPoints();
    u->GetLocation(&ux, &uy);
    u->GetUnitDestination(&tx, &ty);
    dist = Distance(ux, uy, tx, ty);
    time = Camp_GetCurrentTime();
    brig = (Brigade)u->GetUnitParent();

    if (brig)
        speed = brig->GetUnitSpeed();
    else
        speed = u->GetUnitSpeed();

    if (dist < 2.0F)
    {
        // Just add one waypoint at our final destination
        u->AddUnitWP(tx, ty, 0, speed, time, 0, 0);
        return 1;
    }

    // RV - Biker - Only request air mobile if we have some dist to go
    if (u->GetUnitTactic() == GTACTIC_MOVE_AIRBORNE and dist > 25.0f)
    {
        // KCK: We assume we can always find transports.
        RequestAirborneTransport(u);
        return 1; // We've got a ticket to fly
    }

    // RV - Biker - Enable infantry units to be carried from choppers
    if (u->GetSType() == STYPE_UNIT_INFANTRY and dist > 50.0f)
    {
        RequestAirborneTransport(u);
        return 1;
    }

    us = u->GetTeam();

    if (u->GetType() == TYPE_BATTALION and
        ((Battalion)u)->last_obj not_eq FalconNullId)
        o = FindObjective(((Battalion)u)->last_obj);
    else
        o = FindNearestObjective(ux, uy, NULL);

    // Artscout - 2026 (g_bGridPathPartial, off = stock): last_obj is only updated when a unit passes an
    // objective, so after a cross-country move it can be 85-140 km behind the unit (campsim MOVE: 99% of
    // "no waypoints" were the grid path from the unit back to that first waypoint, over the 96-step cap,
    // the same handful of battalions failing ~45 times each in 6 h). Start the route from where we are.
    {
        extern bool g_bGridPathPartial;
        GridIndex lx, ly;

        if (g_bGridPathPartial and o and (o->GetLocation(&lx, &ly), Distance(ux, uy, lx, ly) > 10.0F))
            o = FindNearestObjective(ux, uy, NULL);
    }

    if (u->GetUnitTactic() == GTACTIC_MOVE_MARINE)
    {
        if (o and o->GetType() == TYPE_PORT)
        {
            // KCK: We assume we can always find transports.
            RequestMarineTransport(u);
            return 1; // We've got a ticket to ride
        }

        // KCK TODO: plan wp route to nearest port
        return 1;
    }

    t = u->GetUnitObjective();

    // ArtFollowFront: a gun following a friendly battalion has a destination far from its own objective (its old post in
    // the rear). Routing to that objective left one straight 70-120 km waypoint the grid path cannot reach, and the gun
    // sat "moving" for days (campsim save0 seed 4: guns 4374-4386, 0-2 km per 6 h). Route to the destination instead.
    {
        extern bool g_bArtFollowFront;
        bool AdFollower(Unit u);
        GridIndex ttx, tty;

        if (t and u->IsBattalion() and not u->GetUnitParent() and u->TempDest() and
            ((g_bArtFollowFront and u->GetUnitNormalRole() == GRO_FIRESUPPORT) or AdFollower(u)) and
            (t->GetLocation(&ttx, &tty), Distance(tx, ty, ttx, tty) > 10.0F))
            t = NULL;
    }

    if (not t)
        t = FindNearestObjective(tx, ty, NULL);

    if (o == t or dist < 1.0)
    {
        // Just add one waypoint at our final destination
        u->AddUnitWP(tx, ty, 0, speed, time, 0, WP_MOVEUNOPPOSED);
        return 1;
    }

    if (not o or not t)
        return 0;

    int found = u->GetUnitObjectivePath(&path, o, t);

    // Artscout - 2026 (g_bGridPathPartial, off = stock): an objective route is at most MAX_DISTANCE (96)
    // hops, so a cross-country move (China's army leaving the Yalu, 300+ km) comes back as 0 plus the
    // partial route. Stock then failed here, MoveUnit cleared the unit's objective and it sat until
    // retasked (campsim MOVE "no waypoints": 6770 for ROK and 3098 for DPRK in 4 x 6 days). Lay waypoints
    // along the partial route when it ends nearer the target; the unit builds the rest from there.
    if (found < 1 and PartialObjPathGetsCloser(&path, o, t))
    {
        gMoveObjPartial[us % 8]++;
        found = 1;
    }

    if (found < 1) // Avoid enemy objectives
    {
        int ok = u->CheckForSurrender();
#ifdef LOG_ERRORS
        char buffer[1280], name1[80], name2[80], name3[80], timestr[80];
        FILE *fp;

        sprintf(buffer, "campaign/save/dump/errors.log");
        fp = fopen(buffer, "a");

        if (fp)
        {
            GridIndex ex, ey;
            u->GetName(name1, 79, FALSE);
            o->GetName(name2, 79, FALSE);
            t->GetName(name3, 79, FALSE);
            o->GetLocation(&ox, &oy);
            t->GetLocation(&ex, &ey);
            GetTimeString(TheCampaign.CurrentTime, timestr);
            sprintf(buffer,
                    "%s (%d) %d,%d couldn't find obj path from %s (%d) %d,%d "
                    "to %s (%d) %d,%d @ %s\n",
                    name1, u->GetCampID(), ux, uy, name2, o->GetCampID(), ox,
                    oy, name3, t->GetCampID(), ex, ey, timestr);
            fprintf(fp, buffer);

            if (not ok)
            {
                sprintf(buffer, "%s (%d) %d,%d surrendered @ %s\n", name1,
                        u->GetCampID(), ux, uy, timestr);
                fprintf(fp, buffer);
            }

            fclose(fp);
        }

#endif
        gWPFail[us % 8][0]++; // campsim: objective route

        if (gWPFailDiag)
            DiagObjRouteFail(u, o, t);

        return -1;
    }

    // Find cost (in time) to get to the first WP, and determine which obj to use as start point
    o->GetLocation(&ox, &oy);
    d = path.GetDirection(0);
    n = o->GetNeighbor(d);
    n->GetLocation(&nx, &ny);

    if (DistSqu(ux, uy, nx, ny) < DistSqu(ox, oy, nx, ny))
    {
        o = n;
        ox = nx;
        oy = ny;
        i = 1; // First step in path
    }
    else
    {
        i = 0; // Zeroth step in path
    }

    // (ox,oy is only the first waypoint from here on; the loop below steps from objective o)
    NudgeToEnterable(u, &ox, &oy);

    if (u->GetUnitGridPath(&path2, ux, uy, ox, oy) > 0)
    {
        if (u->IsBattalion())
            ((Battalion)u)
                ->path->CopyPath(&path2); // Might as well use the path.

        cost = path2.GetCost();
        time += TimeToArrive(cost, (float)speed);
    }
    else
    {
        int ok = u->CheckForSurrender();
#ifdef LOG_ERRORS
        char buffer[1280], name1[80], name2[80], timestr[80];
        FILE *fp;

        sprintf(buffer, "campaign/save/dump/errors.log");
        fp = fopen(buffer, "a");

        if (fp)
        {
            u->GetName(name1, 79, FALSE);
            o->GetName(name2, 79, FALSE);
            GetTimeString(TheCampaign.CurrentTime, timestr);
            sprintf(buffer,
                    "%s (%d) couldn't move to %s (%d) %d,%d from %d,%d @ %s\n",
                    name1, u->GetCampID(), name2, o->GetCampID(), ox, oy, ux,
                    uy, timestr);
            fprintf(fp, buffer);
            fclose(fp);

            if (not ok)
            {
                sprintf(buffer, "%s (%d) %d,%d surrendered @ %s\n", name1,
                        u->GetCampID(), ux, uy, timestr);
                fprintf(fp, buffer);
            }
        }

#endif
        gWPFail[us % 8][1]++; // campsim: first leg grid path
        gWPFailLeg[0] = ox, gWPFailLeg[1] = oy, gWPFailLeg[2] = o->GetCampID();
        return -1;
    }

    // Add our first WP
    action = GetThisWPAction(u, o, o, 0, us, &cost);
    u->AddUnitWP(ox, oy, 0, speed, time, 0, action);

    // Now set the rest of the path
    for (; i < path.GetLength(); i++)
    {
        d = path.GetDirection(i);
        n = o->GetNeighbor(d);
        n->GetLocation(&ox, &oy);
        cost = o->GetNeighborCost(d, u->GetObjMovementType(o, d));
        action = GetThisWPAction(u, o, n, d, us, &cost);
        time += TimeToArrive(cost, (float)speed);

        if (not didcas and (time - Camp_GetCurrentTime()) / CampaignMinutes <
                               MissionData[AMIS_BAI].max_time)
        {
            dist = DistanceToFront(ox, oy);

            if (dist > MAX_BAI_DIST / 5 and dist < bai_dist)
            {
                bai_time = time;
                bai_dist = dist;
                bx = ox;
                by = oy;
            }
        }

        // Check to see if we're aproaching the enemy
        if (n->IsFrontline() and
            GetRoE(us, n->GetTeam(), ROE_GROUND_CAPTURE) == ROE_ALLOWED)
        {
            // Set our time to our offensive time, if our offensive hasn't started yet.
            // Defense-in-depth: a unit's country may resolve (via the GetTeam() fallback)
            // to a team slot that was never loaded (TeamInfo[us] == NULL) for a sparse
            // scenario; skip the team-specific offensive-timing adjustment rather than
            // dereferencing a NULL team.
            if (us >= 0 and us < NUM_TEAMS and TeamInfo[us] and
                time < TeamInfo[us]->GetGroundAction()->actionTime)
            {
                time = TeamInfo[us]->GetGroundAction()->actionTime;
            }

            if (not didcas)
            {
                Unit enemy = FindNearestEnemyUnit(ox, oy, 10);

                // Request CAS vs enemy unit nearest to our destination
                if (enemy)
                {
                    // M.N. Doesn't make sense to make two CASRequests vs us....
                    RequestOCCAS(/*u*/ enemy, ox, oy, time);
                    // Request CAS vs us as well
                    RequestOCCAS(
                        u, ox, oy,
                        time); // added {} so that only cas against us if enemy unit was found
                }

                didcas = 1;
            }
        }

        // RV - Biker - Don't do this
        //// KCK Hackish: limit these sort of plans to 60 minutes in the future. Hope we don't
        //// Change them before then..
        //// Also - limit to first unit element if moving in brigade column,
        //// so we don't generate a request for every battalion in a brigade
        if (time - Camp_GetCurrentTime() < 60 * CampaignMinutes and
            (not u->GetUnitElement() or
             u->GetUnitTactic() not_eq GTACTIC_MOVE_BRIGADE_COLUMN))
        {
            // if (n->GetType() == TYPE_BRIDGE and (n->GetTeam() == us or TeamInfo[n->GetTeam()]->GetInitiative() < 40))
            // {
            // // Send request for bridge interdiction
            // MissionRequestClass mis;
            // mis.requesterID = u->Id();
            // mis.tot = time;
            // mis.vs = us;
            // mis.tot_type = TYPE_LT;
            // mis.tx = ox;
            // mis.ty = oy;
            // mis.targetID = n->Id();
            // mis.mission = AMIS_INTSTRIKE;
            // mis.roe_check = ROE_AIR_ATTACK;
            // if (n->IsNearfront())
            // mis.priority = 50;
            // if (u->GetUnitOrders() == GORD_CAPTURE)
            // mis.context = enemyUnitAdvanceBridge;
            // else
            // mis.context = enemyUnitMoveBridge;
            // mis.RequestEnemyMission();
            // }
            if (n->GetType() == TYPE_ROAD or n->GetType() == TYPE_INTERSECT)
            {
                // Send request for interdiction
                MissionRequestClass mis;

                if (brig)
                    mis.requesterID = brig->Id();
                else
                    mis.requesterID = u->Id();

                mis.tot = time;
                mis.vs = us;
                mis.tot_type = TYPE_EQ;
                mis.tx = ox;
                mis.ty = oy;
                // if (brig)
                // mis.targetID = brig->Id();
                // else
                mis.targetID = u->Id();
                mis.mission = AMIS_INT;
                mis.roe_check = ROE_AIR_ATTACK;

                if (u->GetUnitOrders() == GORD_CAPTURE)
                    mis.context = enemyUnitAdvance;
                else
                    mis.context = enemyUnitMove;

                mis.RequestEnemyMission();
            }
        }

        // If it's the last step in path, let's set it to our actual destination
        if (n == t)
            u->AddUnitWP(tx, ty, 0, speed, time, 0, action);
        else
        {
            GridIndex wx = ox, wy = oy; // ox,oy stay the node's own point for the next step's maths
            NudgeToEnterable(u, &wx, &wy);
            u->AddUnitWP(wx, wy, 0, speed, time, 0, action);
        }

        o = n;
    }

    // Check for any BAI missions we can fly
    if (not didcas and bai_dist < MAX_BAI_DIST and dist > MAX_BAI_DIST / 5)
        RequestBAI(u, bx, by, bai_time);

    return 1;
}

CampaignHeading GetAverageHeading(Path path)
{
    CampaignHeading h, first;
    int total, cur, i = 0, bonus = 0, num = 1;
    float dir;

    if (path == NULL)
        return Here;

    first = (CampaignHeading)path->GetDirection(i);
    total = (int)first;

    for (i = 1; i < 4; i++)
    {
        cur = (int)path->GetDirection(i);

        if (cur >= 0)
        {
            if ((cur - first) > 4)
                cur -= 8;

            if ((first - cur) > 4)
                cur += 8;

            if (cur > first)
                bonus++;

            if (cur < first)
                bonus--;

            total += cur;
            num++;
        }
    }

    dir = (float)total / num;

    if (bonus < 0)
        dir += 0.5F;

    if (dir < 0)
        dir += 8;

    if (dir > 7)
        dir -= 8;

    h = (CampaignHeading)dir;
    return h;
}

int SOSecured(Objective o, Team who)
{
    Objective n, nn;
    int i, j;

    if (o->GetTeam() not_eq who)
        return 0;

    for (i = 0; i < o->NumLinks(); i++)
    {
        n = o->GetNeighbor(i);

        if (n and n->GetObjectiveParentID() == o->Id())
        {
            if (n->GetTeam() not_eq who)
                return 0;

            for (j = 0; j < n->NumLinks(); j++)
            {
                nn = n->GetNeighbor(j);

                if (nn and nn->GetObjectiveParentID() == o->Id())
                {
                    if (nn->GetTeam() not_eq who)
                        return 0;
                }
            }
        }
    }

    return 1;
}

int CalculateOpposingStrength(Unit u, F4PFList list)
{
    Unit e;
    int us, them, str = 0;

    us = u->GetTeam();
    VuListIterator myit(list);
    e = GetFirstUnit(&myit);

    while (e)
    {
        them = e->GetTeam();

        if (GetRoE(us, them, ROE_GROUND_FIRE) and
            e->GetDomain() == DOMAIN_LAND and e->Combat())
        {
            if (e->GetTargetID() == u->Id())
                str += e->GetCombatStrength(Foot, 0);
        }

        e = GetNextUnit(&myit);
    }

    return str;
}

// This checks if a unit is ready-
// A unit is ready if it has no waypoints (at destination) or if it's detached.
int CheckReady(Unit u)
{
    WayPoint w;

    if (not u->Detached())
    {
        w = u->GetCurrentUnitWP();

        if (w)
            return 0;
    }

    return 1;
}

/*
// Checks to see if someone is in our way, and tries to go around if so.
CampaignHeading GetAlternateHeading (Unit u, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny, CampaignHeading h)
{
int i;
CampaignHeading ah,bh;
GridIndex X,Y,tx,ty;
Unit e;
float d,bd;
costtype cost;

if (h == Here)
return h;
ah = h;
X = x + dx[h];
Y = y + dy[h];
// Check if it's our destination - if so, no use going around
u->GetUnitDestination(&tx,&ty);
if (X == tx and Y == ty)
{
u->SetDetached(1); // Detach until we get to our destination
u->SetUnitDestination(x,y);
// (u->GetUnitParent())->SetOrdered(1);
return Here;
}
// Is this place ok?
e = FindUnitByXY(AllRealList,X,Y,DOMAIN_LAND);
if ( not e)
return h;
//  Got rid of this -\v because two moving units would never pass each other.
// else if (e->Moving() and not e->Engaged())
// return Here; // It's moving, just wait your turn..
else if (e->GetTeam() not_eq u->GetTeam())
bh = Here; // Never move through enemy units
else
bh = h; // We'll go ahead and move if it's a friendly and no way around
// Check left and right, take whatever's closest if both ok.
bd = 999.0F;
for (i=1; i<7; i++)
{
ah = (CampaignHeading)((h + HDelta[i] + 8)%8);
X = x + dx[ah];
Y = y + dy[ah];
e = FindUnitByXY(AllRealList,X,Y,DOMAIN_LAND);
d = Distance(X,Y,nx,ny);
cost = u->GetUnitMovementCost(X,Y,ah);
d += cost/2.0F;
if ( not e and cost < MAX_COST and d < bd)
{
bh = ah;
bd = d;
}
}
if (bh not_eq h)
u->ClearUnitPath();
return bh;
}
 */

int GetActionFromOrders(int orders)
{
    switch (orders)
    {
    case GORD_CAPTURE:
        return WP_DEFEND;
        break;

    case GORD_DEFEND:
        return WP_DEFEND;
        break;

    case GORD_SUPPORT:
        return WP_FIRESUPPORT;
        break;

    case GORD_REPAIR:
        return WP_REPAIR;
        break;

    case GORD_AIRDEFENSE:
        return WP_AIRDEFENSE;
        break;

    default:
        return WP_RESERVE;
        break;
    }
}

// ArtFollowFront (off = stock). The stock game moves an artillery battalion to within its range of the objective its
// brigade's leading element is attacking or holding (PositionToSupportUnit, tactic "support unit"). Both need a brigade.
// Vanilla 4.0's Korea had 114 brigades and put 140 of its 160 fire-support battalions in them; FF6's Korea has no brigades
// at all, so that code never runs and the guns only ever go to the map's fixed artillery sites, which the front leaves
// behind (campsim save0: ROK's guns a mean 70-88 km from the front by hours 72-120, 1-3 of ~30 within their reach).
// With the switch, a battalion without a brigade supports the nearest friendly battalion that is fighting at the front --
// the same rule, with "nearest friendly in the fight" standing in for "same brigade" -- and stands within half its reach
// of that battalion (not of an objective: objectives can sit well behind the contact line). Nothing map-specific.
// Measured on the way (campsim save0, seed 4): following the objective of any attacker/defender sent rear guns to rear
// garrisons 100-140 km back; following objectives within 20 km of the front still parked guns 26-42 km from it.
// gArtFollowDiag (campsim ARTFOLLOW), per team: [0] a unit to follow was found, [1] none
int gArtFollowDiag[8][4] = {{0}}; // [2] fell back to the GTM post (battalio.cpp), [3] km the destination moved doing so

// A friendly manoeuvre battalion within 20 km of the front that is in a ground fight or attacking
// AdFollowFront (cfg "AdFollowFront", campsim adfollow=KM, 0 = stock): a mobile air-defence battalion whose air reach is at most KM
// (short-range guns and missiles that travel with the troops; long-range SAMs stay on their sites) follows the front like ArtFollowFront's
// guns, standing a few km behind the nearest friendly battalion that is fighting or attacking. Stock air defence only ever takes posts on
// SAM-site objectives (GTM IsValidObjective, scored by priority alone, kept forever): Blue's 76 AAA battalions sat a median 186-256 km from
// the front, none within 20 km after day 2.
int g_nAdFollowFront = 0;
bool g_bSupportNoCapture = false; // see DetectOnMove
int gSupNoCap[NUM_TEAMS] = {0};   // campsim: captures refused to artillery / air defence
int gSameHex[NUM_TEAMS][3] = {{0}}; // campsim SAMEHEX: steps blocked by an enemy battalion in the cell: [0] air defence, [1] artillery, [2] other

bool AdFollower(Unit u)
{
    return g_nAdFollowFront > 0 and u and u->IsBattalion() and u->GetUnitNormalRole() == GRO_AIRDEFENSE and not u->GetUnitParent() and
           u->GetMovementType() != NoMove and u->GetAproxWeaponRange(LowAir) <= g_nAdFollowFront;
}

static bool ArtFollowable(Unit u, int team)
{
    if (not u or u->GetTeam() != team or not u->IsBattalion() or u->IsDead() or u->GetDomain() != DOMAIN_LAND)
        return false;

    const int role = u->GetUnitNormalRole();

    if (role == GRO_FIRESUPPORT or role == GRO_AIRDEFENSE)
        return false;

    FalconEntity *t = u->GetTarget();
    const bool fighting = u->Engaged() and t and t->OnGround();

    if (not fighting and u->GetUnitOrders() != GORD_CAPTURE)
        return false;

    GridIndex ux, uy;
    u->GetLocation(&ux, &uy);
    return DistanceToFront(ux, uy) <= 20.0F;
}

// Which battalion each gun follows (by campaign slot): kept while it stays in the fight, so a gun does not chase whichever
// unit happens to be nearest this tick (campsim save0 seed 4: guns covered 30-100 km per 6 h switching targets)
static VU_ID gArtFollowing[MAX_CAMP_ENTITIES];

Unit ArtFollowUnit(Battalion e)
{
    extern int g_nArtFollowKm;
    const float maxd = g_nArtFollowKm > 0 ? (float)g_nArtFollowKm : FLT_MAX;
    GridIndex x, y, ux, uy;
    Unit best = NULL;
    float bestd = maxd;
    const int team = e->GetTeam();
    const int slot = e->GetCampID();

    if (slot >= 0 and slot < MAX_CAMP_ENTITIES and gArtFollowing[slot] not_eq FalconNullId)
    {
        Unit cur = FindUnit(gArtFollowing[slot]);

        if (cur and cur not_eq e and ArtFollowable(cur, team))
            return cur;
    }

    e->GetLocation(&x, &y);
    VuListIterator it(AllUnitList);

    for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
    {
        if (u == e or not ArtFollowable(u, team))
            continue;

        u->GetLocation(&ux, &uy);
        const float d = Distance(x, y, ux, uy);

        if (d < bestd)
            bestd = d, best = u;
    }

    if (not best)
        gArtFollowDiag[team % 8][1]++;

    if (slot >= 0 and slot < MAX_CAMP_ENTITIES)
        gArtFollowing[slot] = best ? best->Id() : FalconNullId;

    return best;
}

// We want to provide support for a particular unit -
// So we do what is necessary to get in range of it's objective
int PositionToSupportUnit(Battalion e)
{
    int d, h, i = 0, bp = -1;
    int range, ret;
    GridIndex mex, mey, ex, ey, ox, oy;
    MoveType mt;
    PathClass path;
    Brigade brigade;
    Unit me;
    Objective bo = NULL;
    Unit fu = NULL;

    // We need a minimal usefull range
    mt = NoMove;
    range = e->GetAproxWeaponRange(mt);
    const bool adf = AdFollower(e); // AdFollowFront: air cover, not reach -- stand ~5 km behind the unit followed

    if (range < 5 and not adf)
        return 0;

    int farTol = range - 2; // stock: stand within range - 2 of the objective

    // Brigade elements only (ArtFollowFront: a battalion without a brigade follows the nearest friendly battalion in the fight)
    brigade = (Brigade)e->GetUnitParent();

    if (adf)
    {
        if (not (fu = ArtFollowUnit(e)))
            return 0;

        range = 10, farTol = 5;
        me = NULL;
    }
    else if (not brigade)
    {
        extern bool g_bArtFollowFront;

        if (not g_bArtFollowFront or not (fu = ArtFollowUnit(e)))
            return 0;

        // reach vs moving targets (the stock range is vs NoMove, which outranges it); half of it, so the enemy the
        // battalion we follow is fighting is in reach too
        const int tr = e->GetAproxWeaponRange(Tracked);

        if (tr >= 5)
            range = tr;

        farTol = range / 2 > 3 ? range / 2 : 3;
        me = NULL;
    }
    else
    {
        ShiAssert(e->GetUnitOrders() == GORD_SUPPORT);
        me = brigade->GetFirstUnitElement();
    }

    while (me)
    {
        if (me->GetUnitOrders() not_eq GORD_SUPPORT and
            OrderPriority[me->GetUnitOrders()] > bp)
        {
            bp = OrderPriority[me->GetUnitOrders()];
            bo = me->GetUnitObjective();
        }

        me = brigade->GetNextUnitElement();
    }

    if (not bo and not fu)
        return 0;

    // Check tolerance
    e->GetLocation(&ex, &ey);

    if (fu)
        fu->GetLocation(&mex, &mey);
    else
        bo->GetLocation(&mex, &mey);

    d = FloatToInt32(Distance(ex, ey, mex, mey));

    // ArtFollowFront: the unit to follow can be 100+ km away, beyond what the grid path below finds. Aim at the point on the
    // line to it, farTol short of it, and let the normal waypoint builder route the march (MoveUnit -> BuildGroundWP).
    if (fu)
    {
        const int team = e->GetTeam() % 8;
        gArtFollowDiag[team][0]++;

        // Move only once the unit we follow is out of our reach, then close to half reach: a gun re-aimed at a point
        // half its reach from a unit that moves every tick drove 270-300 km a day (campsim SUPACCT) for a front that
        // moved about 25. A gun already moving keeps its march.
        if (d > range - 2 or (d > farTol and e->Moving()))
        {
            const float k = (float)(d - farTol) / (float)d;
            GridIndex tx = (GridIndex)(ex + FloatToInt32((mex - ex) * k)), ty = (GridIndex)(ey + FloatToInt32((mey - ey) * k));
            const MoveType emt = e->GetMovementType();
            int found = GetMovementCost(tx, ty, emt, PATH_ROADOK, Here) <= MAX_COST;

            for (int r = 1; r <= 3 and not found; r++)
                for (int iy = -r; iy <= r and not found; iy++)
                    for (int ix = -r; ix <= r and not found; ix++)
                        if ((abs(ix) == r or abs(iy) == r) and
                            GetMovementCost((GridIndex)(tx + ix), (GridIndex)(ty + iy), emt, PATH_ROADOK, Here) <= MAX_COST)
                            tx = (GridIndex)(tx + ix), ty = (GridIndex)(ty + iy), found = 1;

            if (not found)
            {
                gArtFollowDiag[team][1]++;
                return 0;
            }

            ex = tx, ey = ty;
        }

        e->SetUnitDestination(ex, ey);
        e->SetTempDest(1);
        return 1;
    }

    if (d > farTol)
    {
        // Get closer - Find a path from here to the objective
        ret = e->GetUnitGridPath(&path, ex, ey, mex, mey);
    }
    else if (d < 2)
    {
        // Back off - Find a path from the objective to a friendly secondline objective
        Objective o;
        o = FindRetreatPath(e, 3, 0);

        if (not o)
            return e->CheckForSurrender();

        o->GetLocation(&ox, &oy);
        ret = e->GetUnitGridPath(&path, mex, mey, ox, oy);
        ex = mex;
        ey = mey;
    }
    else
    {
        // We're fine where we are
        e->SetUnitDestination(ex, ey);
        e->SetTempDest(1);
        return 1;
    }

    // Couldn't find a way there
    if (ret < 1)
        return 0;

    // Now determine our new location
    while (i < path.GetLength() and (d < 2 or d > farTol))
    {
        h = path.GetDirection(i);
        ex += dx[h];
        ey += dy[h];
        d = FloatToInt32(Distance(ex, ey, mex, mey));
        i++;
    }

    // Copy in new data
    e->SetUnitDestination(ex, ey);
    e->SetTempDest(1);
    return 1;
}

int ScorePosition(Unit battalion, int role, int role_score, Objective o,
                  GridIndex x, GridIndex y, int owned_by_us)
{
    int score, dist_from_front;
    GridIndex ox, oy;

    o->GetLocation(&ox, &oy);

    // Check if this is a busted bridge
    if (role not_eq GRO_ENGINEER and o->GetType() == TYPE_BRIDGE and
        not o->GetObjectiveStatus())
        return -32000;

    switch (role)
    {
    case GRO_ATTACK:
        // Find a good offensive position
        score = role_score / 3 - FloatToInt32(DistanceToFront(ox, oy)) -
                FloatToInt32(Distance(ox, oy, x, y)) -
                o->GetObjectiveScore() * 10;

        if (owned_by_us)
            score = -32000; // Don't assign
        else
            score += 100;

        break;

    case GRO_DEFENSE:
        // Find a good defensive position
        score = role_score / 3 - FloatToInt32(DistanceToFront(ox, oy)) -
                FloatToInt32(Distance(ox, oy, x, y)) -
                o->GetObjectiveScore() * 4;

        if (not owned_by_us)
            score = -32000; // Don't assign
        else if (o->Abandoned())
            score -= 800; // We're pulling out of here.

        break;

    case GRO_RESERVE:
        // Assign to an objective out of the way
        dist_from_front = FloatToInt32(DistanceToFront(ox, oy));
        score = dist_from_front - FloatToInt32(Distance(ox, oy, x, y));

        if (not owned_by_us)
            score = -32000; // Don't assign
        else if (not dist_from_front)
            score -= 200; // We want at least a second-line objective.
        else if (battalion->Broken())
            score += dist_from_front * 5;

        // Try to prevent ping-pinging reserve units
        if (score > -32000 and o->Id() == battalion->GetUnitObjectiveID())
            score += 25;

        break;

    case GRO_AIRDEFENSE:
        // Assign to defend the primary objective, if possible
        score = role_score / 3 + FloatToInt32(DistanceToFront(ox, oy)) -
                FloatToInt32(Distance(ox, oy, x, y)) -
                o->GetObjectiveScore() * 50;

        if (not owned_by_us)
            score -= 500;

        if (o->Abandoned())
            score -= 500;

        if (o->IsSecondary() or
            o->SamSite()) // KCK: Sam site? It'll double up pretty often.
            score += 100;

        break;

    case GRO_FIRESUPPORT:
        // Assign to support a good frontline objective (enemy if available)
        score = role_score / 3 - FloatToInt32(DistanceToFront(ox, oy)) -
                FloatToInt32(Distance(ox, oy, x, y)) -
                o->GetObjectiveScore() * 10;

        if (not owned_by_us)
            score += 500;

        if (owned_by_us and o->Abandoned())
            score -= 500;

        if (o->IsSecondary())
            score += 100;

        break;

    case GRO_ENGINEER:

        // Assign to any bridges we may want to cross, otherwise nothing
        if (owned_by_us and o->GetType() == TYPE_BRIDGE and
            o->GetObjectiveStatus() < 50)
            score = 1000; // Bonus for a damaged bridge
        else
            score = -32000;

        break;

    default:
        // MonoPrint ("ScorePosition() Error: We should never get here\n");
        score = -32000;
        break;
    }

    return score;
}

Objective FindBestPosition(Unit battalion, Brigade brigade, int role,
                           F4PFList nearlist)
{
    int owned_by_us, score, bests = -32000, our_team, role_score;
    Objective o, no, p, besto = NULL;
    GridIndex x, y;
    Battalion other_battalion;

    // Collect the data
    role_score = battalion->GetUnitRoleScore(role, CALC_MAX, USE_VEH_COUNT);
    battalion->GetLocation(&x, &y);
    our_team = battalion->GetTeam();

    // Traverse objective options
    VuListIterator myit(nearlist);
    no = GetFirstObjective(&myit);

    while (no)
    {
        o = no;
        no = GetNextObjective(&myit);

        // Determine owner
        if (o->GetTeam() == our_team)
            owned_by_us = 1;
        else
            owned_by_us = 0;

        // Check for invalid offensive objectives
        if (not owned_by_us)
        {
            if (brigade->GetUnitCurrentRole() not_eq GRO_ATTACK or
                not o->IsFrontline() or
                GetRoE(our_team, o->GetTeam(), ROE_GROUND_CAPTURE) not_eq
                    ROE_ALLOWED)
            {
                nearlist->Remove(o);
                continue;
            }

            p = o->GetObjectiveParent();

            if (not o->IsSecondary() and
                (not p or (p->Id() not_eq brigade->GetUnitObjectiveID() and
                           p->GetTeam() not_eq our_team)))
            {
                nearlist->Remove(o);
                continue;
            }
        }

        // Score this position
        score =
            ScorePosition(battalion, role, role_score, o, x, y, owned_by_us);

        if (score <= bests)
            continue;

        // Check if it's already assigned to another brigade member
        // If so, we'll replace them if our score is higher and reassign them
        // Fire support is allowed to double up on objectives with other non-fire support units
        other_battalion = (Battalion)brigade->GetFirstUnitElement();

        while (other_battalion)
        {
            if (other_battalion not_eq battalion and
                other_battalion->Assigned() and
                other_battalion->GetUnitObjectiveID() == o->Id())
            {
                // This guy's already assigned - check his score
                int other_role, other_role_score, other_score;
                GridIndex oex, oey;
                other_role = other_battalion->GetUnitCurrentRole();
                other_role_score = other_battalion->GetUnitRoleScore(
                    other_role, CALC_MAX, USE_VEH_COUNT);
                other_battalion->GetLocation(&oex, &oey);

                if ((role not_eq GRO_FIRESUPPORT and
                     other_role not_eq GRO_FIRESUPPORT) or
                    role == other_role)
                {
                    other_score = ScorePosition(other_battalion, other_role,
                                                other_role_score, o, oex, oey,
                                                owned_by_us);

                    if (other_score >= score)
                        score = -32000;

                    // COBRA - RED - To avoid infinite loop bug - let both having same objective
                    /*else
                      other_battalion->SetAssigned(0);*/
                }
            }

            other_battalion = (Battalion)brigade->GetNextUnitElement();
        }

        // (g_bRetreatGroundLinks) not an objective this battalion cannot walk to; only tested for a candidate
        // that would be the best so far, as the route search is not cheap
        if (score > bests and GroundReachable(battalion, o))
        {
            bests = score;
            besto = o;
        }
    }

    return besto;
}

void ClassifyUnitElements(Unit u, int *recon, int *combat, int *reserve,
                          int *support)
{
    Unit e;
    int pos;
    int rc, cb, re, su;

    rc = cb = re = su = 0;
    e = u->GetFirstUnitElement();

    while (e)
    {
        pos = e->GetUnitPosition();

        if (pos <= GPOS_RECON3)
            rc++;
        else if (pos >= GPOS_COMBAT1 and pos <= GPOS_COMBAT3)
            cb++;
        else if (pos >= GPOS_RESERVE1 and pos <= GPOS_RESERVE3)
            re++;
        else if (pos >= GPOS_SUPPORT1 and pos <= GPOS_SUPPORT3)
            su++;

        e = u->GetNextUnitElement();
    }

    *recon = rc;
    *combat = cb;
    *reserve = re;
    *support = su;
}

// Returns standard orders for support elements.
// Engineers arn't support elements- They should be their own parent, and ordered by request
int GetPositionOrders(Unit e)
{
    if (e->GetUnitPosition() >= GPOS_SUPPORT1)
    {
        switch (e->GetUnitNormalRole())
        {
        case GRO_FIRESUPPORT:
            return GORD_SUPPORT;

        case GRO_AIRDEFENSE:
            return GORD_AIRDEFENSE;

        default:
            return GORD_RESERVE;
        }
    }

    return GORD_RESERVE;
}

// Ask for Artillery support
// KCK NOTE: Two theories here - 1) Send GTM message, have it deal with it.
// or  2) Find it ourselves and send the message. (I picked this one)
// campsim readout: per team of the battalion asking, artillery support calls answered (an artillery battalion was sent a target)
int gArtSupDiag[8] = {0};

Unit RequestArtillerySupport(Unit req, Unit target)
{
    VuGridIterator *myit;
    Unit u, art = NULL;
    GridIndex tx, ty, x, y;
    int score, best = 9999, team = req->GetTeam(), d;
    MoveType mt;

    if (not target)
        return NULL;

    target->GetLocation(&tx, &ty);
#ifdef VU_GRID_TREE_Y_MAJOR
    myit =
        new VuGridIterator(RealUnitProxList, target->YPos(), target->XPos(),
                           (BIG_SCALAR)GridToSim((short)(MAX_GROUND_SEARCH)));
#else
    myit =
        new VuGridIterator(RealUnitProxList, target->XPos(), target->YPos(),
                           (BIG_SCALAR)GridToSim((short)(MAX_GROUND_SEARCH)));
#endif
    mt = target->GetMovementType();

    // Try to find an artillery unit
    u = (Unit)myit->GetFirst();

    while (u)
    {
        // if (u->GetSType() == STYPE_UNIT_TOWED_ARTILLERY or u->GetSType() == STYPE_UNIT_SP_ARTILLERY)
        if (u->GetUnitNormalRole() == GRO_FIRESUPPORT and u->GetTeam() == team)
        {
            u->GetLocation(&x, &y);
            d = FloatToInt32(Distance(x, y, tx, ty));

            if (u->GetAproxHitChance(mt, d))
            {
                score = d;

                if (u->GetUnitDivision() == req->GetUnitDivision())
                    score -= 20; // Bonus for same division

                if (u->GetUnitParentID() == req->GetUnitParentID())
                    score -= 20; // Bonus for same brigade

                if (u->Engaged())
                    score += 50; // Penalty for someone already shooting

                if (score < best)
                {
                    best = score;
                    art = u;
                }
            }
        }

        u = (Unit)myit->GetNext();
    }

    if (art)
    {
        // We need to actually send this unit a message
        art->SendUnitMessage(target->Id(), FalconUnitMessage::unitSupport, 0, 0,
                             0);
        gArtSupDiag[team % 8]++;
    }

    delete myit;
    return art;
}

// Ask for Immediate CAS
int RequestCAS(int team, Unit target)
{
    VuGridIterator *myit;
    Unit u;
    GridIndex tx, ty;

    if (not target)
        return NULL;

    target->GetLocation(&tx, &ty);
#ifdef VU_GRID_TREE_Y_MAJOR
    myit = new VuGridIterator(RealUnitProxList, target->YPos(), target->XPos(),
                              (BIG_SCALAR)GridToSim((short)(MAX_AIR_SEARCH)));
#else
    myit = new VuGridIterator(RealUnitProxList, target->XPos(), target->YPos(),
                              (BIG_SCALAR)GridToSim((short)(MAX_AIR_SEARCH)));
#endif

    // Try to find an available CAS flight
    u = (Unit)myit->GetFirst();

    while (u)
    {
        if (u->GetDomain() == DOMAIN_AIR and u->GetTeam() == team and
            u->GetUnitCurrentRole() == ARO_GA and u->GetUnitPriority() == 0)
        {
            // This is a reasonable enough flight to meet a CAS request, so request the support and return 1.
            // The ATM will sort out the details of who actually gets it.
            MissionRequestClass mis;
            int bonus = 0;

            mis.tot = Camp_GetCurrentTime();
            mis.vs = target->GetTeam();
            mis.who = team;
            mis.tot_type = TYPE_NE;
            mis.flags = AMIS_IMMEDIATE;
            target->GetLocation(&mis.tx, &mis.ty);
            mis.targetID = target->Id();
            mis.mission = AMIS_CAS;

            if (target->Engaged())
                bonus += 20;

            if (target->Combat())
                bonus += 20;

            mis.priority = bonus;
            mis.roe_check = ROE_GROUND_FIRE;
            mis.RequestMission();
            return 1; // We'll assume CAS will arrive
        }

        u = (Unit)myit->GetNext();
    }

    delete myit;
    return 0;
}

// Request either CAS or artillery (or possibly both)
// Return 1 if we found something, 0 otherwise
// campsim readout (ARTCALL), per team of the battalion asking: [0] RequestSupport calls, [1] an artillery battalion was sent,
// [2] no fire-support battalion of the team within the search radius, [3] some within it but none could reach, [4] CAS requested
int gArtReqOut[8][5] = {{0}};
// campsim readout (ARTREACH), per team, calls that found no gun able to reach: [0] calls, nearest gun [1] <10 km [2] 10-20 [3] 20-40
// [4] >40, [5] nearest gun within its own range vs that target type but hit chance 0, [6] sum km to nearest gun, [7] sum of its range,
// [8] nearest gun engaged (busy), [9] target moving
int gArtReach[8][10] = {{0}};

int RequestSupport(Unit req, Unit target)
{
    VuGridIterator *myit;
    Unit u, art = NULL;
    GridIndex tx, ty, x, y;
    Int32 score, best = 9999, d, foundcas = 0, team = req->GetTeam(), artNear = 0;
    MoveType mt;
    Unit nearGun = NULL;
    int nearD = 9999;

    if (not target)
        return NULL;

    target->GetLocation(&tx, &ty);
#ifdef VU_GRID_TREE_Y_MAJOR
    myit = new VuGridIterator(RealUnitProxList, target->YPos(), target->XPos(),
                              (BIG_SCALAR)GridToSim((short)(MAX_AIR_SEARCH)));
#else
    myit = new VuGridIterator(RealUnitProxList, target->XPos(), target->YPos(),
                              (BIG_SCALAR)GridToSim((short)(MAX_AIR_SEARCH)));
#endif
    mt = target->GetMovementType();

    // Try to find an available CAS flight or an artillery unit
    u = (Unit)myit->GetFirst();

    while (u)
    {
        if (not foundcas and u->GetDomain() == DOMAIN_AIR and
            u->GetTeam() == team and u->GetUnitCurrentRole() == ARO_GA and
            u->GetUnitPriority() == 0)
        {
            // This is a reasonable enough flight to meet a CAS request, so request the support and stop looking
            // The ATM will sort out the details of who actually gets it.
            MissionRequestClass mis;
            int bonus = 0;

            mis.tot = Camp_GetCurrentTime();
            mis.vs = target->GetTeam();
            mis.who = (uchar)team;
            mis.tot_type = TYPE_NE;
            mis.flags = AMIS_IMMEDIATE;
            target->GetLocation(&mis.tx, &mis.ty);
            mis.targetID = target->Id();
            mis.mission = AMIS_CAS;

            if (target->Engaged())
                bonus += 20;

            if (target->Combat())
                bonus += 20;

            mis.priority = bonus;
            mis.roe_check = ROE_GROUND_FIRE;
            mis.RequestMission();
            foundcas = 1;
        }
        else if (u->GetDomain() == DOMAIN_LAND and
                 u->GetUnitNormalRole() == GRO_FIRESUPPORT and
                 u->GetTeam() == team)
        {
            u->GetLocation(&x, &y);
            d = FloatToInt32(Distance(x, y, tx, ty));
            artNear = 1;

            if (d < nearD)
                nearD = d, nearGun = u;

            if (u->GetAproxHitChance(mt, d))
            {
                score = d;

                if (u->GetUnitDivision() == req->GetUnitDivision())
                    score -= 20; // Bonus for same division

                if (u->GetUnitParentID() == req->GetUnitParentID())
                    score -= 20; // Bonus for same brigade

                if (u->Engaged())
                    score += 50; // Penalty for someone already shooting

                if (score < best)
                {
                    best = score;
                    art = u;
                }
            }
        }

        u = (Unit)myit->GetNext();
    }

    if (art)
    {
        // We need to actually send this unit a message
        art->SendUnitMessage(target->Id(), FalconUnitMessage::unitSupport, 0, 0,
                             0);
        gArtSupDiag[team % 8]++;
    }

    gArtReqOut[team % 8][0]++;
    gArtReqOut[team % 8][art ? 1 : artNear ? 3 : 2]++;

    if (not art and nearGun)
    {
        int *r = gArtReach[team % 8];
        const int rng = nearGun->GetAproxWeaponRange(mt);
        r[0]++, r[nearD < 10 ? 1 : nearD < 20 ? 2 : nearD < 40 ? 3 : 4]++;
        r[5] += (rng >= nearD) ? 1 : 0, r[6] += nearD, r[7] += rng, r[8] += nearGun->Engaged() ? 1 : 0, r[9] += target->Moving() ? 1 : 0;
    }

    if (foundcas)
        gArtReqOut[team % 8][4]++;

    delete myit;

    if (art or foundcas)
        return 1;

    return 0;
}

// Send request for an enemy on call CAS mission in the vicinity
void RequestOCCAS(Unit u, GridIndex x, GridIndex y, CampaignTime time)
{
    MissionRequestClass mis;
    int timeleft;
    Brigade brig = (Brigade)u->GetUnitParent();

    timeleft = (int)((time - Camp_GetCurrentTime()) / CampaignMinutes);

    if (timeleft < MissionData[AMIS_ONCALLCAS].min_time or
        timeleft > MissionData[AMIS_ONCALLCAS].max_time)
        return; // Not in required time parameters

    mis.tot = time;
    mis.vs = u->GetTeam();
    mis.tot_type = TYPE_GE;
    mis.tx = x;
    mis.ty = y;

    if (brig)
    {
        mis.requesterID = brig->Id();
        // mis.targetID = brig->Id();
    }
    else
    {
        mis.requesterID = u->Id();
        // mis.targetID = u->Id();
    }

    mis.targetID = u->Id();
    mis.mission = AMIS_ONCALLCAS;

    if (u->GetUnitCurrentRole() == GRO_ATTACK)
        mis.context = enemyUnitAttacking;
    else
        mis.context = enemyUnitDefending;

    mis.roe_check = ROE_GROUND_FIRE;
    mis.RequestEnemyMission();
}

// Send request for an enemy BAI mission in the vicinity
void RequestBAI(Unit u, GridIndex x, GridIndex y, CampaignTime time)
{
    MissionRequestClass mis;
    int timeleft;
    Brigade brig = (Brigade)u->GetUnitParent();

    timeleft = (int)((time - Camp_GetCurrentTime()) / CampaignMinutes);

    if (timeleft < MissionData[AMIS_BAI].min_time or
        timeleft > MissionData[AMIS_BAI].max_time)
        return; // Not in required time parameters

    mis.tot = time;
    mis.vs = u->GetTeam();
    mis.tot_type = TYPE_GE;
    mis.tx = x;
    mis.ty = y;

    if (brig)
    {
        mis.requesterID = brig->Id();
        // mis.targetID = brig->Id();
    }
    else
    {
        mis.requesterID = u->Id();
        // mis.targetID = u->Id();
    }

    mis.targetID = u->Id();
    mis.mission = AMIS_BAI;

    if (u->GetUnitCurrentRole() == GRO_ATTACK)
        mis.context = enemyUnitAdvance;
    else
        mis.context = enemyUnitMove;

    mis.roe_check = ROE_GROUND_FIRE;
    mis.RequestEnemyMission();
}

int RequestAirborneTransport(Unit u)
{
    MissionRequestClass mis;

    // Check if we've already made a request
    if (u->GetCargoId() not_eq FalconNullId)
        return 1;

    // Mark unit as waiting for a transport reply. If we get a replay before we time out,
    // we've got a ticket.
    u->SetCargoId(u->Id());

    // Make the request
    mis.who = u->GetTeam();
    mis.vs = 0;
    mis.flags = REQF_NEEDRESPONSE bitor REQF_ONETRY;
    mis.tot = TheCampaign.CurrentTime + 10 * CampaignMinutes;
    mis.tot_type = TYPE_NE;
    u->GetUnitDestination(&mis.tx, &mis.ty);
    mis.requesterID = u->Id();
    mis.mission = AMIS_AIRCAV;
    mis.context = friendlyUnitAirborneMovement;
    // RV - Biker - 16 choppers for 16 soldiers... does this make sense???
    // mis.aircraft = u->GetTotalVehicles();
    mis.aircraft = rand() % 6;

    if (mis.aircraft < 2)
        mis.aircraft = 2;

    if (mis.aircraft > 4)
        mis.aircraft = 4;

    mis.RequestMission();
    return 1;
}

int RequestMarineTransport(Unit u)
{
    // KCK TODO
    return 1;
}

extern float ReliefCost[RELIEF_TYPES];
extern float CoverValues[COVER_TYPES];

uchar Offsets[8][6][3] = {{{0, 8, 8},
                           {0, 7, 8},
                           {0, 0, 8},
                           {0, 1, 8},
                           {8, 8, 8},
                           {8, 8, 8}}, // Heading 0
                          {{1, 8, 8},
                           {1, 0, 8},
                           {1, 2, 8},
                           {1, 1, 8},
                           {1, 0, 0},
                           {1, 2, 2}}, // Heading 1
                          {{2, 8, 8},
                           {2, 1, 8},
                           {2, 2, 8},
                           {2, 3, 8},
                           {8, 8, 8},
                           {8, 8, 8}}, // Heading 2
                          {{3, 8, 8},
                           {3, 2, 8},
                           {3, 4, 8},
                           {3, 3, 8},
                           {3, 2, 2},
                           {3, 4, 4}}, // Heading 3
                          {{4, 8, 8},
                           {4, 3, 8},
                           {4, 4, 8},
                           {4, 5, 8},
                           {8, 8, 8},
                           {8, 8, 8}}, // Heading 4
                          {{5, 8, 8},
                           {5, 4, 8},
                           {5, 6, 8},
                           {5, 5, 8},
                           {5, 4, 4},
                           {5, 6, 6}}, // Heading 5
                          {{6, 8, 8},
                           {6, 5, 8},
                           {6, 6, 8},
                           {6, 7, 8},
                           {8, 8, 8},
                           {8, 8, 8}}, // Heading 6
                          {{7, 8, 8},
                           {7, 8, 8},
                           {7, 0, 8},
                           {7, 7, 8},
                           {7, 6, 6},
                           {7, 0, 0}}}; // Heading 7


float CoverValue(GridIndex x, GridIndex y, int roadok)
{
    float cov;

    if (not roadok and GetRoad(x, y))
        cov = 0.5F;
    else
        cov = CoverValues[GetCover(x, y)];

    return cov * ReliefCost[GetRelief(x, y)];
}

// This function attempts to find the best place to station a ground unit direction h from x,y.
void FindBestCover(GridIndex x, GridIndex y, CampaignHeading h, GridIndex *cx,
                   GridIndex *cy, int roadok)
{
    GridIndex tx, ty;
    float cov, bcov = 0.0F;
    int i, j;

    // default location
    *cx = x;
    *cy = y;

    if (h < 0 or h > 7)
        return;

    // Traverse possible locations, adding up cover values (1/2 value for surrounding terrain)
    for (i = 0; i < 4 + 2 * (h % 2); i++)
    {
        tx = x + dx[Offsets[h][i][0]] + dx[Offsets[h][i][1]] +
             dx[Offsets[h][i][2]];
        ty = y + dy[Offsets[h][i][0]] + dy[Offsets[h][i][1]] +
             dy[Offsets[h][i][2]];

        if (GetMovementCost(tx, ty, Foot, 0, Here) > MAX_COST)
            continue;

        cov = CoverValue(tx, ty, roadok);

        for (j = 0; j < 8; j++)
            cov += CoverValue(tx + dx[j], ty + dy[j], roadok) / 2.0F;

        if (cov > bcov)
        {
            bcov = cov;
            *cx = tx;
            *cy = ty;
        }
    }
}

// campsim experiment (supplyfall=1, off = stock): the nearest friendly objective behind the third line that is a supply source (city, port,
// depot, army base), as a secondary objective a reserve unit may sit on; NULL when there is none within maxkm or the unit is on it already.
// A starved battalion is sent there to be fed, rather than left holding a front that the pool cannot reach.
Objective FindSupplyFallback(Unit u, int maxkm)
{
    ListClass looklist;
    ListNode lp;
    Objective s, o;
    GridIndex x, y, sx, sy;
    int n, dist, odist;
    uchar team = u->GetTeam();

    memset(CampSearch, 0, sizeof(uchar) * MAX_CAMP_ENTITIES);
    u->GetLocation(&x, &y);
    sx = x;
    sy = y;
    s = FindNearestFriendlyObjective(team, &sx, &sy, 0);

    if (not s)
        return NULL;

    looklist.InsertNewElement(0, s, LADT_SORTED_LIST);

    while (lp = looklist.GetFirstElement())
    {
        dist = lp->GetKey();
        s = (Objective)lp->GetUserData();
        CampSearch[s->GetCampID()] = 1;

        if (dist > maxkm)
            return NULL;

        if (s->IsSupplySource() and not s->IsThirdline() and s->GetObjectiveStatus() >= 50)
        {
            Objective so = s->IsSecondary() ? s : s->GetObjectiveParent();

            if (so and so->GetTeam() == team and so->IsSecondary() and not so->IsNearfront() and not so->IsFrontline() and
                not so->IsSecondline() and not so->IsThirdline())
                return so;
        }

        for (n = 0; n < s->NumLinks(); n++)
        {
            o = s->GetNeighbor(n);

            if (o and not CampSearch[o->GetCampID()] and team == o->GetTeam())
            {
                o->GetLocation(&x, &y);
                s->GetLocation(&sx, &sy);
                odist = dist + FloatToInt32(Distance(x, y, sx, sy));
                looklist.InsertNewElement(odist, o, LADT_SORTED_LIST);
            }
        }

        looklist.Remove(lp);
    }

    return NULL;
}

// Artscout - 2026 (g_bRetreatGroundLinks, off = stock): the retreat search below follows every objective link,
// including the air-only ones (ground cost 255: the Taiwan cross-strait links, an islet airstrip's only link), so
// "3 links back" could be an objective across water. campsim MOVE: 70% of the "no waypoints" failures in Taiwan
// save1/save2 were battalions given such a fall-back RESERVE objective (battalio.cpp:782) and failing to path
// to it every tick. With it, a land unit only follows links a ground unit can use.
bool g_bRetreatGroundLinks = true;

// Can this ground unit walk from where it stands to o by the objective links? Used to refuse a fall-back or
// rear-to-front objective on another island or land piece (g_bRetreatGroundLinks). True when switched off.
int GroundReachable(Unit u, Objective o)
{
    GridIndex ux, uy;
    PathClass p;

    if (not g_bRetreatGroundLinks or not o or u->GetDomain() != DOMAIN_LAND)
        return 1;

    u->GetLocation(&ux, &uy);

    {
        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);

        if (GroundSeparated(ux, uy, ox, oy)) // g_bLandPieces: another island or peninsula, whatever the links say
            return 0;
    }

    Objective from = FindNearestObjective(ux, uy, NULL);

    return not from or from == o or u->GetUnitObjectivePath(&p, from, o) > 0;
}

// Try and find the nearest objective of the specified depth (number of moves)
// away from the front line. We need to actually follow links to make sure
// it's possible to move here.
Objective FindRetreatPath(Unit u, int depth, int flags)
{
    ListClass looklist;
    ListNode lp;
    Objective s, o;
    GridIndex x, y, sx, sy;
    int n, dist, odist;
    uchar team;

    // Reset search array
    memset(CampSearch, 0, sizeof(uchar) * MAX_CAMP_ENTITIES);
    u->GetLocation(&x, &y);
    team = u->GetTeam();
    sx = x;
    sy = y;
    s = FindNearestFriendlyObjective(team, &sx, &sy, 0);

    if (s)
    {
        dist = FloatToInt32(Distance(x, y, sx, sy));

        if (dist > MIN_RETREAT_DISTANCE_IF_BEHIND_LINES)
        {
            // Shucks, we're probably gonna surrender.
            return NULL;
        }

        looklist.InsertNewElement(dist, s, LADT_SORTED_LIST);

        while (lp = looklist.GetFirstElement())
        {
            CampSearch[s->GetCampID()] = 1;
            dist = lp->GetKey();
            s = (Objective)lp->GetUserData();

            // Add all our neighbors to the list
            for (n = 0; n < s->NumLinks(); n++)
            {
                o = s->GetNeighbor(n);

                if (o and not CampSearch[o->GetCampID()] and
                    team == o->GetTeam())
                {
                    if (g_bRetreatGroundLinks and u->GetDomain() == DOMAIN_LAND and
                        s->GetNeighborCost(n, NoMove) >= 255.0F)
                        continue;

                    o->GetLocation(&x, &y);
                    odist = dist + FloatToInt32(Distance(x, y, sx, sy));
                    looklist.InsertNewElement(odist, o, LADT_SORTED_LIST);

                    if (flags bitand FIND_SECONDARYONLY and
                        not o->IsSecondary())
                        continue;

                    if (depth > 2 and (o->IsFrontline() or o->IsSecondline() or
                                       o->IsThirdline()))
                        continue;
                    else if (depth == 2 and
                             (o->IsFrontline() or o->IsSecondline()))
                        continue;
                    else if (o->IsFrontline())
                        continue;

                    if (not GroundReachable(u, o))
                        continue;

                    // The list should purge itself here, when it gets deleted
                    return o;
                }
            }

            looklist.Remove(lp);
        }
    }

    // Shucks, we're probably gonna surrender.
    return NULL;
}

/* Old Version - This worked, but sometimes found some pretty bizarre
/* locations, as it essentially looked at low VU_IDs first rather than
/* based on distance
Objective FindRetreatPath(Unit u, int depth, int flags)
{
FalconPrivateList looklist(&AllObjFilter);
VuListIterator myit(&looklist);
Objective s,o;
int n,team;
GridIndex x,y;

// Reset search array
memset(CampSearch,0,sizeof(uchar)*MAX_CAMP_ENTITIES);
u->GetLocation(&x,&y);
s = FindNearestObjective(x,y,NULL);
if ( not s)
return NULL;
looklist.ForcedInsert(s);
team = u->GetTeam();

// Keep branching out in objective links until I find a valid objective
while (s = GetFirstObjective(&myit))
{
CampSearch[s->GetCampID()] = 1;
for (n=0; n<s->NumLinks(); n++)
{
o = s->GetNeighbor(n);
if (o and not CampSearch[o->GetCampID()] and team == o->GetTeam())
{
looklist.ForcedInsert(o);
if (flags bitand FIND_SECONDARYONLY and not o->IsSecondary())
continue;
if (depth > 2 and (o->IsFrontline() or o->IsSecondline() or o->IsThirdline()))
continue;
else if (depth == 2 and (o->IsFrontline() or o->IsSecondline()))
continue;
else if (o->IsFrontline())
continue;
return o;
}
}
if (s)
looklist.Remove(s);
}
// Shucks, we're probably gonna surrender.
return NULL;
}
 */

int MinAdjustLevel(Unit u)
{
    Unit e;
    int adjt = 0, num = 0;

    if (u->Real())
        return FloatToInt32(u->AdjustForSupply() * 100.0F);

    e = u->GetFirstUnitElement();

    while (e)
    {
        adjt += FloatToInt32(e->AdjustForSupply() * 100.0F);
        num++;
        e = u->GetNextUnitElement();
    }

    if (not num)
        return 0;

    return adjt / num;
}

int FindUnitSupportRole(Unit u)
{
    UnitClassDataType *uc;

    uc = u->GetUnitClassData();

    if (not uc)
        return 0;

    if (uc->Role == GRO_FIRESUPPORT or uc->Role == GRO_AIRDEFENSE or
        uc->Role == GRO_ENGINEER)
        return uc->Role;

    return 0;
}

int GetGroundRole(int orders)
{
    int role = GRO_RESERVE;

    switch (orders)
    {
    case GORD_CAPTURE:
    case GORD_SECURE:
        role = GRO_ATTACK;
        break;

    case GORD_ASSAULT:
        role = GRO_ATTACK;
        // role = GRO_ASSAULT; // We need GRO_ASSAULT to do this, but the role is attack
        break;

    case GORD_AIRBORNE:
        role = GRO_ATTACK;
        // role = GRO_AIRBORNE; // We need GRO_AIRBORNE to do this, but the role is attack
        break;

    case GORD_COMMANDO:
        role = GRO_AIRDEFENSE;
        // role = GRO_AIRBORNE; // We need GRO_AIRBORNE to do this, but the role is air defense
        break;

    case GORD_DEFEND:
        role = GRO_DEFENSE;
        break;

    case GORD_SUPPORT:
        role = GRO_FIRESUPPORT;
        break;

    case GORD_REPAIR:
        role = GRO_ENGINEER;
        break;

    case GORD_AIRDEFENSE:
        role = GRO_AIRDEFENSE;
        break;

    case GORD_RADAR:
    case GORD_RECON:
        role = GRO_RECON;
        break;

    case GORD_RESERVE:
    default:
        role = GRO_RESERVE;
        break;
    }

    return role;
}

int GetGroundOrders(int role)
{
    int orders = GRO_RESERVE;

    switch (role)
    {
    case GRO_ATTACK:
        return GORD_CAPTURE;
        break;

    case GRO_ASSAULT:
        return GORD_ASSAULT;
        break;

    case GRO_AIRBORNE:
        return GORD_AIRBORNE;
        break;

    case GRO_DEFENSE:
        return GORD_DEFEND;
        break;

    case GRO_AIRDEFENSE:
        return GORD_AIRDEFENSE;
        break;

    case GRO_FIRESUPPORT:
        return GORD_SUPPORT;
        break;

    case GRO_ENGINEER:
        return GORD_REPAIR;
        break;

    case GRO_RECON:
        return GORD_RADAR;
        break;

    case GRO_RESERVE:
    default:
        return GORD_RESERVE;
        break;
    }

    return 0;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::SetOrders(uchar o)
{
    orders = o;

    MakeGndUnitDirty(DIRTY_ORDERS, DDP[111].priority);
    // MakeGndUnitDirty (DIRTY_ORDERS, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::SetDivision(short d)
{
    division = d;

    MakeGndUnitDirty(DIRTY_DIVISION, DDP[112].priority);
    // MakeGndUnitDirty (DIRTY_DIVISION, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::SetAObj(VU_ID id)
{
    aobj = id;

    MakeGndUnitDirty(DIRTY_AOBJ, DDP[113].priority);
    // MakeGndUnitDirty (DIRTY_AOBJ, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::SetSObj(VU_ID id)
{
    sobj = id;

    MakeGndUnitDirty(DIRTY_SOBJ, DDP[114].priority);
    // MakeGndUnitDirty (DIRTY_SOBJ, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::SetPObj(VU_ID id)
{
    pobj = id;

    MakeGndUnitDirty(DIRTY_POBJ, DDP[115].priority);
    // MakeGndUnitDirty (DIRTY_POBJ, SEND_EVENTUALLY);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::MakeGndUnitDirty(Dirty_Ground_Unit bits, Dirtyness score)
{
    if ((not IsLocal()) or (VuState() not_eq VU_MEM_ACTIVE))
    {
        return;
    }

    if (not IsAggregate() and (score not_eq SEND_RELIABLEANDOOB))
    {
        score = static_cast<Dirtyness>(score << 4);
    }

    dirty_ground_unit or_eq bits;

    MakeDirty(DIRTY_GROUND_UNIT, score);
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

void GroundUnitClass::WriteDirty(uchar **stream)
{
    unsigned char *ptr;

    ptr = *stream;

    MonoPrint("  GU %08x", dirty_ground_unit); //me123

    // Encode it up
    *(uchar *)ptr = (uchar)dirty_ground_unit;
    ptr += sizeof(uchar);

    if (dirty_ground_unit bitand DIRTY_ORDERS)
    {
        *(uchar *)ptr = orders;
        ptr += sizeof(uchar);
    }

    if (dirty_ground_unit bitand DIRTY_DIVISION)
    {
        *(short *)ptr = division;
        ptr += sizeof(short);
    }

    if (dirty_ground_unit bitand DIRTY_AOBJ)
    {
        *(VU_ID *)ptr = aobj;
        ptr += sizeof(VU_ID);
    }

    if (dirty_ground_unit bitand DIRTY_SOBJ)
    {
        *(VU_ID *)ptr = sobj;
        ptr += sizeof(VU_ID);
    }

    if (dirty_ground_unit bitand DIRTY_POBJ)
    {
        *(VU_ID *)ptr = pobj;
        ptr += sizeof(VU_ID);
    }

    dirty_ground_unit = 0;
    //sfr: was not updating stream, added here
    *stream = ptr;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
//sfr: here we go again...
void GroundUnitClass::ReadDirty(VU_BYTE **stream, long *rem)
{
    unsigned char bits;

    memcpychk(&bits, stream, sizeof(unsigned char), rem);

    if (bits bitand DIRTY_ORDERS)
    {
        memcpychk(&orders, stream, sizeof(uchar), rem);
    }

    if (bits bitand DIRTY_DIVISION)
    {
        memcpychk(&division, stream, sizeof(short), rem);
    }

    if (bits bitand DIRTY_AOBJ)
    {
        memcpychk(&aobj, stream, sizeof(VU_ID), rem);
    }

    if (bits bitand DIRTY_SOBJ)
    {
        memcpychk(&sobj, stream, sizeof(VU_ID), rem);
    }

    if (bits bitand DIRTY_POBJ)
    {
        memcpychk(&pobj, stream, sizeof(VU_ID), rem);
    }
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
