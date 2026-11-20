#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <math.h>
#include <float.h>
#include <map>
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
#include "msginc/gndtaskingmsg.h"
#include "msginc/campdatamsg.h"
#include "aiinput.h"
#include "division.h"
#include "cmpclass.h"
#include "threadmgr.h"
#include "classtbl.h"
#include "falcsess.h"
#include "brief.h"
#include "campstr.h"

//sfr: added buffer chk
#include "invalidbufferexception.h"

#include "debuggr.h"

// Artscout - 2026: a unit already executing an attack is not drafted into the reserve (see AssignUnits).
// OFF by default: measured on save1 it cut the 722nd Mech's destination changes 71 -> 62 and its track
// 876 -> 687 km, but Korea's fragile seed 1 ran out the clock at 240 h (gate 2 of 3 instead of 3 of 3).
// The remaining churn comes from the other tasking passes rotating CAPTURE/SECURE/DEFEND/RESERVE, so the
// fix belongs there -- make an order sticky per unit rather than filtering the reserve list.
bool g_bNoDraftAttackers = true;    // re-trial on top of the terrain-aware link graph (build 18:04)
#include "railnet.h" // Artscout - 2026: trains and riders take no GTM orders

// =====================
// Debug Mode
// =====================

#ifdef DEBUG
//#define KEV_GDEBUG 0
#endif

extern void debugprintf(LPSTR dbgFormat, ...);

//#define MonoPrint  debugprintf

// ======================================================================
// Externals
// ======================================================================

extern char* UnitTypeStr(Unit u, int stype, char buffer[]);
extern int FindUnitSupportRole(Unit u);
extern costtype CostToArrive(Unit u, int orders, GridIndex x, GridIndex y,
                             Objective t);

// ======================================================================
// GTM (Ground Tasking Manager) Build ground tasking orders for each team
// ======================================================================

// Assignedment modes
#define GTM_MODE_BEST                                                          \
    0 // Find the best unit for these orders, regardless of distance
#define GTM_MODE_FASTEST                                                       \
    1 // Find a reasonable unit who can get there the fastest.

#define MAX_GTMU_SCORE 32000
#define MIN_ALLOWABLE_ROLE_SCORE 10

#define COLLECTABLE_HP_OBJECTIVES 5

// campsim GTMNEAR: far capture orders re-pointed at a nearer target [0], or left (none in reach) [1]
int gGtmNearest[8][2];

#define COLLECT_RESERVE 0x01
#define COLLECT_CAPTURE 0x02
#define COLLECT_SECURE 0x04
#define COLLECT_ASSAULT 0x08
#define COLLECT_AIRBORNE 0x10
#define COLLECT_COMMANDO 0x20
#define COLLECT_DEFEND 0x40
#define COLLECT_SUPPORT 0x80
#define COLLECT_REPAIR 0x100
#define COLLECT_AIRDEFENSE 0x200
#define COLLECT_RECON 0x400
#define COLLECT_RADAR 0x800

float DM, IM;
int Assigned;
int AssignmentDistance;

int sOffensiveAssigned, sOffensiveDesired;

extern char OrderStr[GORD_LAST][15];

#ifdef KEV_GDEBUG
int Priority, ReSearch, LastDiv;
int ObjCount[GORD_LAST], UnitCount[GORD_LAST], AssignedCount[GORD_LAST];
char GTMBuf[40];
ulong Time[GORD_LAST], ScoreTime, PickTime, ListBuildTime;
#endif

int ScoreObjectiveOffensive(float uod, float odd, float ofd, float ufd,
                            float im, float sm, int basescore, int priority);
int ScoreObjectiveDefensive(float uod, float odd, float ofd, float ufd,
                            float im, float sm, int basescore, int priority);
int ScoreObj(int orders, int os, int ss, int ps, int pps, int fs);
int GetTopPriorityObjectives(int team,
                             _TCHAR* buffers[COLLECTABLE_HP_OBJECTIVES]);
void CleanupUnitlist(VuLinkedList* unitList);

// =====================
// Class Functions
// =====================

// constructors
GroundTaskingManagerClass::GroundTaskingManagerClass(ushort type, Team t)
    : CampManagerClass(type, t)
{
    flags = 0;
    topPriority = 0;
    memset(canidateList, 0, sizeof(void*) * GORD_LAST);
    memset(objList, 0, sizeof(void*) * GORD_LAST);
}

GroundTaskingManagerClass::GroundTaskingManagerClass(VU_BYTE** stream,
                                                     long* rem)
    : CampManagerClass(stream, rem)
{
    memcpychk(&flags, stream, sizeof(short), rem);
    topPriority = 0;
    memset(canidateList, 0, sizeof(void*) * GORD_LAST);
    memset(objList, 0, sizeof(void*) * GORD_LAST);
}

GroundTaskingManagerClass::GroundTaskingManagerClass(FILE* file)
    : CampManagerClass(file)
{
    fread(&flags, sizeof(short), 1, file);
    topPriority = 0;
    memset(canidateList, 0, sizeof(void*) * GORD_LAST);
    memset(objList, 0, sizeof(void*) * GORD_LAST);
}

GroundTaskingManagerClass::~GroundTaskingManagerClass()
{
}

int GroundTaskingManagerClass::SaveSize(void)
{
    return CampManagerClass::SaveSize() + sizeof(short);
}

int GroundTaskingManagerClass::Save(VU_BYTE** stream)
{
    CampManagerClass::Save(stream);
    memcpy(*stream, &flags, sizeof(short));
    *stream += sizeof(short);
    return GroundTaskingManagerClass::SaveSize();
}

int GroundTaskingManagerClass::Save(FILE* file)
{
    int retval = 0;

    if (not file)
        return 0;

    retval += CampManagerClass::Save(file);
    retval += fwrite(&flags, sizeof(short), 1, file);
    return retval;
}

void GroundTaskingManagerClass::DoCalculations(void)
{
    Objective o;
    int score, fs, es, i;
    float d;
    Team t;
    GridIndex x, y;
    POData pd;

    // Don't do this if we're not active, or not owned by this machine
    if (not(TeamInfo[owner]->flags bitand TEAM_ACTIVE) or not IsLocal())
        return;

    topPriority = 0;
    VuListIterator poit(POList);
    o = GetFirstObjective(&poit);

    while (o not_eq NULL)
    {
        // Get score for proximity to front
        o->GetLocation(&x, &y);
        d = DistanceToFront(x, y);
        fs = FloatToInt32((200.0F - d) * 0.2F);

        t = o->GetTeam();
        pd = GetPOData(o);
        es = 0;

        // Get score for enemy strength
        if (d < 100.0F)
        {
            for (i = 1; i < NUM_TEAMS; i++)
            {
                if (GetRoE(owner, i, ROE_GROUND_FIRE))
                    es +=
                        pd->ground_assigned[i] /
                        50; // 1 assignment pt = 1 vehicle, so 1 enemy strength pt per 50 vehs..
            }

            if (es > 30)
                es = 30; // Cap enemy strength after 1500 vehicles

            if (owner not_eq t)
                es = -es + (rand() % 5) - 2;
        }

        score = fs + es + (rand() % 5);

        if (o->GetObjectivePriority() > 95)
            score += 50;

        if (o->GetObjectivePriority() > 90)
            score += 20;
        else
            score += o->GetObjectivePriority() - 80;

        // os = (o->GetObjectivePriority()-80)*3;
        // score = os + fs + es + (rand()%5);

        if (score < 0)
            score = 0;

        if (score > 100)
            score = 100;

        // Minimum of 1 priority if it's owned by us.
        if (not score and t == owner)
            score = 1;

        // KCK: AI's air and ground priorities are identical for now
        if (not(pd->flags bitand GTMOBJ_SCRIPTED_PRIORITY))
        {
            pd->ground_priority[owner] = score;
            pd->air_priority[owner] = score;
            // KCK: player_priority only used now if it's >= 0
            // if ( not (pd->flags bitand GTMOBJ_PLAYER_SET_PRIORITY))
            // pd->player_priority[owner] = pd->air_priority[owner];
        }

        if (not GetRoE(owner, t, ROE_GROUND_CAPTURE) and owner not_eq t)
            pd->ground_priority[owner] = 0;

        if (not GetRoE(owner, t, ROE_AIR_ATTACK) and owner not_eq t)
            pd->air_priority[owner] = 0;

        if (score > topPriority)
        {
            topPriority = score;
            priorityObj = o->GetCampID();
        }

        o = GetNextObjective(&poit);
    }
}

// Artscout - 2026 (g_bAlliedCapture): the allied armies folded into this team (China, Russia into DPRK) get CAPTURE orders of their own whatever
// the team's posture is, once AlliedCounterMin of them are within AlliedCounterKm of the front. The team stays DEFENSIVE (its Korean battalions
// keep their defend and reserve orders) and the enemy is not forced onto the defensive.
extern bool g_bAlliedCapture;
extern int g_nAlliedCounterMin;
extern int AlliedAtFront(int who);

int GroundTaskingManagerClass::Task(void)
{
    int done = 0;
    int count = 0, collect;
    int action;
    bool alliedCap = false;

    // Don't do this if we're not active, or not owned by this machine
    if (not(TeamInfo[owner]->flags bitand TEAM_ACTIVE) or not IsLocal())
        return 0;

    action = TeamInfo[owner]->GetGroundActionType();

    // Check for offensive grinding to a halt
    if (action == GACTION_OFFENSIVE and
        TeamInfo[owner]->GetGroundAction()->actionPoints == 0)
    {
        TeamInfo[owner]->SelectGroundAction();
        action = TeamInfo[owner]->GetGroundActionType();
    }

#ifdef DEBUG
    ulong time; //,newtime;
    time = GetTickCount();
#endif

    {
        extern int gGtmAction[NUM_TEAMS][8];
        gGtmAction[owner][action bitand 7]++;
    }

    Cleanup();

    // Choose types of orders we can give
    collect = COLLECT_AIRDEFENSE bitor COLLECT_SUPPORT bitor
              COLLECT_REPAIR bitor COLLECT_RESERVE bitor COLLECT_DEFEND bitor
              COLLECT_RADAR;

    alliedCap = g_bAlliedCapture and action not_eq GACTION_OFFENSIVE and AlliedAtFront(owner) >= g_nAlliedCounterMin;

    if (alliedCap)
        collect or_eq COLLECT_CAPTURE;

    if (action == GACTION_OFFENSIVE)
        collect or_eq COLLECT_CAPTURE bitor COLLECT_ASSAULT bitor
                      COLLECT_AIRBORNE bitor COLLECT_COMMANDO bitor
                      COLLECT_SECURE;
    else if (action == GACTION_MINOROFFENSIVE)
        collect or_eq COLLECT_SECURE;
    else if (action == GACTION_CONSOLIDATE)
        collect or_eq COLLECT_SECURE;

#ifdef KEV_GDEBUG
    ulong ltime;
    ltime = GetTickCount();
#endif

    if (CollectGroundAssets(collect))
    {
#ifdef KEV_GDEBUG
        ListBuildTime = GetTickCount() - ltime;
#endif

        // AlliedCapture: only the allied battalions are candidates for capture
        if (alliedCap)
        {
            USNode nextc = canidateList[GORD_CAPTURE], curc;

            while (nextc)
            {
                curc = nextc;
                nextc = curc->next;

                if (curc->unit->GetCountry() == owner)
                    canidateList[GORD_CAPTURE] = canidateList[GORD_CAPTURE]->Remove(curc);
            }

            AssignUnits(GORD_CAPTURE, GTM_MODE_FASTEST);
        }

        // Give orders based on action type
        switch (action)
        {
        case GACTION_OFFENSIVE:
            // Full offensive - priorities are offensive, securing, then defense
            AssignUnits(GORD_CAPTURE, GTM_MODE_FASTEST);
            // if (NavalSuperiority(owner) >= STATE_CONTESTED)
            AssignUnits(GORD_ASSAULT, GTM_MODE_BEST);
            // if (AirSuperiority(owner) >= STATE_CONTESTED)
            {
                AssignUnits(GORD_AIRBORNE, GTM_MODE_BEST);
                AssignUnits(GORD_COMMANDO, GTM_MODE_BEST);
            }
            AssignUnits(GORD_SECURE, GTM_MODE_FASTEST);
            AssignUnits(GORD_DEFEND, GTM_MODE_BEST);
            break;

        case GACTION_MINOROFFENSIVE:
            // Consolidation/Counterattack phase - priorities are securing objectives then defense
            AssignUnits(GORD_SECURE, GTM_MODE_BEST);
            AssignUnits(GORD_DEFEND, GTM_MODE_BEST);

        case GACTION_CONSOLIDATE:
            // Cautious consolidation phase - priorities are defense, then securing objectives
            AssignUnits(GORD_DEFEND, GTM_MODE_FASTEST);
            AssignUnits(GORD_SECURE, GTM_MODE_BEST);
            break;

        case GACTION_DEFENSIVE:
        default:
            // Defensive posture - priorities are defense only
            AssignUnits(GORD_DEFEND, GTM_MODE_FASTEST);
            break;
        }

        // Now do the things we do all the time:
        AssignUnits(GORD_AIRDEFENSE, GTM_MODE_FASTEST);
        AssignUnits(GORD_SUPPORT, GTM_MODE_FASTEST);
        AssignUnits(GORD_REPAIR, GTM_MODE_FASTEST);
        AssignUnits(GORD_RADAR, GTM_MODE_FASTEST);
        AssignUnits(GORD_RESERVE, GTM_MODE_BEST);

        // Artscout - 2026 (g_bGtmCaptureNearest, off = stock): a battalion sent to capture something farther
        // than g_nGtmCaptureMaxKm (60 km if unset) is re-pointed at the nearest objective that is a valid
        // capture target for us, even one that already has its units -- it attacks where it stands rather than
        // crossing the front.
        // g_bGtmCaptureBestScore: instead of the nearest, the best-scoring valid target within reach -- the GTM's
        // own capture score (ScoreObj: its priority + its secondary's + its primary's - distance to the front),
        // the nearest one on a tie.
        extern bool g_bGtmCaptureNearest;
        extern bool g_bGtmCaptureBestScore;
        extern int g_nGtmCaptureMaxKm;

        if ((g_bGtmCaptureNearest or g_bGtmCaptureBestScore) and (action == GACTION_OFFENSIVE or alliedCap))
        {
            const float lim = g_nGtmCaptureMaxKm > 0 ? (float)g_nGtmCaptureMaxKm : 60.0F;
            VuListIterator uit(AllParentList);

            for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            {
                if (u->GetTeam() not_eq owner or not u->IsBattalion() or u->GetUnitOrders() not_eq GORD_CAPTURE or
                    u->PlayerHeld() or (action not_eq GACTION_OFFENSIVE and u->GetCountry() == owner))
                    continue;

                Objective t = u->GetUnitObjective();
                GridIndex ux, uy, tx, ty;
                u->GetLocation(&ux, &uy);

                if (not t)
                    continue;

                t->GetLocation(&tx, &ty);

                if (Distance(ux, uy, tx, ty) <= lim)
                    continue;

                Objective best = NULL;
                float bestd = lim;
                int bests = -1000000;
                VuListIterator oit(AllObjList);

                for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
                {
                    GridIndex ox, oy;
                    o->GetLocation(&ox, &oy);
                    const float d = Distance(ux, uy, ox, oy);

                    if (d > lim or not IsValidObjective(GORD_CAPTURE, o))
                        continue;

                    if (g_bGtmCaptureBestScore)
                    {
                        Objective so = o->IsSecondary() ? o : o->GetObjectiveParent();
                        Objective po = (so and not so->IsPrimary()) ? so->GetObjectiveParent() : so;
                        const int sc = ScoreObj(GORD_CAPTURE, o->GetObjectivePriority(),
                                                so ? so->GetObjectivePriority() : 0,
                                                po ? po->GetObjectivePriority() : 0, 0,
                                                FloatToInt32(DistanceToFront(ox, oy)));

                        if (sc > bests or (sc == bests and d < bestd))
                        {
                            bests = sc;
                            bestd = d;
                            best = o;
                        }
                    }
                    else if (d < bestd)
                    {
                        bestd = d;
                        best = o;
                    }
                }

                if (best)
                {
                    extern int gGtmNearest[8][2];
                    gGtmNearest[owner % 8][0]++;
                    ((Battalion)u)->SetUnitOrders(GORD_CAPTURE, best->Id());
                }
                else
                {
                    extern int gGtmNearest[8][2];
                    gGtmNearest[owner % 8][1]++;
                }
            }
        }
    }

    // Check if our tasking failed to meet at least 50 of our offensive requests
    if (sOffensiveDesired and sOffensiveAssigned < sOffensiveDesired / 2)
        TeamInfo[owner]->GetGroundAction()->actionPoints = 0;

#ifdef KEV_GDEBUG
    int i;
    MonoPrint("Assigned:     ");

    for (i = 0; i < GORD_LAST; i++)
        MonoPrint("%3d  ", AssignedCount[i]);

    MonoPrint("%3d\n", Assigned);
    MonoPrint("Time (s):     ");

    for (i = 0; i < GORD_LAST; i++)
        MonoPrint("%3.1f  ", (float)(Time[i] / 1000.0F));

    MonoPrint("\n");
#endif

    Cleanup();

#ifdef KEV_GDEBUG
    newtime = GetTickCount();
    MonoPrint("Ground tasking for team %d: %d ms\n", owner, newtime - time);
#endif

    return Assigned;
}

void GroundTaskingManagerClass::Setup(void)
{
    for (int i = 0; i < GORD_LAST; i++)
    {
        canidateList[i] = NULL;
        objList[i] = NULL;
    }

#ifdef KEV_GDEBUG
    ScoreTime = PickTime = ListBuildTime;
#endif
    Assigned = 0;
}

void GroundTaskingManagerClass::Cleanup(void)
{
    for (int i = 0; i < GORD_LAST; i++)
    {
        if (canidateList[i])
            canidateList[i] = canidateList[i]->Purge();

        if (objList[i])
            objList[i] = objList[i]->Purge();

#ifdef KEV_GDEBUG
        ObjCount[i] = 0;
        UnitCount[i] = 0;
        AssignedCount[i] = 0;
        Time[i] = 0;
#endif
    }

    sOffensiveAssigned = sOffensiveDesired = 0;
    Assigned = 0;
}

// Artscout - 2026 (g_bGtmCaptureFront, off = stock): an enemy objective on the front line that is not
// a secondary -- a bridge, junction, SAM site, rail stop -- may be a capture target. Stock only targets
// secondaries within three links of the front; the rest change hands only when a unit passes through.
// When the next secondaries sit four or more links behind a chain of such objectives nothing is ever
// sent, and the front freezes. campsim seed 103: Pyongyang (#680) stayed 4 links behind ROK's #259
// (SAM site -> town -> junction) from h48 to the end, with zero valid capture targets near the city.
static int CaptureFrontOK(Objective o)
{
    extern bool g_bGtmCaptureFront;
    return g_bGtmCaptureFront and o->IsFrontline();
}

// campsim experiment (chinaown=1): China stays a team of its own, allied to the North. Its tasking may then use the ally's objectives to stage on,
// defend and hold (stock: only its own, and a team whose own objectives are 400 km from the front never gets near it)
extern bool g_bChinaOwn;

static inline bool OwnerOrAlly(int owner, Objective o)
{
    const int t = o->GetTeam();

    return owner == t or (g_bChinaOwn and t > 0 and GetTTRelations(owner, t) == Allied);
}

// ArtFollowFront (gndunit.cpp, ArtFollowObjective): guns without a brigade follow the nearest friendly attack or defence.
// Here it only fixes a stock typo in BuildObjectiveLists that left the artillery-site score's front distance stale.
extern bool g_bArtFollowFront;

// Determine if this objective can accept the passed orders
int GroundTaskingManagerClass::IsValidObjective(int orders, Objective o)
{
    if (o and o->GetType() == TYPE_BRIDGE and RailIsBridgeObjective(o->Id())) // no links: unreachable (railnet.cpp)
        return 0;

    if (not o)
        return 0;

    switch (orders)
    {
    case GORD_CAPTURE:
        if ((o->IsSecondary() or CaptureFrontOK(o)) and o->IsNearfront() and
            GetRoE(owner, o->GetTeam(), ROE_GROUND_CAPTURE) == ROE_ALLOWED)
            return 1;

        break;

    case GORD_SECURE:
        if (o->IsSecondary() and OwnerOrAlly(owner, o) and
            (o->IsFrontline() or o->IsSecondline()))
            return 1;

        break;

    case GORD_ASSAULT:
        if (o->IsSecondary() and not o->IsNearfront() and o->IsBeach() and
            GetRoE(owner, o->GetTeam(), ROE_GROUND_CAPTURE) == ROE_ALLOWED)
            return 1;

        break;

    case GORD_AIRBORNE:
        if (o->IsSecondary() and not o->IsNearfront() and
            GetRoE(owner, o->GetTeam(), ROE_GROUND_CAPTURE) ==
                ROE_ALLOWED) // and not defended)
            return 1;

        break;

    case GORD_COMMANDO:
        if (o->CommandoSite() and
            GetRoE(owner, o->GetTeam(), ROE_GROUND_CAPTURE) == ROE_ALLOWED)
            return 1;

        break;

    case GORD_DEFEND:
        if (o->IsSecondary() and o->IsNearfront() and OwnerOrAlly(owner, o) and
            not o->Abandoned())
            return 1;

        break;

    case GORD_SUPPORT:
        if (OwnerOrAlly(owner, o) and o->ArtillerySite())
            return 1;

        break;

    case GORD_REPAIR:
        if (OwnerOrAlly(owner, o) and o->NeedRepair() and
            o->GetObjectiveStatus() < 51)
            return 1;

        break;

    case GORD_AIRDEFENSE:
        if (OwnerOrAlly(owner, o) and o->SamSite())
            return 1;

        break;

    case GORD_RECON:
        return 0;
        break;

    case GORD_RADAR:
        if (OwnerOrAlly(owner, o) and o->RadarSite())
            return 1;

        break;

    case GORD_RESERVE:
    default:
        if (o->IsSecondary() and OwnerOrAlly(owner, o) and not o->IsNearfront())
            return 1;

        break;
    }

    return 0;
}

// KCK: This is an admittidly hackish way of determining which lists to add the objective to,
// but it's either this or call IsValidObjective() for each order type which would require many
// more checks.. HOWEVER, we need to keep this and IsValidObjective() in sync (they must agree)
int GroundTaskingManagerClass::GetAddBits(Objective o, int to_collect)
{
    int add_now = to_collect;

    if (not o)
        return 0;

    // A rail bridge objective (railnet.cpp) has no links: no ground unit can be sent to it
    if (o->GetType() == TYPE_BRIDGE and RailIsBridgeObjective(o->Id()))
        return 0;

    if (not o->IsSecondary())
        add_now and_eq compl(COLLECT_RESERVE bitor (CaptureFrontOK(o) ? 0 : COLLECT_CAPTURE) bitor
                             COLLECT_SECURE bitor COLLECT_ASSAULT bitor
                             COLLECT_AIRBORNE bitor COLLECT_DEFEND);

    if (o->IsNearfront())
        add_now and_eq
            compl(COLLECT_RESERVE bitor COLLECT_ASSAULT bitor COLLECT_AIRBORNE);
    else
        add_now and_eq compl(COLLECT_CAPTURE bitor COLLECT_DEFEND);

    if (not OwnerOrAlly(owner, o))
        add_now and_eq
            compl(COLLECT_RESERVE bitor COLLECT_SECURE bitor
                  COLLECT_DEFEND bitor COLLECT_SUPPORT bitor
                  COLLECT_REPAIR bitor COLLECT_AIRDEFENSE bitor COLLECT_RADAR);

    if (GetRoE(owner, o->GetTeam(), ROE_GROUND_CAPTURE) not_eq ROE_ALLOWED)
        add_now and_eq compl(COLLECT_CAPTURE bitor COLLECT_ASSAULT bitor
                             COLLECT_AIRBORNE bitor COLLECT_COMMANDO);

    if (o->Abandoned())
        add_now and_eq compl COLLECT_DEFEND;

    if (not o->IsFrontline() and not o->IsSecondline())
        add_now and_eq compl(COLLECT_SECURE);

    if (not o->IsBeach())
        add_now and_eq compl(COLLECT_ASSAULT);

    if (1) // defended
        add_now and_eq compl(COLLECT_AIRBORNE);

    if (not o->CommandoSite())
        add_now and_eq compl(COLLECT_COMMANDO);

    if (not o->ArtillerySite())
        add_now and_eq compl(COLLECT_SUPPORT);

    if (not o->NeedRepair() or o->GetObjectiveStatus() > 50)
        add_now and_eq compl(COLLECT_REPAIR);

    if (not o->SamSite())
        add_now and_eq compl(COLLECT_AIRDEFENSE);

    if (not o->RadarSite())
        add_now and_eq compl(COLLECT_RADAR);

    return add_now;
}

double gCapSect[8][3][4]; // campsim CAPSECT: [team][band] capture objectives listed, candidate units, capture orders given, sum of objective scores

int ScoreObj(int orders, int os, int ss, int ps, int pps, int fs)
{
    switch (orders)
    {
    case GORD_CAPTURE:
    case GORD_SECURE:
    case GORD_ASSAULT:
    case GORD_AIRBORNE:
    case GORD_DEFEND:
    case GORD_RECON:
        return os + ss + ps - fs;
        break;

    case GORD_SUPPORT:
        return os - fs;
        break;

    case GORD_COMMANDO:
    case GORD_RADAR:
        return os;
        break;

    case GORD_REPAIR:
        return os + ss + ps;
        break;

    case GORD_AIRDEFENSE:
        return os + ss + ps;
        break;

    case GORD_RESERVE:
    default:

        // KCK EXPERIMENTAL: Only assign reserve objectives which are near the front
        if (fs > 60 or fs < 20)
            return 0;

        // END EXPERIMENTAL
        return ss + ps * 2 - fs * 4;
        break;
    }

    return 0;
}

int GroundTaskingManagerClass::BuildObjectiveLists(int to_collect)
{
    Objective o = NULL, so = NULL, po = NULL;
    int add_now = 0, os = 0, ss = 0, ps = 0, pps = 0, fs = 0;

    // Create the objective lists
    VuListIterator objit(AllObjList);
    o = GetFirstObjective(&objit);

    while (o)
    {
        add_now = GetAddBits(o, to_collect);

        if (add_now)
        {
            so = po = o;

            if (not so->IsSecondary())
                so = o->GetObjectiveParent();

            if (not so)
            {
                po = NULL;
                ps = os = ss = 0;
            }
            else if (not po->IsPrimary())
                po = so->GetObjectiveParent();

            os = o->GetObjectivePriority();

            if (so)
                ss = so->GetObjectivePriority();

            if (po)
            {
                POData pd = GetPOData(po);
                pps = pd->ground_priority[owner];
                ps = po->GetObjectivePriority();
            }

            if (add_now bitand
                (COLLECT_RESERVE bitor COLLECT_CAPTURE bitor
                 COLLECT_SECURE bitor COLLECT_ASSAULT bitor
                 COLLECT_AIRBORNE bitor COLLECT_DEFEND bitor
                 (g_bArtFollowFront ? COLLECT_SUPPORT : GORD_SUPPORT))) // stock typo: GORD_SUPPORT (7) is not a COLLECT_ bit
            {
                GridIndex ox, oy;
                o->GetLocation(&ox, &oy);
                fs = FloatToInt32(DistanceToFront(ox, oy));
            }

            // Now insert it in the proper lists
            for (int i = 0; i < GORD_LAST; i++)
            {
                if (not(add_now bitand (0x01 << i)))
                    continue;

                if (i == GORD_CAPTURE)
                    sOffensiveDesired++;

#ifdef KEV_GDEBUG
                ObjCount[i]++;
#endif
                GODNode new_node = new GndObjDataType();
                new_node->obj = o;
                new_node->priority_score = ScoreObj(i, os, ss, ps, pps, fs);

                if (not objList[i])
                    objList[i] = new_node;

                objList[i] =
                    objList[i]->Insert(new_node, GODN_SORT_BY_PRIORITY);

                // KCK EXPERIMENTAL: Try adding certain objectives twice
                // (non-secondary objectives, which g_bGtmCaptureFront lets in, can have no primary)
                if (i == GORD_CAPTURE and
                    TeamInfo[owner]->GetGroundActionType() ==
                        GACTION_OFFENSIVE and
                    o->GetObjectivePrimary() and
                    TeamInfo[owner]->GetGroundAction()->actionObjective ==
                        o->GetObjectivePrimary()->Id())
                {
                    new_node = new GndObjDataType();
                    new_node->obj = o;
                    new_node->priority_score = ScoreObj(i, os, ss, ps, pps, fs);
                    objList[i] =
                        objList[i]->Insert(new_node, GODN_SORT_BY_PRIORITY);
                }

                // END EXPERIMENTAL

                // Artscout - 2026 (g_nGtmCaptureUnits, 1 = stock): one list node is one battalion
                // (AssignObjective gives each node a single unit), so list a capture objective N times
                // to let N battalions attack it in one cycle.
                if (i == GORD_CAPTURE)
                {
                    extern int g_nGtmCaptureUnits;

                    for (int extra = 1; extra < g_nGtmCaptureUnits and extra < 8; extra++)
                    {
                        new_node = new GndObjDataType();
                        new_node->obj = o;
                        new_node->priority_score = ScoreObj(i, os, ss, ps, pps, fs);
                        objList[i] = objList[i]->Insert(new_node, GODN_SORT_BY_PRIORITY);
                    }
                }
            }
        }

        o = GetNextObjective(&objit);
    }

    return 1;
}

void GroundTaskingManagerClass::AddToList(Unit u, int orders)
{
    USNode curu;

    if (orders == GORD_CAPTURE)
        sOffensiveAssigned++;

#ifdef KEV_GDEBUG
    UnitCount[orders]++;
#endif
    curu = new UnitScoreNode;
    curu->unit = u;
    curu->score = u->GetUnitRoleScore(GetGroundRole(orders), CALC_MAX,
                                      USE_VEH_COUNT bitor IGNORE_BROKEN);

    if (not canidateList[orders])
        canidateList[orders] = curu;

    canidateList[orders] =
        canidateList[orders]->Insert(curu, USN_SORT_BY_SCORE);
}

// Artscout - 2026: progress of units kept on a capture order (g_bGtmKeepCapture). A unit that has not
// moved 1 km in g_nGtmKeepCaptureStall hours toward the same objective is stalled -- typically it cannot
// path to it -- and is handed back to normal tasking. Session-only state, rebuilt as units are seen.
struct CaptureProgress
{
    VU_ID objective;
    GridIndex x, y;
    CampaignTime since;
};
static std::map<VU_ID, CaptureProgress> sCaptureProgress;

static int CaptureStalled(Unit u, Objective o)
{
    extern int g_nGtmKeepCaptureStall;
    GridIndex x, y;
    u->GetLocation(&x, &y);
    CaptureProgress &p = sCaptureProgress[u->Id()];

    if (p.objective not_eq o->Id() or abs(p.x - x) + abs(p.y - y) >= 1 or not p.since)
    {
        p.objective = o->Id();
        p.x = x;
        p.y = y;
        p.since = TheCampaign.CurrentTime;
        return 0;
    }

    return g_nGtmKeepCaptureStall > 0 and
           TheCampaign.CurrentTime - p.since > (CampaignTime)g_nGtmKeepCaptureStall * CampaignHours;
}

// Why each unit is or is not offered for a capture order, per AddToLists call (campsim GTMWHY):
// [0] kept capture, [1] kept another valid order, [2] immobile, [3] broken, [4] supply < 50,
// [5] single-role (artillery/AD/engineer), [6] capture candidate, [7] mobile but not capture-capable,
// [8] kept order was SECURE, [9] kept order was DEFEND.
int gGtmWhy[NUM_TEAMS][10] = {{0}};
int gKeepWhy[NUM_TEAMS][8] = {{0}}; // campsim KEEPWHY (see AddToLists)
int g_nCaptureNextKm = 0;
int gCapNext[NUM_TEAMS][2] = {{0}}; // campsim: CaptureNextKm [0] next target found near the unit, [1] none in reach

// campsim experiment switch (supplyfall=1): starved battalions are sent to the nearest supply source behind the third line; moves counted
bool g_bSupplyFallback = false;
int gSupplyFallbackMoves = 0;

// HoldReleaseKm (cfg, campsim holdrelease=KM, 0 = stock) and AttackersAttack (cfg, campsim attackers=1, off = stock): see the "valid
// orders are kept" rule in AddToLists. gHoldRel: per team, holders released [0] because no enemy was near, [1] because attack role.
int g_nHoldReleaseKm = 0;
bool g_bAttackersAttack = false;
int gHoldRel[NUM_TEAMS][2] = {{0}};

static bool EnemyBattalionNear(Unit u, int owner, float km)
{
#ifdef VU_GRID_TREE_Y_MAJOR
    VuGridIterator it(RealUnitProxList, u->YPos(), u->XPos(), (BIG_SCALAR)GridToSim((short)(km + 1)));
#else
    VuGridIterator it(RealUnitProxList, u->XPos(), u->YPos(), (BIG_SCALAR)GridToSim((short)(km + 1)));
#endif
    GridIndex ux, uy;
    u->GetLocation(&ux, &uy);

    for (Unit e = (Unit)it.GetFirst(); e; e = (Unit)it.GetNext())
    {
        if (not e->IsBattalion() or e->IsDead() or GetRoE(owner, e->GetTeam(), ROE_GROUND_FIRE) not_eq ROE_ALLOWED)
            continue;

        GridIndex ex, ey;
        e->GetLocation(&ex, &ey);

        if (Distance(ux, uy, ex, ey) <= km)
            return true;
    }

    return false;
}

void GroundTaskingManagerClass::AddToLists(Unit u, int to_collect)
{
    int i, role;
    int* why = gGtmWhy[owner];

    // Artscout - 2026: a train, or a battalion riding one, is run by railnet.cpp (BattalionClass::MoveUnit
    // hands it over), so it takes no orders here and must not use up a reserve slot (GtmReservesPerCycle).
    if (u->IsTrain() or RailIsRiding(u) or RailIsMobilising(u))
        return;

    // campsim experiment (g_bSupplyFallback, off = stock): a battalion under half supply that is not attacking is sent to the nearest
    // supply source behind the third line, and stays there until it is back above 80%. Checked before the "valid orders are kept" rule,
    // which is what leaves a starved garrison holding its front.
    {
        extern bool g_bSupplyFallback;
        static uchar sFell[MAX_CAMP_ENTITIES];

        if (g_bSupplyFallback and u->IsBattalion() and u->GetUnitNormalRole() not_eq GRO_FIRESUPPORT and u->GetMovementType() not_eq NoMove)
        {
            int id = u->GetCampID();
            int sup = u->GetUnitSupply();

            if (sup >= 80)
                sFell[id] = 0;
            else if (sup < 50)
                sFell[id] = 1;

            if (sFell[id] and u->GetUnitOrders() not_eq GORD_CAPTURE)
            {
                Objective cur = u->GetUnitObjective();
                extern int gSupplyFallbackMoves;

                if (cur and cur->IsSecondary() and cur->IsSupplySource() and not cur->IsThirdline() and not cur->IsNearfront())
                {
                    AssignUnit(u, GORD_RESERVE, cur, 999);   // already fed here: stay until back above 80%
                    return;
                }

                Objective fb = FindSupplyFallback(u, 250);

                if (fb and fb not_eq cur)
                {
                    gSupplyFallbackMoves++;
                    AssignUnit(u, GORD_RESERVE, fb, 999);
                    return;
                }
            }
        }
    }

    // Artscout - 2026 (g_bGtmKeepCapture, off = stock): a unit attacking a target that is still a
    // valid capture objective keeps it. Stock re-plans it every cycle: it is only kept when the side is
    // on full OFFENSIVE this cycle (posture flips to consolidate drop every attacker) and its objective
    // is still in this cycle's list. campsim CAPORD, seed 101, first 96 h: of 235 capture orders, 93
    // ended with the objective taken and 82 were cancelled by the GTM while the target was still valid.
    {
        extern bool g_bGtmKeepCapture;
        Objective o = u->GetUnitObjective();

        // CaptureNextKm (cfg, campsim capnext=KM, 0 = stock): when an attacker's target has fallen (it is now ours, taken by this unit
        // or a neighbour), it takes the best-scoring valid capture target within KM of where it stands -- the next objective down the
        // line -- instead of re-entering the pool, where AssignUnits handed it a new target more than 30 km away 75-85% of the time
        // (mean 49-102 km; campsim KEEPWHY), so battalions zig-zagged across the front.
        {
            extern int g_nCaptureNextKm, gCapNext[NUM_TEAMS][2];

            if (g_nCaptureNextKm > 0 and u->GetUnitOrders() == GORD_CAPTURE and o and OwnerOrAlly(owner, o) and not u->Broken() and
                u->GetUnitSupply() >= 50 and TeamInfo[owner]->GetGroundActionType() == GACTION_OFFENSIVE)
            {
                const float lim = (float)g_nCaptureNextKm;
                GridIndex ux, uy;
                u->GetLocation(&ux, &uy);
                Objective best = NULL;
                float bestd = lim;
                int bests = -1000000;
                VuListIterator oit(AllObjList);

                for (Objective c = GetFirstObjective(&oit); c; c = GetNextObjective(&oit))
                {
                    GridIndex cx, cy;
                    c->GetLocation(&cx, &cy);
                    const float d = Distance(ux, uy, cx, cy);

                    if (d > lim or not IsValidObjective(GORD_CAPTURE, c))
                        continue;

                    Objective so = c->IsSecondary() ? c : c->GetObjectiveParent();
                    Objective po = (so and not so->IsPrimary()) ? so->GetObjectiveParent() : so;
                    const int sc = ScoreObj(GORD_CAPTURE, c->GetObjectivePriority(), so ? so->GetObjectivePriority() : 0,
                                            po ? po->GetObjectivePriority() : 0, 0, FloatToInt32(DistanceToFront(cx, cy)));

                    if (sc > bests or (sc == bests and d < bestd))
                        bests = sc, bestd = d, best = c;
                }

                gCapNext[owner][best ? 0 : 1]++;

                if (best)
                {
                    sOffensiveAssigned++;
                    AssignUnit(u, GORD_CAPTURE, best, 999);

                    if (objList[GORD_CAPTURE])
                        objList[GORD_CAPTURE] = objList[GORD_CAPTURE]->Remove(best);

                    return;
                }
            }
        }

        // campsim KEEPWHY: why a unit on capture orders is not kept: [0] kept, [1] no objective, [2] broken, [3] target now ours or an
        // ally's, [4] target no longer near the front, [5] other invalid (ROE, type), [6] stalled
        if (g_bGtmKeepCapture and u->GetUnitOrders() == GORD_CAPTURE)
        {
            extern int gKeepWhy[NUM_TEAMS][8];
            int *kw = gKeepWhy[owner];

            if (not o)
                kw[1]++;
            else if (u->Broken())
                kw[2]++;
            else if (not IsValidObjective(GORD_CAPTURE, o))
                kw[OwnerOrAlly(owner, o) ? 3 : not o->IsNearfront() ? 4 : 5]++;
        }

        if (g_bGtmKeepCapture and u->GetUnitOrders() == GORD_CAPTURE and o and not u->Broken() and
            IsValidObjective(GORD_CAPTURE, o) and not CaptureStalled(u, o))
        {
            extern int gKeepWhy[NUM_TEAMS][8];
            gKeepWhy[owner][0]++;
            sOffensiveAssigned++;
            AssignUnit(u, GORD_CAPTURE, o, 999);
            why[0]++;

            if (objList[GORD_CAPTURE])
                objList[GORD_CAPTURE] = objList[GORD_CAPTURE]->Remove(o);

            return;
        }

        if (g_bGtmKeepCapture and u->GetUnitOrders() == GORD_CAPTURE and o and not u->Broken() and IsValidObjective(GORD_CAPTURE, o))
        {
            extern int gKeepWhy[NUM_TEAMS][8];
            gKeepWhy[owner][6]++; // valid but stalled
        }
    }

    // On the offensive, a holder (secure / defend) may be released to attack:
    // HoldReleaseKm -- no enemy battalion within that many km (a holder facing an enemy stays);
    // AttackersAttack -- attack-role battalions (armour, mech) do not hold while the side attacks.
    // Stock keeps any still-valid order: campsim seed 4, a full-strength armoured battalion held a town 17 km behind the
    // fighting on SECURE for 109 h while its side was on the offensive.
    const bool offensive = TeamInfo[owner]->GetGroundActionType() == GACTION_OFFENSIVE;
    const bool attackRole = g_bAttackersAttack and offensive and u->GetUnitNormalRole() == GRO_ATTACK;
    bool release = false;

    if (offensive and (u->GetUnitOrders() == GORD_SECURE or u->GetUnitOrders() == GORD_DEFEND) and not u->Broken() and
        u->GetUnitSupply() >= 50)
    {
        if (attackRole)
            release = true, gHoldRel[owner][1]++;
        else if (g_nHoldReleaseKm > 0 and not EnemyBattalionNear(u, owner, (float)g_nHoldReleaseKm))
            release = true, gHoldRel[owner][0]++;
    }

    // Units with valid orders are not reassigned
    if (u->GetUnitOrders() not_eq GRO_RESERVE and not release)
    {
        int orders = u->GetUnitOrders();

        if ((to_collect bitand (0x01 << orders)) and
            IsValidObjective(orders, u->GetUnitObjective()))
        {
            Objective o = u->GetUnitObjective();
            GODNode curo = objList[orders];

            while (curo)
            {
                if (curo->obj == o)
                {
                    if (orders == GORD_CAPTURE)
                        sOffensiveAssigned++;

#ifdef KEV_GDEBUG
                    UnitCount[orders]++;
#endif
                    AssignUnit(u, orders, o, 999);
                    why[orders == GORD_CAPTURE ? 0 : 1]++;
                    why[8] += orders == GORD_SECURE;
                    why[9] += orders == GORD_DEFEND;

                    // Their objective is removed from the satisfy list
                    if (objList[orders])
                        objList[orders] = objList[orders]->Remove(o);

                    return;
                }

                curo = curo->next;
            }
        }
    }

    // Immobile units just do what they do best..
    if (u->GetMovementType() == NoMove)
    {
        GridIndex x, y;
        Objective o;
        float d = -1.0F;
        u->GetLocation(&x, &y);
        o = FindNearestObjective(x, y, &d);

        if (not o or d > 2.0F or
            GetRoE(o->GetTeam(), owner, ROE_GROUND_FIRE) == ROE_ALLOWED)
        {
            // Overrun
            u->KillUnit();
            return;
        }

        i = GetGroundOrders(u->GetUnitNormalRole());
#ifdef KEV_GDEBUG
        UnitCount[i]++;
#endif
        why[2]++;
        AssignUnit(u, i, o, 999);

        if (objList[i])
            objList[i] = objList[i]->Remove(o);

        return;
    }

    // Broken/unsupplied units get tasked as reserve only
    if (u->Broken() or u->GetUnitSupply() < 50)
    {
        why[u->Broken() ? 3 : 4]++;
        AddToList(u, GORD_RESERVE);
        return;
    }

    u->SetUnitOrders(GORD_RESERVE);
    u->SetAssigned(0);

    // Check for one role units
    role = u->GetUnitNormalRole();

    if (role == GRO_FIRESUPPORT or role == GRO_AIRDEFENSE or
        role == GRO_ENGINEER) // KCK: Radar units here?
    {
        why[5]++;
        AddToList(u, GetGroundOrders(role));
        AddToList(u, GORD_RESERVE);
        return;
    }

    if ((to_collect bitand (0x01 << GORD_CAPTURE)) and
        u->GetUnitRoleScore(GetGroundRole(GORD_CAPTURE), CALC_MAX, 0) > MIN_ALLOWABLE_ROLE_SCORE)
        why[6]++;
    else
        why[7]++;

    // Add it to a list for each type of orders it's capible of performing
    for (i = 0; i < GORD_LAST; i++)
    {
        if (not(to_collect bitand (0x01 << i)))
            continue;

        if (i == GORD_ASSAULT and u->GetUnitNormalRole() not_eq GRO_ASSAULT)
            continue;

        if (i == GORD_COMMANDO and not u->Commando())
            continue;

        if (i == GORD_AIRBORNE and u->GetUnitNormalRole() not_eq GRO_AIRBORNE)
            continue;

        if (i == GORD_SUPPORT or i == GORD_REPAIR or i == GORD_AIRDEFENSE)
            continue;

        if (i == GORD_RADAR and u->GetUnitNormalRole() not_eq GRO_RECON)
            continue;

        if (attackRole and (i == GORD_SECURE or i == GORD_DEFEND))
            continue;

        if (not i or u->GetUnitRoleScore(GetGroundRole(i), CALC_MAX, 0) >
                         MIN_ALLOWABLE_ROLE_SCORE)
        {
            // Add to canidate list
            AddToList(u, i);
        }
    }
}

// Gather up all units for this team
int GroundTaskingManagerClass::CollectGroundAssets(int to_collect)
{
    Unit u, pu;
    int count = 0, objListBuilt = 0;

    // Create the unit lists
    VuListIterator myit(AllParentList);
    u = GetFirstUnit(&myit);

    while (u)
    {
        if (u->GetTeam() == owner and u->GetDomain() == DOMAIN_LAND and
            not u->Scripted())
        {
            // We've got at least one unit to assign - build our objective lists
            if (not objListBuilt)
            {
                Setup();
                BuildObjectiveLists(to_collect);
                objListBuilt = 1;
            }

            u->RallyUnit(MIN_TASK_GROUND);
            u->UpdateParentStatistics();

            // We want to order support battalions individually.
            if (not u->Real() and FindUnitSupportRole(u))
            {
                pu = u;
                u = pu->GetFirstUnitElement();

                while (u)
                {
                    AddToLists(u, to_collect);
                    count++;
                    u = pu->GetNextUnitElement();
                }
            }
            else
            {
                AddToLists(u, to_collect);
                count++;
            }
        }

        u = GetNextUnit(&myit);
    }

    return count;
}

int gReCap[NUM_TEAMS][5] = {{0}}; // campsim KEEPWHY: capture -> different capture target: [0] count, new target from the unit <10 km, 10-30, >30, [4] km sum

int GroundTaskingManagerClass::AssignUnit(Unit u, int orders, Objective o,
                                          int score)
{
    if (orders == GORD_CAPTURE and o and u->GetUnitOrders() == GORD_CAPTURE and u->GetUnitObjective() and u->GetUnitObjective() not_eq o)
    {
        GridIndex ux, uy, ox, oy;
        u->GetLocation(&ux, &uy);
        o->GetLocation(&ox, &oy);
        const float d = Distance(ux, uy, ox, oy);
        int *r = gReCap[owner];
        r[0]++, r[d < 10 ? 1 : d < 30 ? 2 : 3]++, r[4] += (int)d;
    }

    Objective so, po;
    POData pod;
    // SOData sod;

    if (not u or not o)
        return 0;

    // Artscout - 2026: a battalion the player moved keeps the player's order (see
    // BattalionClass::SetUnitOrders). Refusing SetUnitOrders alone was not enough: this
    // function then overwrote the objective directly and set U_ORDERED, which threw away
    // the player's route (campsim holdtest: a held unit ended 34 km from its target).
    {
        extern bool g_bPlayerGroundHold;

        if (g_bPlayerGroundHold and u->PlayerHeld() and not u->Broken())
            return 0;
    }

#ifdef KEV_GDEBUG
    AssignedCount[orders]++;
#endif

    Assigned++;
    {
        extern int gGtmDiag[NUM_TEAMS][GORD_LAST][5];

        if (orders >= 0 and orders < GORD_LAST)
            gGtmDiag[owner][orders][score == 999 ? 4 : 2]++;
    }

    // Set local data right now...
    u->SetAssigned(1);
    u->SetOrdered(1);
    u->SetUnitOrders(orders, o->Id());

    // Now collect the SO and PO from this objective, if we don't already have them
    po = so = o;

    if (not so->IsSecondary() and o->GetObjectiveParent())
        po = so = o->GetObjectiveParent();

    if (not po->IsPrimary() and so->GetObjectiveParent())
        po = so->GetObjectiveParent();

    u->SetUnitObjective(o->Id());
    u->SetUnitSecondaryObj(so->Id());
    u->SetUnitPrimaryObj(po->Id());

    // Increment unit count for this primary
    pod = GetPOData(po);

    if (pod)
        pod->ground_assigned[owner] += u->GetTotalVehicles();

    /* if (so not_eq po)
     {
     sod = GetSOData(so);
     if (sod)
     sod->assigned[owner] += u->GetTotalVehicles();
     }
     */

#ifdef KEV_GDEBUG
    // char name1[128],name2[128];
    // GridIndex x,y,ux,uy;
    // u->GetName(name1,127);
    // o->GetName(name2,127);
    // u->GetLocation(&ux,&uy);
    // o->GetLocation(&x,&y);
    // MonoPrint("%s (%d) %s -> %s (%d) @ %d,%d - d:%d, s:%d\n",name1,u->GetCampID(),OrderStr[orders],name2,o->GetCampID(),x,y,(int)Distance(ux,uy,x,y),score);
#endif
    return 1;
}

// CAMPSIM DIAGNOSTIC (read only by tools/campsim): per team and order type, cumulative
// [0] objectives wanting units, [1] candidate units offered, [2] units newly assigned, [3] calls,
// [4] units confirmed in orders they already had;
// gGtmAction counts GTM cycles by ground action type.
int gGtmDiag[NUM_TEAMS][GORD_LAST][5] = {{{0}}};
int gGtmAction[NUM_TEAMS][8] = {{0}};
int gGtmScoreDiag[NUM_TEAMS][4] = {{0}};

int GroundTaskingManagerClass::AssignUnits(int orders, int mode)
{
    GODNode curo, nexto;
    USNode curu, nextu;
    int ucnt = 0, ocnt = 0, sortBy = GODN_SORT_BY_PRIORITY;

#ifdef KEV_GDEBUG
    ulong time, newtime;
    time = GetTickCount();
#endif

    {
        int no = 0, nu = 0;

        for (GODNode n = objList[orders]; n; n = n->next)
            no++;

        for (USNode n = canidateList[orders]; n; n = n->next)
            nu++;

        gGtmDiag[owner][orders][0] += no;
        gGtmDiag[owner][orders][1] += nu;
        gGtmDiag[owner][orders][3]++;

        // campsim CAPSECT (Korea readout; x bands: west < 400, centre < 470, east): capture objectives and candidate units per band,
        // and the objectives' priority score
        if (orders == GORD_CAPTURE)
        {
            extern double gCapSect[8][3][4];
            GridIndex x, y;

            for (GODNode n = objList[orders]; n; n = n->next)
                if (n->obj)
                {
                    n->obj->GetLocation(&x, &y);
                    double *c = gCapSect[owner % 8][x < 400 ? 0 : x < 470 ? 1 : 2];
                    c[0] += 1, c[3] += n->priority_score;
                }

            for (USNode n = canidateList[orders]; n; n = n->next)
                if (n->unit)
                {
                    n->unit->GetLocation(&x, &y);
                    gCapSect[owner % 8][x < 400 ? 0 : x < 470 ? 1 : 2][1] += 1;
                }
        }
    }

    if (not objList[orders] or not canidateList[orders])
        return 0;

    // Artscout - 2026 (g_bGtmReserveFix, off = stock): drop units that already got orders this cycle
    // BEFORE the reserve step below picks the one(s) closest to the action objective. Stock trims first
    // and removes assigned units after, so on OFFENSIVE -- when the unit nearest the target has just
    // been given a capture order -- the list ends up empty and no reserve ever moves forward
    // (campsim GTM log: ROK "RES ... new 0" in every OFFENSIVE cycle, even at 20 reserves per cycle).
    {
        extern bool g_bGtmReserveFix;

        if (g_bGtmReserveFix and orders == GORD_RESERVE)
        {
            nextu = canidateList[orders];

            while (nextu)
            {
                curu = nextu;
                nextu = curu->next;

                if (curu->unit->Assigned())
                    canidateList[orders] = canidateList[orders]->Remove(curu);
            }

            if (not canidateList[orders])
                return 0;
        }
    }

    // Artscout - 2026 (g_bReserveNoPullback, off = stock): reserve objectives are always 20-60 km behind
    // the front (GetObjectiveScore), so a reserve order to an idle unit already near the front is a step
    // backwards. Stock kept the candidates CLOSEST to the action objective -- the front line -- and sent a
    // healthy front battalion >10 km back ~115 times a run (campsim, 48 h). Idle front units now hold where
    // they are; reserves are drawn from further back.
    {
        extern bool g_bReserveNoPullback;

        if (g_bReserveNoPullback and orders == GORD_RESERVE)
        {
            GridIndex x, y;
            nextu = canidateList[orders];

            while (nextu)
            {
                curu = nextu;
                nextu = curu->next;
                curu->unit->GetLocation(&x, &y);

                // broken or unsupplied units still fall back to refit
                if (not curu->unit->Broken() and curu->unit->GetUnitSupply() >= 50 and
                    DistanceToFront(x, y) < 25.0F)
                    canidateList[orders] = canidateList[orders]->Remove(curu);
            }

            if (not canidateList[orders])
                return 0;
        }
    }

    // Artscout - 2026 (g_bNoDraftAttackers, on): the reserve pass drew on any healthy unit, including one
    // already marching on a capture order, as long as it was more than 25 km from the front (the switch
    // above only protects the front line). Taiwan save1's 722nd Mech was drafted back to a reserve
    // objective and pushed at Dawu again every few hours: 71 destination changes in 233 h, 856 km of track
    // for 36 km net, 79 direction reversals -- a battalion marching on the spot for ten days.
    {
        extern bool g_bNoDraftAttackers;

        if (g_bNoDraftAttackers and orders == GORD_RESERVE)
        {
            nextu = canidateList[orders];

            while (nextu)
            {
                curu = nextu;
                nextu = curu->next;

                const int o = curu->unit->GetUnitOrders();

                // a unit that is executing an attack stays on it
                if (o == GORD_CAPTURE or o == GORD_SECURE or o == GORD_ASSAULT)
                    canidateList[orders] = canidateList[orders]->Remove(curu);
            }

            if (not canidateList[orders])
                return 0;
        }
    }

    // Special case for reserve orders -
    // We're only going to reorder the unit farthest from our primary objective
    if (orders == GORD_RESERVE)
    {
        GridIndex x, y, px = 512, py = 512;
        float ds, bestds = FLT_MAX;
        USNode bestn = NULL;
        Objective po = (Objective)vuDatabase->Find(
            TeamInfo[owner]->GetGroundAction()->actionObjective);

        if (po)
            po->GetLocation(&px, &py);

        // Artscout - 2026: keep the g_nGtmReservesPerCycle candidates closest to the action
        // objective (stock: 1). With one per cycle, DPRK's 100-200 idle units -- China's 43
        // battalions among them once it joins -- reached the front at ~1 an hour (campsim GTM
        // log: ~300 reserve objectives and 108-199 candidates per call, 2-7 moved per 6 h).
        extern int g_nGtmReservesPerCycle;
        const int keep = g_nGtmReservesPerCycle < 1 ? 1 : g_nGtmReservesPerCycle;
        // g_bGtmReserveFarthest: move up the units FARTHEST from the action first, as the
        // original comment above intends -- rear units (China's, once it joins) come forward.
        extern bool g_bGtmReserveFarthest;
        const float sign = g_bGtmReserveFarthest ? -1.0F : 1.0F;

        if (keep == 1)
        {
            nextu = canidateList[orders];

            while (nextu)
            {
                curu = nextu;
                nextu = curu->next;
                curu->unit->GetLocation(&x, &y);
                ds = sign * (float)DistSqu(x, y, px, py);

                if (ds < bestds)
                {
                    bestds = ds;

                    // KCK's original dropped the old best here by removing curu -- the new
                    // best -- instead. Remove the old best.
                    if (bestn)
                        canidateList[orders] = canidateList[orders]->Remove(bestn);

                    bestn = curu;
                }
                else
                    canidateList[orders] = canidateList[orders]->Remove(curu);
            }
        }
        else
        {
            // distance of the keep-th closest candidate; drop everything beyond it
            float nearDs[64];
            int n = 0;

            for (curu = canidateList[orders]; curu; curu = curu->next)
            {
                curu->unit->GetLocation(&x, &y);
                ds = sign * (float)DistSqu(x, y, px, py);
                int i = n < keep and n < 64 ? n++ : (ds < nearDs[n - 1] ? n - 1 : -1);

                if (i < 0)
                    continue;

                nearDs[i] = ds;

                while (i > 0 and nearDs[i - 1] > nearDs[i])
                {
                    float t = nearDs[i - 1];
                    nearDs[i - 1] = nearDs[i];
                    nearDs[i] = t;
                    i--;
                }
            }

            const float cut = n ? nearDs[n - 1] : FLT_MAX;
            nextu = canidateList[orders];

            while (nextu)
            {
                curu = nextu;
                nextu = curu->next;
                curu->unit->GetLocation(&x, &y);

                if (sign * (float)DistSqu(x, y, px, py) > cut)
                    canidateList[orders] = canidateList[orders]->Remove(curu);
            }
        }
    }

    // Maintain canidate list
    nextu = canidateList[orders];

    while (nextu)
    {
        curu = nextu;
        nextu = curu->next;

        if (curu->unit->Assigned())
            canidateList[orders] = canidateList[orders]->Remove(curu);
        else
            ucnt++;
    }

    // Set up our lists
    nexto = objList[orders];

    while (nexto)
    {
        curo = nexto;
        nexto = curo->next;

        if (orders == GORD_REPAIR)
        {
            // RV - Biker - Only repair ABs if they are used by some squadron
            if (curo->obj->GetType() == TYPE_AIRBASE or
                curo->obj->GetType() == TYPE_AIRSTRIP)
            {
                ATMAirbaseClass* atmbase =
                    TeamInfo[curo->obj->GetTeam()]->atm->FindATMAirbase(
                        curo->obj->Id());

                //Biker - That does not work???
                if (atmbase and atmbase->usage < 1)
                {
                    continue;
                }
            }

            GridIndex ox = 0, oy = 0;
            curo->obj->GetLocation(&ox, &oy);
            float dist = DistanceToFront(ox, oy);

            // RV - Biker - Do not repair object near front only if it's a bridge
            extern bool g_bUnitLogicFixes;
            if ((g_bUnitLogicFixes ? curo->obj->GetType() : curo->obj->Type()) not_eq TYPE_BRIDGE and
                (curo->obj->IsFrontline() or curo->obj->IsSecondline() or
                 curo->obj->IsThirdline() or dist < 15.0f))
            {
                if (curo->obj->GetType() == TYPE_BRIDGE) { extern int gAudit2D[16]; gAudit2D[11]++; }
                continue;
            }
        }

        if (ocnt <= ucnt)
        {
            // Only take one objective per available unit (highest priority first)
            curu = canidateList[orders];

            while (curu)
            {
                curo->InsertUnit(curu->unit, curu->score,
                                 ScoreUnitFast(curu, curo, orders, mode));
                curu = curu->next;
            }

            if (curo->unit_options > 0)
                ocnt++;
            else
                objList[orders] = objList[orders]->Remove(curo);
        }
        else
            objList[orders] = objList[orders]->Remove(curo);
    }

    // Assign each objective
    while (objList[orders]) // and canidateList[orders])
    {
        curo = objList[orders] = objList[orders]->Sort(GODN_SORT_BY_OPTIONS);

        if (curo)
            AssignObjective(curo, orders, mode);
    }

    if (canidateList[orders])
        canidateList[orders] = canidateList[orders]->Purge();

#ifdef KEV_GDEBUG
    newtime = GetTickCount();
    Time[orders] = newtime - time;
#endif

    return 1;
}

int checks = 0, runs = 0;

int GroundTaskingManagerClass::AssignObjective(GODNode curo, int orders,
                                               int mode)
{
    USNode curu, bestu;
    int bests, score, retval = 0;

#ifdef KEV_GDEBUG
    ulong time;
    time = GetTickCount();
    runs++;
#endif

    curu = curo->unit_list;
    bests = -30000;
    score = 0;
    bestu = NULL;

    while (curu and curu->distance > bests)
    {
#ifdef KEV_GDEBUG
        checks++;
#endif
        score = ScoreUnit(curu, curo, orders, mode);

        if (score > bests)
        {
            bestu = curu;
            bests = score;
        }

        curu = curu->next;
    }

    if (bestu)
    {
        // Assign this unit this this objective
        retval = AssignUnit(bestu->unit, orders, curo->obj, bestu->score);
        // Remove unit from the lists
        objList[orders]->RemoveUnitFromAll(bestu->unit);
        // canidateList[orders] = canidateList[orders]->Remove(bestu);
    }

    objList[orders] = objList[orders]->Remove(curo);
#ifdef KEV_GDEBUG
    PickTime += GetTickCount() - time;
#endif
    return retval;
}

int GroundTaskingManagerClass::ScoreUnit(USNode curu, GODNode curo, int orders,
                                         int mode)
{
    int score = -32000;
    GridIndex ux, uy, ox, oy;
    costtype cost;

#ifdef KEV_GDEBUG
    ulong time;
    time = GetTickCount();
#endif

    curu->unit->GetLocation(&ux, &uy);

    // Artscout - 2026 (g_nGtmCaptureMaxKm, 0 = stock): a capture target farther than this is not offered to
    // the unit. Targets are filled one at a time, each taking the best free unit, so a western target with no
    // free local units took armour from the east coast (pathing_debug.cam: 6 of 58 capture orders over
    // 100 km, the 8th Armored 160 km to Wondomal with an enemy town 4 km from it).
    {
        extern int g_nGtmCaptureMaxKm;

        if (g_nGtmCaptureMaxKm > 0 and orders == GORD_CAPTURE)
        {
            curo->obj->GetLocation(&ox, &oy);

            if (Distance(ox, oy, ux, uy) > (float)g_nGtmCaptureMaxKm)
                return score;
        }
    }

    cost = CostToArrive(curu->unit, orders, ux, uy, curo->obj);

    // campsim diagnostic: per team, GORD_CAPTURE scorings [0], those refused for cost [1], the lowest cost seen [2] and the limit [3]
    if (orders == GORD_CAPTURE)
    {
        extern int gGtmScoreDiag[NUM_TEAMS][4];
        gGtmScoreDiag[owner][0]++;

        if (cost >= OBJ_GROUND_PATH_MAX_COST)
            gGtmScoreDiag[owner][1]++;

        if (not gGtmScoreDiag[owner][2] or (int)cost < gGtmScoreDiag[owner][2])
            gGtmScoreDiag[owner][2] = (int)cost;

        gGtmScoreDiag[owner][3] = (int)OBJ_GROUND_PATH_MAX_COST;
    }

    if (cost >= OBJ_GROUND_PATH_MAX_COST)
    {
#ifdef KEV_GDEBUG
        ScoreTime += GetTickCount() - time;
#endif
        return score;
    }

    if (mode == GTM_MODE_BEST)
    {
        // Adjust by distance to objective
        curo->obj->GetLocation(&ox, &oy);
        score = curu->score + 100 - FloatToInt32(Distance(ox, oy, ux, uy)) / 5;
        // Adjust by distance from division
        Division div;
        float d;
        curo->obj->GetLocation(&ox, &oy);

        if (div = GetDivisionByUnit(curu->unit))
        {
            div->GetLocation(&ux, &uy);
            d = (float)DistSqu(ux, uy, ox, oy);

            if (d > 900.0F)
                score -= FloatToInt32((d - 900.0F) / 50.0F);
        }
    }
    else if (mode == GTM_MODE_FASTEST)
    {
        // Adjust by cost to objective
        score = FloatToInt32(50 + curu->score / 2.0F - cost);
    }

#ifdef KEV_GDEBUG
    ScoreTime += GetTickCount() - time;
#endif
    return score;
}

int GroundTaskingManagerClass::ScoreUnitFast(USNode curu, GODNode curo,
                                             int orders, int mode)
{
    int score = -32000;
    GridIndex ox, oy, ux, uy;

    curo->obj->GetLocation(&ox, &oy);
    curu->unit->GetLocation(&ux, &uy);

    if (mode == GTM_MODE_BEST)
    {
        score = curu->score + 100 - FloatToInt32(Distance(ox, oy, ux, uy)) / 5;
    }
    else if (mode == GTM_MODE_FASTEST)
    {
        score =
            50 + curu->score / 2 - FloatToInt32(Distance(ox, oy, ux, uy)) / 2;
    }

    return score;
}

void GroundTaskingManagerClass::FinalizeOrders(void)
{
}

// Sends a message to the GTM
void GroundTaskingManagerClass::SendGTMMessage(VU_ID from, short message,
                                               short data1, short data2,
                                               VU_ID data3)
{
    VuTargetEntity* target = (VuTargetEntity*)vuDatabase->Find(OwnerId());
    FalconGndTaskingMessage* togtm = new FalconGndTaskingMessage(Id(), target);

    if (this)
    {
        togtm->dataBlock.from = from;
        togtm->dataBlock.team = owner;
        togtm->dataBlock.messageType = message;
        togtm->dataBlock.data1 = data1;
        togtm->dataBlock.data2 = data2;
        togtm->dataBlock.enemy = data3;
        FalconSendMessage(togtm, TRUE);
    }
}

void GroundTaskingManagerClass::RequestEngineer(Objective o, int division)
{
    Unit u;
    o->SetNeedRepair(1);

    VuListIterator myit(AllParentList);
    u = GetFirstUnit(&myit);

    while (u)
    {
        if (u->GetTeam() == owner and u->GetDomain() == DOMAIN_LAND and
            u->GetUnitNormalRole() == GRO_ENGINEER and
            u->GetUnitDivision() == division and
            u->GetUnitOrders() not_eq GORD_REPAIR)
        {
            u->SetUnitOrders(GORD_REPAIR, o->Id());
            return;
        }

        u = GetNextUnit(&myit);
    }

    // Find the best _free_ engineer to send to this location
}

void GroundTaskingManagerClass::RequestAirDefense(Objective o, int division)
{
}

int GroundTaskingManagerClass::Handle(VuFullUpdateEvent* event)
{
    GroundTaskingManagerClass* tmpGTM =
        (GroundTaskingManagerClass*)(event->expandedData_.get());

    // Copy in new data
    memcpy(&flags, &tmpGTM->flags, sizeof(short));
    return (VuEntity::Handle(event));
}

// ==================
// Global functions
// ==================

int GetTopPriorityObjectives(int team,
                             _TCHAR* buffers[COLLECTABLE_HP_OBJECTIVES])
{
    Objective o;
    _TCHAR tmp[80];
    int i;

    for (i = 0; i < COLLECTABLE_HP_OBJECTIVES; i++)
        buffers[i][0] = 0;

    // JB 010121
    if (not TeamInfo[team])
        return 0;

    o = (Objective)vuDatabase->Find(
        TeamInfo[team]->GetDefensiveAirAction()->actionObjective);

    if (o and
        TeamInfo[team]->GetDefensiveAirAction()->actionType == AACTION_DCA)
        o->GetFullName(tmp, 79, FALSE);
    else
        ReadIndexedString(300, tmp, 10);

    AddStringToBuffer(tmp, buffers[0]);

    o = (Objective)vuDatabase->Find(
        TeamInfo[team]->GetOffensiveAirAction()->actionObjective);

    if (o and TeamInfo[team]->GetOffensiveAirAction()->actionType)
        o->GetFullName(tmp, 79, FALSE);
    else
        ReadIndexedString(300, tmp, 10);

    AddStringToBuffer(tmp, buffers[1]);

    o = (Objective)vuDatabase->Find(
        TeamInfo[team]->GetGroundAction()->actionObjective);

    if (o and
        TeamInfo[team]->GetGroundAction()->actionType < GACTION_MINOROFFENSIVE)
        o->GetFullName(tmp, 79, FALSE);
    else
        ReadIndexedString(300, tmp, 10);

    AddStringToBuffer(tmp, buffers[2]);

    o = (Objective)vuDatabase->Find(
        TeamInfo[team]->GetGroundAction()->actionObjective);

    if (o and
        TeamInfo[team]->GetGroundAction()->actionType >= GACTION_MINOROFFENSIVE)
        o->GetFullName(tmp, 79, FALSE);
    else
        ReadIndexedString(300, tmp, 10);

    AddStringToBuffer(tmp, buffers[3]);

    return 4;
}

// This should encode the current priority of all primary objectives
short EncodePrimaryObjectiveList(uchar teammask, uchar** buffer)
{
    uchar *data, *datahead;
    ListNode lp;
    POData pod;
    short size, count = 0, team, teams = 0;

    // 'teammask' determines which team data we're sending. If no such
    // team exists, there's no reason to send the data. Check for this
    for (team = 0; team < NUM_TEAMS; team++)
    {
        if (not TeamInfo[team])
            teammask and_eq compl(1 << team);
        else if (teammask bitand (1 << team))
            teams++;
    }

    // Determine size
    size = sizeof(uchar) + sizeof(short);
    lp = PODataList->GetFirstElement();

    while (lp)
    {
        count++;
        lp = lp->GetNext();
    }

    size += count * (sizeof(VU_ID) + sizeof(short) * teams);

    // Write the data
    data = datahead = new uchar[size];
    memcpy(data, &teammask, sizeof(uchar));
    data += sizeof(uchar);
    memcpy(data, &count, sizeof(short));
    data += sizeof(short);
    lp = PODataList->GetFirstElement();

    while (lp)
    {
        pod = (POData)lp->GetUserData();
        memcpy(data, &pod->objective, sizeof(VU_ID));
        data += sizeof(VU_ID);

        for (team = 0; team < NUM_TEAMS; team++)
        {
            if (teammask bitand (1 << team))
            {
                memcpy(data, &pod->player_priority[team], sizeof(short));
                data += sizeof(short);
            }
        }

        lp = lp->GetNext();
    }

    *buffer = datahead;

    return size;
}

void DecodePrimaryObjectiveList(uchar* datahead, FalconEntity* fe)
{
    short count, priority;
    uchar team, teammask, *data = datahead;
    POData pod = NULL;
    Objective po;
    VU_ID id;

    ShiAssert(PODataList and PODataList->GetFirstElement())

        memcpy(&teammask, data, sizeof(uchar));
    data += sizeof(uchar);
    memcpy(&count, data, sizeof(short));
    data += sizeof(short);

    while (count)
    {
        memcpy(&id, data, sizeof(VU_ID));
        data += sizeof(VU_ID);
        po = (Objective)vuDatabase->Find(id);

        if (po)
            pod = GetPOData(po);
        else
        {
            // KCK: Remote machines should have built these thingys.
            ShiAssert(0);
        }

        for (team = 0; team < NUM_TEAMS; team++)
        {
            if (teammask bitand (1 << team))
            {
                memcpy(&priority, data, sizeof(short));
                data += sizeof(short);

                if (pod)
                    pod->player_priority[team] = priority;
            }
        }

        count--;
    }

    TheCampaign.Flags and_eq compl CAMP_NEED_PRIORITIES;
}

// This should send the current priority of all primary objectives
void SendPrimaryObjectiveList(uchar teammask)
{
    FalconCampDataMessage* msg;
    int team;

    // If we're not specifying a team, send them all
    if (not teammask)
    {
        for (team = 0; team < NUM_TEAMS; team++)
        {
            if (TeamInfo[team])
                teammask or_eq (1 << team);
        }
    }

#ifdef DEBUG

    for (team = 0; team < NUM_TEAMS; team++)
    {
        if (teammask bitand (1 << team))
            ShiAssert(TeamInfo[team]);
    }

#endif

    msg = new FalconCampDataMessage(FalconNullId, FalconLocalGame, FALSE);

    msg->dataBlock.type = FalconCampDataMessage::campPriorityData;
    msg->dataBlock.size =
        EncodePrimaryObjectiveList(teammask, &msg->dataBlock.data);

    FalconSendMessage(msg, TRUE);
}

// This should save the current priority of all primary objectives to the passes file pointer
void SavePrimaryObjectiveList(char* scenario)
{
    short size, team;
    uchar *data, teammask = 0;
    FILE* fp;

    if ((fp = OpenCampFile(scenario, "pol", "wb")) == NULL)
        return;

    for (team = 0; team < NUM_TEAMS; team++)
    {
        if (TeamInfo[team])
            teammask or_eq (1 << team);
    }

    size = EncodePrimaryObjectiveList(teammask, &data);
    fwrite(data, size, 1, fp);
    CloseCampFile(fp);
    delete data;
}

int LoadPrimaryObjectiveList(char* scenario)
{
    // uchar *data;

    CampaignData cd = ReadCampFile(scenario, "pol");

    if (cd.dataSize == -1)
    {
        return 0;
    }

    DecodePrimaryObjectiveList((uchar*)cd.data, NULL);
    delete cd.data;
    return 1;
}
