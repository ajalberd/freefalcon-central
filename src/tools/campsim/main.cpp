// campsim - headless FreeFalcon campaign simulator.
//
// Loads a campaign (.cam + CampaignDB + theater files), ticks the real
// campaign AI, and reports the outcome. No 3D, no UI, no window:
// FM_CAMPAIGN_OVER is caught on a hidden message-only window.
//
// Usage: campsim.exe [gamedir] [savefile] [days] [seed]

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <set>
#include <map>
#include <vector>
#include <string>
#include <algorithm>
#include <new>
#include <stdarg.h>

#include "f4find.h"

int g_nArtGunTrace = 0; // artgun=1: ARTGUN per-gun lines in the artillery census

struct FightCell { int shots, losses; long sx, sy, n; }; // same layout as unit.cpp's (viewer fights layer)
extern std::map<long, FightCell> gFightCells;
#include "vehicle.h" // GetVehicleName (AIRUSE)
#include "campaign.h"
#include "camplib.h"
#include "cmpclass.h"
#include "asearch.h"
#include "campcell.h"
#include "campterr.h"
#include "camplist.h"
#include "objectiv.h"
#include "unit.h"
#include "team.h"
#include "find.h"
#include "f4vu.h"
#include "falcsess.h"
#include "classtbl.h"
#include "entity.h"
#include "aiinput.h"
#include "tactics.h"
#include "debuggr.h"
#include "threadmgr.h"
#include "weather.h"
#include "simloop.h"
#include "falcuser.h"
#include "setup.h"
#include "radardata.h"
#include "gndunit.h"
#include "path.h"
#include "atm.h"
#include "playerop.h"
#include "battalion.h"
#include "squadron.h"
#include <dbghelp.h>
#include "package.h"
#include "entity.h"
#include "falcent.h"
#include "classtbl.h"
#include "supply.h"
#include "gtmobj.h"

extern "C" {
#include "codelib/resources/reslib/src/resmgr.h"
extern "C++" int gAtmDiag[NUM_TEAMS][24];
extern "C++" int gAirAwareSkip[8];
extern "C++" int gLossDiag[NUM_TEAMS][10];
#include "cmpevent.h"
extern "C++" EventClass **CampEvents;
extern "C++" short CE_Events;
extern "C++" int CondLogSize(void);
extern "C++" int CondLogGet(int i, int *line, int *branch, int *depth, unsigned long *time, int *a, int *b);

// Scripted trigger events (the .tri file): log every change of the fired flag, with the
// numbers the China/Russia triggers test (supply %, aircraft and ground-vehicle counts).
static char gEvPrev[64];
static char gSaveCam[64] = "";
// Reinforcement diagnostics: every campaign hour, how many units are still waiting in the inactive
// list, per kind, with their release levels, next to each team's reinforcement counter.
extern "C++" VuFilteredList *InactiveList;
static void ReinfLog(int hour)
{
    int n[NUM_TEAMS][3];
    int lowest[NUM_TEAMS][3];
    int staleInList = 0;
    memset(n, 0, sizeof(n));

    for (int t = 0; t < NUM_TEAMS; t++)
        for (int k = 0; k < 3; k++)
            lowest[t][k] = 999;

    if (InactiveList)
    {
        VuListIterator it(InactiveList);

        for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
        {
            if (!u->Inactive())
            {
                if (staleInList++ < 4 && (hour == 1 || hour == 12))
                    printf("STALE h=%d id=%u team=%d %s camp=%d reinf=%d parent=%d inAll=%d cargo=%d dead=%d veh=%d\n", hour,
                           (unsigned)u->Id().num_, (int)u->GetTeam(),
                           u->IsBattalion() ? "bn" : u->IsSquadron() ? "sq" : u->IsBrigade() ? "brig" : u->IsTaskForce() ? "tf" : "other",
                           (int)u->GetCampID(), (int)u->GetUnitReinforcementLevel(), (int)u->Parent(),
                           AllUnitList->Find(u) ? 1 : 0, (int)u->Cargo(), (int)u->IsDead(), (int)u->GetTotalVehicles());

                continue;
            }
            int k = u->IsBattalion() ? 0 : (u->IsSquadron() ? 1 : 2);
            int t = u->GetTeam();

            if (t >= 0 && t < NUM_TEAMS)
            {
                n[t][k]++;

                if (u->GetUnitReinforcementLevel() < lowest[t][k])
                    lowest[t][k] = u->GetUnitReinforcementLevel();
            }
        }
    }

    printf("REINF h=%d staleInInactiveList=%d", hour, staleInList);

    for (int t = 1; t <= 6; t++)
        if (TeamInfo[t])
            printf(" | T%d ctr=%d bn=%d(min %d) sq=%d(min %d) tf=%d", t, (int)TeamInfo[t]->GetReinforcement(), n[t][0],
                   lowest[t][0], n[t][1], lowest[t][1], n[t][2]);

    printf("\n");
    fflush(stdout);
}

static void CheckEventLog(CampaignTime startTime)
{
    if (!CampEvents)
        return;

    // Which #IF branches led to the actions (cmpevent.cpp's condition history).
    static int condSeen = 0;

    for (; condSeen < CondLogSize(); condSeen++)
    {
        int line, branch, depth, a, b;
        unsigned long t;

        if (CondLogGet(condSeen, &line, &branch, &depth, &t, &a, &b))
            printf("COND tri line %d %s depth %d at min %d | a=%d b=%d\n", line, branch ? "ELSE" : "IF", depth,
                   (int)((t - startTime) / CampaignMinutes), a, b);
    }

    for (int i = 1; i < CE_Events && i < 64; i++)
    {
        char now = (CampEvents[i] && CampEvents[i]->HasFired()) ? 1 : 0;

        if (now != gEvPrev[i])
        {
            gEvPrev[i] = now;
            TeamStatusType *r = TeamInfo[6] ? TeamInfo[6]->GetCurrentStats() : NULL;
            TeamStatusType *k = TeamInfo[2] ? TeamInfo[2]->GetCurrentStats() : NULL;
            printf("EVENT %d %s at min %d (day %d) | DPRK supply=%d ac=%d gnd=%d | ROK ac=%d gnd=%d\n", i,
                   now ? "FIRED" : "reset", (int)((TheCampaign.CurrentTime - startTime) / CampaignMinutes),
                   TheCampaign.GetCampaignDay(), r ? (int)r->supplyLevel : -1, r ? (int)r->aircraft : -1,
                   r ? (int)r->groundVehs : -1, k ? (int)k->aircraft : -1, k ? (int)k->groundVehs : -1);
            fflush(stdout);
        }
    }
}

}

// Defined in stubs.cpp (winmain.cpp normally provides these).
void CampsimSetupGlobals(void);
void CampsimSetSeed(unsigned int seed);
extern void CampsimDumpMoveDiag(void);
// The movement counters live in an optional engine patch (tools/campsim/movement-diag.patch).
// Without it this resolves to the empty stub in stubs.cpp.
#pragma comment(linker, "/alternatename:?CampsimDumpMoveDiag@@YAXXZ=?CampsimDumpMoveDiagStub@@YAXXZ")
void CampsimSetAppWindow(HWND win);

extern void InitVU(void);
extern VU_ID gPlayerSquadronId;
extern AS_DataClass *ASD;
extern char FalconPictureDirectory[_MAX_PATH];

// campaign.cpp's internal tick entry points.
void DoCampaignLoop(int startup);
void UpdateParentUnits(CampaignTime deltatime);
void UpdateRealUnits(CampaignTime deltatime);

static bool gEndGame = false;
static int gEndGameResult = 0;

// The game's sim loop pumps the main VU message queue. campsim has no sim
// loop, so this tiny thread does that job for JoinGame/insert broadcasts.
// Held by the pump while it drains the VU queue and by the timeline recorder
// while it walks the unit/objective lists, so a frame never sees a list that
// is being edited.
static CRITICAL_SECTION gVuLock;

static volatile LONG gPumpRun = 1;

static DWORD WINAPI CampsimVuPump(LPVOID)
{
    while (gPumpRun)
    {
        EnterCriticalSection(&gVuLock);

        if (gMainThread)
            gMainThread->Update(0);

        LeaveCriticalSection(&gVuLock);

        Sleep(1);
    }

    return 0;
}

// The campaign thread lock-steps with the sim loop (NEW_SYNC): it blocks in
// ThreadManager::campaign_wait_for_sim until the sim thread signals. The real
// sim loop does that; campsim's tickler stands in for it so Suspend/Resume
// handshakes complete.
// CAMPSIM_HANGDUMP=1: break into an attached debugger after 90s so a hang can
// be captured with a stack (used during bring-up).
static DWORD WINAPI CampsimHangWatchdog(LPVOID)
{
    Sleep(90000);
    printf("WATCHDOG: breaking into debugger\n");
    fflush(stdout);
    DebugBreak();
    return 0;
}

static volatile LONG gTicklerRun = 1;

static DWORD WINAPI CampsimSimTickler(LPVOID)
{
    while (gTicklerRun)
    {
        ThreadManager::sim_signal_campaign();
        Sleep(1);
    }

    return 0;
}

static LRESULT CALLBACK CampsimWndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == FM_CAMPAIGN_OVER)
    {
        gEndGame = true;
        gEndGameResult = (int)w;
        TheCampaign.EndgameResult = (uchar)w;
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

static HWND CampsimCreateWindow(void)
{
    WNDCLASS wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = CampsimWndProc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.lpszClassName = "campsim-hidden";
    RegisterClass(&wc);
    return CreateWindow("campsim-hidden", "campsim", 0, 0, 0, 0, 0, NULL, NULL,
                        wc.hInstance, NULL);
}

// CheckTriggers ends a campaign by posting FM_CAMPAIGN_OVER to the app window
// (cmpevent.cpp:1065). Drain the queue so CampsimWndProc sees it.
static void CampsimPumpMessages(void)
{
    MSG msg;

    while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
}

static const char *KindName(int k)
{
    switch (k)
    {
    case 0:
        return "battalion";
    case 1:
        return "brigade";
    case 2:
        return "squadron";
    case 3:
        return "taskforce";
    }
    return "other";
}

// 0..3 are the campaign's real units, 4..5 are transient air units the ATM
// creates (flights/packages).
static int KindOf(Unit u)
{
    if (u->IsBattalion())
        return 0;
    if (u->IsBrigade())
        return 1;
    if (u->IsSquadron())
        return 2;
    if (u->IsTaskForce())
        return 3;
    if (u->IsFlight())
        return 4;
    if (u->IsPackage())
        return 5;
    return -1;
}

template <typename L>
static void CountUnitList(L *list, int counts[NUM_TEAMS][6], int *total)
{
    VuListIterator uit(list);
    Unit u = GetFirstUnit(&uit);

    while (u)
    {
        int k = KindOf(u);
        int t = u->GetTeam();

        if (k >= 0 && t >= 0 && t < NUM_TEAMS)
            counts[t][k]++;

        (*total)++;
        u = GetNextUnit(&uit);
    }
}

// Ground tasking diagnostics (gtm.cpp gGtmDiag/gGtmAction): per team, over the last period,
// the ground posture and, per order type, objectives wanting units and candidates offered per
// call, units newly assigned and units confirmed in orders they already had.
extern "C++" int gGtmDiag[NUM_TEAMS][GORD_LAST][5];
extern "C++" int gGtmAction[NUM_TEAMS][8];
extern "C++" int gGtmWhy[NUM_TEAMS][10];
extern "C++" int gSupplyUse[8][4];

static void GtmLog(int hour)
{
    static int prev[NUM_TEAMS][GORD_LAST][5], prevAct[NUM_TEAMS][8];
    static const char *ord[] = {"RES", "CAP", "SEC", "ASL", "ABN", "CMD", "DEF", "SUP", "REP", "AD", "RCN", "RAD"};
    static const char *act[] = {"none", "defensive", "consolidate", "minor-off", "OFFENSIVE", "?5", "?6", "?7"};

    for (int t : {2, 5, 6})
    {
        char buf[1024];
        int n = sprintf(buf, "GTM h=%d team %d posture:", hour, t);

        for (int a = 0; a < 8; a++)
            if (gGtmAction[t][a] - prevAct[t][a])
                n += sprintf(buf + n, " %s=%d", act[a], gGtmAction[t][a] - prevAct[t][a]);

        n += sprintf(buf + n, " |");

        for (int o = 0; o < GORD_LAST && o < 12; o++)
        {
            int d[5];

            for (int k = 0; k < 5; k++)
                d[k] = gGtmDiag[t][o][k] - prev[t][o][k];

            if (d[3])
                n += sprintf(buf + n, " %s obj/call %d cand/call %d new %d kept %d;", ord[o], d[0] / d[3], d[1] / d[3],
                             d[2], d[4]);
        }

        printf("%s\n", buf);

        // Why units were or were not offered for capture (gtm.cpp gGtmWhy), per GTM cycle.
        {
            static int prevWhy[NUM_TEAMS][10];
            static const char *why[] = {"keptCAP", "keptOther", "immobile", "broken", "supply<50",
                                        "singleRole", "CAPcand", "notCapable", "(kept SEC", "kept DEF)"};
            int calls = 0;

            for (int a = 0; a < 8; a++)
                calls += gGtmAction[t][a] - prevAct[t][a];

            n = sprintf(buf, "GTMWHY h=%d team %d per cycle:", hour, t);

            for (int k = 0; k < 10; k++)
                n += sprintf(buf + n, " %s %d", why[k], calls ? (gGtmWhy[t][k] - prevWhy[t][k]) / calls : 0);

            printf("%s\n", buf);
            memcpy(prevWhy[t], gGtmWhy[t], sizeof(prevWhy[t]));

            {
                extern int gGtmScoreDiag[NUM_TEAMS][4];
                printf("GTMCOST h=%d team %d capture scorings %d, refused for path cost %d, lowest cost %d, limit %d\n", hour, t, gGtmScoreDiag[t][0], gGtmScoreDiag[t][1],
                       gGtmScoreDiag[t][2], gGtmScoreDiag[t][3]);
            }
        }

        memcpy(prev[t], gGtmDiag[t], sizeof(prev[t]));
        memcpy(prevAct[t], gGtmAction[t], sizeof(prevAct[t]));
    }

    // Supply need, split: SupplyUnits (supply.cpp) gives each unit need * pool / (sum of needs), and only
    // when that sum is positive. Units holding more than they want report a NEGATIVE need, so a surplus
    // in some units can zero the sum and cut everyone off. Per team: positive and negative needs of
    // battalions and squadrons, and the worst surplus holders.
    for (int t : {2, 6})
    {
        long bp = 0, bn = 0, sp = 0, sn = 0;
        int nbn = 0, nsn = 0, worst[3] = {0, 0, 0};
        unsigned worstId[3] = {0, 0, 0};
        VuListIterator uit(AllUnitList);

        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        {
            if (u->GetTeam() != t || !(u->IsBattalion() || u->IsSquadron()))
                continue;

            int sq = u->IsSquadron();
            int need = 0;

            if (!sq)
                need = u->GetUnitSupplyNeed(FALSE);
            else
            {
                // SquadronClass::GetUnitSupplyNeed also relocates and scrambles the squadron (squadron.cpp),
                // so the logger must not call it; same formula, read only.
                UnitClassDataType *uc = u->GetUnitClassData();
                int want = 0, got = 0;

                for (int i = 0; uc && i < MAXIMUM_WEAPTYPES; i++)
                {
                    want += SquadronStoresDataTable[uc->SpecialIndex].Stores[i];
                    got += ((SquadronClass *)u)->GetUnitStores(i);
                }

                need = (want - got) / SQUADRON_PT_SUPPLY;
            }

            if (need >= 0)
                (sq ? sp : bp) += need;
            else
            {
                (sq ? sn : bn) += need, (sq ? nsn : nbn)++;

                for (int k = 0; k < 3; k++)
                    if (need < worst[k])
                    {
                        for (int m = 2; m > k; m--)
                            worst[m] = worst[m - 1], worstId[m] = worstId[m - 1];

                        worst[k] = need, worstId[k] = (unsigned)u->Id().num_ | (sq ? 0x80000000u : 0);
                        break;
                    }
            }
        }

        printf("SUPNEED h=%d team %d: battalions +%ld %ld (%d in surplus), squadrons +%ld %ld (%d in surplus), "
               "sum %ld | worst:", hour, t, bp, bn, nbn, sp, sn, nsn, bp + bn + sp + sn);

        for (int k = 0; k < 3 && worst[k]; k++)
            printf(" %s %u %d", (worstId[k] & 0x80000000u) ? "sq" : "bn", worstId[k] & 0x7fffffffu, worst[k]);

        printf("\n");

        // The worst squadron's stores against its table: weapon types it holds that the table does not
        // stock (never drawn down by SupplyUnit), and types above their table amount.
        if (worstId[0] & 0x80000000u)
        {
            Unit w = NULL;
            VuListIterator wit(AllUnitList);

            for (Unit u = GetFirstUnit(&wit); u; u = GetNextUnit(&wit))
                if (u->IsSquadron() && (unsigned)u->Id().num_ == (worstId[0] & 0x7fffffffu))
                    w = u;

            UnitClassDataType *uc = w ? w->GetUnitClassData() : NULL;

            if (uc)
            {
                int offTable = 0, offSum = 0, over = 0, overSum = 0, at255 = 0;

                for (int i = 0; i < MAXIMUM_WEAPTYPES; i++)
                {
                    int want = SquadronStoresDataTable[uc->SpecialIndex].Stores[i];
                    int got = ((SquadronClass *)w)->GetUnitStores(i);
                    at255 += got == 255;

                    if (!want && got)
                        offTable++, offSum += got;
                    else if (got > want)
                        over++, overSum += got - want;
                }

                printf("SUPNEED   sq %u (stores table %d): %d weapon types held but not in its table (%d shots), "
                       "%d above table (+%d), %d types at the 255 cap\n",
                       worstId[0] & 0x7fffffffu, (int)uc->SpecialIndex, offTable, offSum, over, overSum, at255);
            }
        }
    }

    // Who gets the supply and do squadrons use it, once a day: supply received by battalions vs squadrons;
    // squadron stores loaded onto sorties and returned unused (in supply points, 20 stores units each);
    // how full squadron stores are against their own tables.
    if (hour % 24 == 0)
    {
        static int prevSplit[NUM_TEAMS][2], prevFlow[NUM_TEAMS][2];

        for (int t : {2, 6})
        {
            int got[2], flow[2];

            for (int k = 0; k < 2; k++)
            {
                got[k] = gSupplySplit[t][k] - prevSplit[t][k], prevSplit[t][k] = gSupplySplit[t][k];
                flow[k] = gStoresFlow[t][k] - prevFlow[t][k], prevFlow[t][k] = gStoresFlow[t][k];
            }

            long want = 0, have = 0;
            int sq = 0, full90 = 0, under50 = 0;
            VuListIterator sit(AllUnitList);
            std::set<unsigned> seenSq;

            for (Unit u = GetFirstUnit(&sit); u; u = GetNextUnit(&sit))
            {
                if (u->GetTeam() != t || !u->IsSquadron() || !seenSq.insert((unsigned)u->Id().num_).second)
                    continue;

                UnitClassDataType *uc = u->GetUnitClassData();

                if (!uc)
                    continue;

                long w = 0, h = 0;

                for (int i = 0; i < MAXIMUM_WEAPTYPES; i++)
                {
                    int tw = SquadronStoresDataTable[uc->SpecialIndex].Stores[i];

                    if (tw)
                        w += tw, h += min((int)((SquadronClass *)u)->GetUnitStores(i), tw);
                }

                if (!w)
                    continue;

                sq++, want += w, have += h;
                full90 += h * 10 >= w * 9;
                under50 += h * 2 < w;
            }

            printf("SUPSPLIT h=%d team %d (24 h): supply received -- battalions %d, squadrons %d (ground share %d%%) | "
                   "squadron stores loaded onto sorties %d pts, returned unused %d pts | %d squadrons, stores %.0f%% "
                   "full, %d at 90%%+, %d under 50%%\n", hour, t, got[0], got[1], gSupplyShareG[t],
                   flow[0] / SQUADRON_PT_SUPPLY, flow[1] / SQUADRON_PT_SUPPLY, sq, want ? 100.0 * have / want : 0.0,
                   full90, under50);
        }
    }

    // Where battalion supply goes (battalio.cpp / unit.cpp gSupplyUse), summed supply-% points per 6 h
    {
        static int prevUse[8][4];

        for (int t : {2, 6})
        {
            int d[4];

            for (int k = 0; k < 4; k++)
                d[k] = gSupplyUse[t][k] - prevUse[t][k], prevUse[t][k] = gSupplyUse[t][k];

            printf("SUPUSE h=%d team %d: battalion supply %% points used -- moving %d, firing at aircraft %d, "
                   "firing at ground %d, waiting to move %d (last 6 h)\n", hour, t, d[0], d[1], d[2], d[3]);
        }
    }

    // Fuel tanks (fueltank=1): points burned, moves refused for want of fuel, mean tank, empty tanks and the share slowed by fuelslow, per 6 h
    {
        extern int g_nFuelTank, g_nFuelSlowAt;
        extern int gFuelDiag[8][2];
        extern float gFuelDef[];
        static int prevFuel[8][2];

        if (g_nFuelTank)
        {
            for (int t = 1; t < 8; t++)
            {
                int d0 = gFuelDiag[t][0] - prevFuel[t][0], d1 = gFuelDiag[t][1] - prevFuel[t][1], n = 0, empty = 0, slow = 0;
                double sum = 0;
                prevFuel[t][0] = gFuelDiag[t][0], prevFuel[t][1] = gFuelDiag[t][1];
                VuListIterator fit(AllUnitList);

                for (Unit u = GetFirstUnit(&fit); u; u = GetNextUnit(&fit))
                {
                    if (!u->IsBattalion() || u->IsDead() || u->IsTrain() || u->GetTeam() != t)
                        continue;

                    const int id = u->GetCampID();

                    if (id < 0 || id >= MAX_CAMP_ENTITIES || (u->GetMovementType() != Wheeled && u->GetMovementType() != Tracked))
                        continue;

                    n++, sum += 100.0 - gFuelDef[id], empty += gFuelDef[id] >= 100.0F, slow += g_nFuelSlowAt > 0 && 100.0F - gFuelDef[id] < (float)g_nFuelSlowAt;
                }

                if (n)
                    printf("FUELTANK h=%d team %d: burned %d points, %d moves refused (last 6 h); %d wheeled/tracked battalions, mean tank %.0f%%, %d empty, %d slowed\n",
                           hour, t, d0, d1, n, sum / n, empty, slow);
            }
        }
    }

    // Ammunition pools (ammopools=1): per team, mean missile and shell pool, empty pools, rounds fired, refusals, refill spent
    {
        extern bool g_bAmmoPools;
        extern float gAmmoDef[][2];
        extern int gAmmoDiag[8][4];
        float AmmoPoolRounds(UnitClass *u, int p);
        static int prevAmmo[8][4];

        if (g_bAmmoPools)
            for (int t = 1; t < 8; t++)
            {
                int n[2] = {0, 0}, empty[2] = {0, 0};
                double sum[2] = {0, 0};
                VuListIterator ait(AllUnitList);

                for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
                {
                    const int id = u->GetCampID();

                    if (!u->IsBattalion() || u->IsDead() || u->GetTeam() != t || id < 0 || id >= MAX_CAMP_ENTITIES)
                        continue;

                    for (int p = 0; p < 2; p++)
                        if (AmmoPoolRounds(u, p) > 0.0F)
                            n[p]++, sum[p] += 100.0 - gAmmoDef[id][p], empty[p] += gAmmoDef[id][p] >= 100.0F;
                }

                extern int gSamIntelSkipped[8];

                if (n[0] + n[1])
                    printf("AMMO h=%d team %d: missile pools %d, mean %.0f%%, %d empty | shell pools %d, mean %.0f%%, %d empty | last 6 h: %d pooled rounds fired, %d shots refused, %d supply points refilled | off the threat map as known empty: %d\n",
                           hour, t, n[0], n[0] ? sum[0] / n[0] : 0.0, empty[0], n[1], n[1] ? sum[1] / n[1] : 0.0, empty[1],
                           gAmmoDiag[t][0] - prevAmmo[t][0], gAmmoDiag[t][1] - prevAmmo[t][1], gAmmoDiag[t][2] - prevAmmo[t][2], gSamIntelSkipped[t]);

                for (int k = 0; k < 4; k++)
                    prevAmmo[t][k] = gAmmoDiag[t][k];
            }

        // ROEBAD (every 6 h): GetRoE calls with an out-of-range stance, and the first cases
        {
            extern int gRoEBad;
            extern int gRoEBadLog[8][5];
            static int prevRoE = 0;

            if (gRoEBad != prevRoE)
            {
                printf("ROEBAD h=%d: %d GetRoE calls with an out-of-range stance (cumulative %d); first:", hour, gRoEBad - prevRoE, gRoEBad);

                for (int k = 0; k < 8 && k < gRoEBad; k++)
                    printf(" [a%d b%d type%d stance%d byte%d]", gRoEBadLog[k][0], gRoEBadLog[k][1], gRoEBadLog[k][2], gRoEBadLog[k][3], gRoEBadLog[k][4]);

                printf("\n");
                prevRoE = gRoEBad;
            }
        }

        // ARTSUP (every 6 h): artillery support calls answered, per team, last 6 h
        {
            extern int gArtSupDiag[8];
            static int prevArt[8];

            for (int t = 1; t < 8; t++)
            {
                extern int gArtDiag[8][5];
                static int prevAD[8][5];
                int a[5];

                for (int k = 0; k < 5; k++)
                    a[k] = gArtDiag[t][k] - prevAD[t][k], prevAD[t][k] = gArtDiag[t][k];

                extern int gArtBlind[8];
                static int prevBlind[8];
                const int blind = gArtBlind[t] - prevBlind[t];
                prevBlind[t] = gArtBlind[t];

                if (gArtSupDiag[t] - prevArt[t] || a[0])
                    printf("ARTSUP h=%d team %d: %d artillery support calls answered, %d support shots on a target the shooter could not see; "
                           "fire-support battalions fired %d times (mean %.1f km): "
                           "vehicle groups with a 75 mm+ gun %d, other weapon %d, nothing in range %d (last 6 h)\n",
                           hour, t, gArtSupDiag[t] - prevArt[t], blind, a[0], a[0] ? (double)a[4] / a[0] : 0.0, a[1], a[2], a[3]);

                prevArt[t] = gArtSupDiag[t];
            }
        }

        // ARTCALL (every 6 h): per team, odds of its battalions when shot at (<10, 10-19, 20-39, 40+, already supported) and
        // what their support calls found (calls, artillery sent, no fire-support battalion near, near but out of reach, CAS asked)
        {
            extern int gArtOddsHist[8][5];
            extern int gArtReqOut[8][5];
            static int prevOH[8][5], prevRO[8][5];

            for (int t = 1; t < 8; t++)
            {
                int oh[5], ro[5], any = 0;

                for (int k = 0; k < 5; k++)
                {
                    oh[k] = gArtOddsHist[t][k] - prevOH[t][k], prevOH[t][k] = gArtOddsHist[t][k];
                    ro[k] = gArtReqOut[t][k] - prevRO[t][k], prevRO[t][k] = gArtReqOut[t][k];
                    any += oh[k] + ro[k];
                }

                extern int gArtFollowDiag[8][4];
                static int prevAF[8][4];
                int af[4];

                for (int k = 0; k < 4; k++)
                    af[k] = gArtFollowDiag[t][k] - prevAF[t][k], prevAF[t][k] = gArtFollowDiag[t][k];

                if (af[0] + af[1] + af[2])
                    printf("ARTFOLLOW h=%d team %d: guns moved to support a friendly battalion %d times, nothing to follow %d | "
                           "could not advance %d times (stock: back to the GTM post; with the hold: stay), destination moved %d km in all (last 6 h)\n",
                           hour, t, af[0], af[1], af[2], af[3]);

                if (any)
                    printf("ARTCALL h=%d team %d: shot at with odds <10 %d, 10-19 %d, 20-39 %d, 40+ %d, already supported %d | "
                           "calls %d: artillery sent %d, none near %d, near but out of reach %d, CAS asked %d (last 6 h)\n",
                           hour, t, oh[0], oh[1], oh[2], oh[3], oh[4], ro[0], ro[1], ro[2], ro[3], ro[4]);

                extern int gArtReach[8][10];
                static int prevAR[8][10];
                int ar[10];

                for (int k = 0; k < 10; k++)
                    ar[k] = gArtReach[t][k] - prevAR[t][k], prevAR[t][k] = gArtReach[t][k];

                if (ar[0])
                    printf("ARTREACH h=%d team %d: %d calls with no gun in reach | nearest gun <10 km %d, 10-20 %d, 20-40 %d, >40 %d, mean %.1f km, "
                           "its range vs the target %.1f km | within that range but hit chance 0: %d | nearest gun busy %d | target moving %d (last 6 h)\n",
                           hour, t, ar[0], ar[1], ar[2], ar[3], ar[4], (double)ar[6] / ar[0], (double)ar[7] / ar[0], ar[5], ar[8], ar[9]);
            }
        }

        // ARTPOS (every 24 h): per team, live fire-support battalions: engaged, moving, orders, and distance to the nearest
        // enemy ground battalion (within their own reach vs tracked targets, within 2x, beyond), mean km, mean supply
        if (hour % 6 == 0)
        {
            std::vector<Unit> enemyGround;
            VuListIterator eit(AllUnitList);

            for (Unit u = GetFirstUnit(&eit); u; u = GetNextUnit(&eit))
                if (u->IsBattalion() && !u->IsDead() && u->GetDomain() == DOMAIN_LAND)
                    enemyGround.push_back(u);

            for (int t = 1; t < 8; t++)
            {
                int n = 0, eng = 0, mov = 0, inReach = 0, in2x = 0, beyond = 0, ord[4] = {0, 0, 0, 0}, nreach = 0;
                double sumd = 0, sumsup = 0, sumreach = 0;
                VuListIterator ait(AllUnitList);

                for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
                {
                    if (!u->IsBattalion() || u->IsDead() || u->GetTeam() != t || u->GetUnitNormalRole() != GRO_FIRESUPPORT)
                        continue;

                    GridIndex x, y, ex, ey;
                    u->GetLocation(&x, &y);
                    float best = 1e9F;

                    for (Unit e : enemyGround)
                        if (GetRoE(t, e->GetTeam(), ROE_GROUND_FIRE) == ROE_ALLOWED)
                        {
                            e->GetLocation(&ex, &ey);
                            const float d = Distance(x, y, ex, ey);

                            if (d < best)
                                best = d;
                        }

                    const int reach = u->GetAproxWeaponRange(Tracked);
                    const int o = u->GetUnitOrders();
                    n++, eng += u->Engaged() != 0, mov += u->Moving() != 0;
                    ord[o == GORD_RESERVE ? 0 : (o == GORD_CAPTURE || o == GORD_SECURE) ? 1 : o == GORD_DEFEND ? 2 : 3]++;
                    sumsup += u->GetUnitSupply();

                    if (reach > 0)
                        nreach++, sumreach += reach;

                    if (best < 1e8F)
                    {
                        sumd += best;
                        (best <= reach ? inReach : best <= 2 * reach ? in2x : beyond)++;
                    }
                }

                // where the guns stand vs the front, how far from their own objective, and the team's artillery sites
                {
                    int sites = 0, sitesNear = 0, atFront = 0;
                    double sumFront = 0, sumObj = 0;
                    VuListIterator bit(AllUnitList);

                    for (Unit u = GetFirstUnit(&bit); u; u = GetNextUnit(&bit))
                    {
                        if (!u->IsBattalion() || u->IsDead() || u->GetTeam() != t || u->GetUnitNormalRole() != GRO_FIRESUPPORT)
                            continue;

                        GridIndex x, y, ox, oy;
                        u->GetLocation(&x, &y);
                        const float f = DistanceToFront(x, y);
                        sumFront += f, atFront += f <= u->GetAproxWeaponRange(Tracked);

                        // ARTGUN (artgun=1): one line per gun, every 6 h -- where it is, where it is told to go, whom it follows
                        extern int g_nArtGunTrace;

                        if (g_nArtGunTrace)
                        {
                            GridIndex dx, dy;
                            u->GetUnitDestination(&dx, &dy);
                            const bool hasDest = dx >= 0 && dy >= 0;
                            extern Unit ArtFollowUnit(Battalion e);
                            Unit fo = ArtFollowUnit((Battalion)u);
                            GridIndex fx = 0, fy = 0;

                            if (fo)
                                fo->GetLocation(&fx, &fy);

                            printf("ARTGUN h=%d team %d id %lu: front %.0f km, orders %d tactic %d moving %d engaged %d supply %d | dest %s front %.0f km, %.0f km away, temp %d | wp %d | "
                                   "follows %lu: front %.0f km, %.0f km away, owner %d | at %d,%d\n",
                                   hour, t, (unsigned long)u->Id().num_, f, u->GetUnitOrders(), u->GetUnitTactic(), u->Moving() != 0, u->Engaged() != 0, u->GetUnitSupply(),
                                   hasDest ? "yes" : "no", hasDest ? DistanceToFront(dx, dy) : -1.0F, hasDest ? Distance(x, y, dx, dy) : -1.0F,
                                   u->TempDest() != 0, u->GetCurrentUnitWP() != NULL,
                                   fo ? (unsigned long)fo->Id().num_ : 0UL, fo ? DistanceToFront(fx, fy) : -1.0F, fo ? Distance(x, y, fx, fy) : -1.0F, fo ? fo->GetTeam() : -1, (int)x, (int)y);
                        }

                        Objective o = u->GetUnitObjective();

                        if (o)
                            o->GetLocation(&ox, &oy), sumObj += Distance(x, y, ox, oy);
                    }

                    VuListIterator oit(AllObjList);

                    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
                        if (o->ArtillerySite() && o->GetTeam() == t)
                        {
                            GridIndex ox, oy;
                            o->GetLocation(&ox, &oy);
                            sites++, sitesNear += DistanceToFront(ox, oy) <= 17.0F;
                        }

                    if (n)
                        printf("ARTFRONT h=%d team %d: guns mean %.1f km from the front, %d within their reach of it, mean %.1f km from their objective | "
                               "artillery sites owned %d, within 17 km of the front %d\n",
                               hour, t, sumFront / n, atFront, sumObj / n, sites, sitesNear);
                }

                if (n)
                    printf("ARTPOS h=%d team %d: %d fire-support battalions, %d engaged, %d moving | orders reserve %d, capture/secure %d, defend %d, other %d | "
                           "nearest enemy: within reach %d, within 2x %d, beyond %d, mean %.1f km (mean reach %.1f km) | mean supply %.0f\n",
                           hour, t, n, eng, mov, ord[0], ord[1], ord[2], ord[3], inReach, in2x, beyond, sumd / n, nreach ? sumreach / nreach : 0.0, sumsup / n);
            }
        }

        // SUPACCT (every 24 h): per team, fire-support vs other land battalions alive now, per battalion over the last 24 h:
        // supply % points used moving, waiting, firing; received; diverted into ammo pools; grid steps moved; mean supply now
        if (hour % 24 == 0)
        {
            extern float gSupAcct[][7];
            static float prevAcct[MAX_CAMP_ENTITIES][7];

            for (int t = 1; t < 8; t++)
            {
                double s[2][7] = {{0}}, sup[2] = {0, 0};
                int n[2] = {0, 0};
                VuListIterator ait(AllUnitList);

                for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
                {
                    const int id = u->GetCampID();

                    if (!u->IsBattalion() || u->IsDead() || u->GetTeam() != t || u->GetDomain() != DOMAIN_LAND || id < 0 || id >= MAX_CAMP_ENTITIES)
                        continue;

                    const int c = u->GetUnitNormalRole() == GRO_FIRESUPPORT ? 0 : 1;
                    n[c]++, sup[c] += u->GetUnitSupply();

                    for (int k = 0; k < 7; k++)
                        s[c][k] += gSupAcct[id][k] - prevAcct[id][k];
                }

                for (int c = 0; c < 2; c++)
                    if (n[c])
                        printf("SUPACCT h=%d team %d %s: %d battalions, per battalion last 24 h -- moving %.1f, waiting %.1f, firing %.1f, "
                               "received %.1f, into ammo pools %.1f | %.0f km moved, %.0f steps refused | supply now %.0f\n",
                               hour, t, c ? "other" : "artillery", n[c], s[c][0] / n[c], s[c][1] / n[c], s[c][2] / n[c], s[c][3] / n[c],
                               s[c][4] / n[c], s[c][5] / n[c], s[c][6] / n[c], sup[c] / n[c]);
            }

            memcpy(prevAcct, gSupAcct, sizeof(prevAcct));
        }

        // AMMOTYPE (every 24 h): per team and unit class (Name in the .UCD, e.g. Armor, Artillery, Air Defense) and pool:
        // battalions, their total load now, rounds fired since the start, mean pool left, empty pools
        extern float gAmmoFired[][2];
        if (g_bAmmoPools && hour % 24 == 0)
            for (int t = 1; t < 8; t++)
            {
                struct Row { char name[24]; int p, n, empty; double load, fired, left; } rows[64];
                int nr = 0;
                VuListIterator ait(AllUnitList);

                for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
                {
                    const int id = u->GetCampID();

                    if (!u->IsBattalion() || u->IsDead() || u->GetTeam() != t || id < 0 || id >= MAX_CAMP_ENTITIES || !u->GetUnitClassData())
                        continue;

                    for (int p = 0; p < 2; p++)
                    {
                        const float load = AmmoPoolRounds(u, p);

                        if (load <= 0.0F)
                            continue;

                        char nm[24];
                        snprintf(nm, sizeof(nm), "%s", u->GetUnitClassData()->Name);
                        int k = 0;

                        while (k < nr && (rows[k].p != p || strcmp(rows[k].name, nm)))
                            k++;

                        if (k == nr)
                        {
                            if (nr == 64)
                                continue;

                            memset(&rows[nr], 0, sizeof(Row));
                            strcpy(rows[nr].name, nm);
                            rows[nr].p = p;
                            nr++;
                        }

                        rows[k].n++, rows[k].load += load, rows[k].fired += gAmmoFired[id][p], rows[k].left += 100.0 - gAmmoDef[id][p];
                        rows[k].empty += gAmmoDef[id][p] >= 100.0F;
                    }
                }

                for (int k = 0; k < nr; k++)
                    printf("AMMOTYPE h=%d team %d %-8s %-20s battalions %3d, load %8.0f, fired %8.0f (%.1f loads), mean left %3.0f%%, empty %d\n",
                           hour, t, rows[k].p ? "shells" : "missiles", rows[k].name, rows[k].n, rows[k].load, rows[k].fired,
                           rows[k].load > 0 ? rows[k].fired / rows[k].load : 0.0, rows[k].left / rows[k].n, rows[k].empty);
            }
    }

    // Aircraft fuel (always): what squadrons take at launch, get back, get from the pool, and what is left in the stock, per 6 h
    {
        extern int gAirFuel[8][6];
        static int prevAir[8][6];

        for (int t = 1; t < 8; t++) // every team that owns squadrons (China, Russia and the rest too, not just Blue and the North)
        {
            int d[6], n = 0, low = 0, planes = 0;
            double sum = 0, sorties = 0;
            std::vector<float> spread;
            int needPts = 0;
            VuListIterator ait(AllUnitList);

            for (int k = 0; k < 6; k++)
                d[k] = gAirFuel[t][k] - prevAir[t][k], prevAir[t][k] = gAirFuel[t][k];

            for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
            {
                if (!u->IsSquadron() || u->IsDead() || u->GetTeam() != t || !u->GetUnitClassData())
                    continue;

                // one four-ship sortie: what UpdateSquadronStores takes (class fuel x 4 / 100)
                const double perSortie = u->GetUnitClassData()->Fuel * 4.0 / 100.0;
                n++, planes += u->GetTotalVehicles();
                sum += u->GetSquadronFuel();
                sorties += perSortie > 0 ? u->GetSquadronFuel() / perSortie : 0;
                low += perSortie > 0 && u->GetSquadronFuel() < perSortie * 4;

                if (perSortie > 0)
                    spread.push_back((float)(u->GetSquadronFuel() / perSortie)), needPts += ((SquadronClass *)u)->GetUnitFuelNeed(0);
            }

            if (!n)
                continue;

            std::sort(spread.begin(), spread.end());
            auto pct = [&](double q) { return spread.empty() ? 0.0F : spread[(size_t)(q * (spread.size() - 1))]; };
            printf("AIRSPREAD h=%d team %d: sorties per squadron min %.0f p10 %.0f median %.0f p90 %.0f max %.0f; %d under 2 sorties; fuel wanted by the squadrons %d points\n",
                   hour, t, pct(0), pct(0.1), pct(0.5), pct(0.9), pct(1), (int)(std::lower_bound(spread.begin(), spread.end(), 2.0F) - spread.begin()), needPts);

            printf("AIRFUEL h=%d team %d: taken %d returned %d refilled %d, %d launches with too little stock (last 6 h); "
                   "%d squadrons, %d aircraft, mean stock %.0f = %.0f four-ship sorties each, %d with under 4 sorties; flights %d, refused for fuel %d, fuel pool %d, passed over by tasking (cumulative) %d\n",
                   hour, t, d[0], d[1], d[2], d[3], n, planes, n ? sum / n : 0.0, n ? sorties / n : 0.0, low, d[5], d[4],
                   TeamInfo[t] ? (int)TeamInfo[t]->GetFuelAvail() : -1, gAirAwareSkip[t % 8]);

            // why the sorties were refused (flight.cpp): reasons, top-ups, and how few squadrons took the refusals
            {
                extern int gAirRefuse[8][8];
                extern std::map<int, int> gRefuseSq[8];
                static int prevRef[8][8];
                int r[8], mx = 0;

                for (int k = 0; k < 8; k++)
                    r[k] = gAirRefuse[t][k] - prevRef[t][k], prevRef[t][k] = gAirRefuse[t][k];

                for (auto &kv : gRefuseSq[t])
                    mx = max(mx, kv.second);

                printf("AIRREFUSE h=%d team %d: pool empty %d, pool short %d, cap below need %d, no top-up %d; %d top-ups (%d took the whole pool), mean pool at the ask %.0f, mean taken %.0f; "
                       "%d squadrons refused, the most %d times\n",
                       hour, t, r[0], r[1], r[2], r[3], r[4], r[5], r[4] ? (double)r[6] / r[4] : 0.0, r[4] ? (double)r[7] / r[4] : 0.0, (int)gRefuseSq[t].size(), mx);
                gRefuseSq[t].clear();
            }
        }
    }

    // Task force supply and orders (a ship's supply is a uchar; the tooltip once read 250%)
    {
        for (int t : {1, 2, 6})
        {
            int n = 0, s0 = 0, low = 0, mid = 0, full = 0, over = 0, maxs = 0, ord[16] = {0};
            VuListIterator uit(AllUnitList);

            for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            {
                if (!u->IsTaskForce() || u->GetTeam() != t)
                    continue;

                int s = u->GetUnitSupply();
                n++, s0 += s == 0, low += s > 0 && s < 30, mid += s >= 30 && s < 100, full += s == 100,
                    over += s > 100, maxs = s > maxs ? s : maxs;
                ord[u->GetUnitOrders() & 15]++;

                if (s > 100 && hour <= 6)
                {
                    char nm[48] = "";
                    u->GetName(nm, 40, FALSE);
                    printf("NAVSUPOVER team %d %s type %d supply %d orders %d\n", t, nm, (int)u->GetType(), s,
                           (int)u->GetUnitOrders());
                }
            }

            if (n)
                printf("NAVSUP h=%d team %d: %d task forces -- supply 0:%d <30:%d 30-99:%d 100:%d >100:%d (max %d) | "
                       "orders by id: %d %d %d %d %d %d %d %d\n", hour, t, n, s0, low, mid, full, over, maxs, ord[0],
                       ord[1], ord[2], ord[3], ord[4], ord[5], ord[6], ord[7]);
        }
    }

    // Scrambles (atm.cpp gScramble): intercept requests, flights diverted to them, how many of those were ALERT
    // flights waiting on the ground, and requests that found no flight -- per team, last 6 h
    {
        extern int gScramble[8][4];
        static int prevScr[8][4];

        for (int t : {1, 2, 6})
        {
            int d[4];

            for (int k = 0; k < 4; k++)
                d[k] = gScramble[t][k] - prevScr[t][k], prevScr[t][k] = gScramble[t][k];

            printf("SCRAMBLE h=%d team %d: intercept requests %d, diverted %d (from ALERT %d), no flight %d (last 6 h)\n",
                   hour, t, d[0], d[1], d[2], d[3]);
        }

        // far capture orders re-pointed at a nearer target (gtm.cpp gGtmNearest), cumulative
        extern int gGtmNearest[8][2];

        for (int t : {2, 6})
            printf("GTMNEAR h=%d team %d: far capture orders re-pointed %d, none in reach %d (cumulative)\n", hour, t,
                   gGtmNearest[t][0], gGtmNearest[t][1]);

        // ship routing (navunit.cpp gNavalDiag), cumulative
        extern int gNavalDiag[8][8];

        for (int t : {1, 2, 6})
            printf("NAVAL h=%d team %d: routes planned %d, no route %d, fallback straight patrols %d (from a "
                   "sea-mask land cell %d), grid-only routes %d | moves onto 3D land %d (turn-limited %d) "
                   "(cumulative)\n", hour, t, gNavalDiag[t][0], gNavalDiag[t][1], gNavalDiag[t][2],
                   gNavalDiag[t][3], gNavalDiag[t][6], gNavalDiag[t][4], gNavalDiag[t][5]);

        {
            extern int gNavalFixDiag[8][8];
            extern int gNavalConvoyDiag[8][4];
            for (int t : {1, 2, 6})
            {
                int *nf = gNavalFixDiag[t];
                if (nf[0] or nf[1] or nf[2] or nf[3] or nf[4] or nf[5] or nf[6] or nf[7])
                    printf("NAVALFIX h=%d team %d: cv_zapped %d, cv_sqd_sync %d, ntm_atk %d, ntm_bomb %d, "
                           "cv_evade %d, obj_bomb_tgt %d, sea_sup_interdict %d, dock_resup %d (cumulative)\n",
                           hour, t, nf[0], nf[1], nf[2], nf[3], nf[4], nf[5], nf[6], nf[7]);
                int *nc = gNavalConvoyDiag[t];
                if (nc[0] or nc[1] or nc[2] or nc[3])
                    printf("NAVALCONVOY h=%d team %d: spawned %d, fuel_deliveries %d, supply_deliveries %d, "
                           "total_delivered %d (cumulative)\n",
                           hour, t, nc[0], nc[1], nc[2], nc[3]);
            }
        }

        // supply research (sx* knobs, supply.cpp): source searches, none in reach, refused (owner / too recently taken), mean links to the source
        {
            extern int gSxDiag[NUM_TEAMS][4];
            extern int gSxFrontCut[NUM_TEAMS];

            for (int t : {2, 6})
            {
                int *d = gSxDiag[t];
                int found = d[0] - d[1] - d[2];
                printf("SXDIAG h=%d team %d searches %d, no source in reach %d, refused %d, mean links %.1f, engaged deliveries cut %d (cumulative)\n",
                       hour, t, d[0], d[1], d[2], found > 0 ? (float)d[3] / found : 0.0f, gSxFrontCut[t]);
            }

            extern int gSxMapDiag[NUM_TEAMS][6], gSxPocketDiag[NUM_TEAMS][3];

            for (int t : {2, 6})
                printf("SXMAP h=%d team %d deposited %d, to pool %d, shipments %d, shipped %d, arrived %d, short stores no donor %d | "
                       "pockets: cut-off passes %d, morale hits %d, surrenders %d (cumulative)\n", hour, t, gSxMapDiag[t][0], gSxMapDiag[t][1],
                       gSxMapDiag[t][2], gSxMapDiag[t][3], gSxMapDiag[t][4], gSxMapDiag[t][5], gSxPocketDiag[t][0], gSxPocketDiag[t][1],
                       gSxPocketDiag[t][2]);

            extern int gSxPostureFrontPct[NUM_TEAMS], gSxPostureStalls[NUM_TEAMS];
            extern bool gSxPostureStalled[NUM_TEAMS];
            printf("SXPOSTURE h=%d starved front: Blue %d%%%s (stalls %d), China %d%%%s (%d), North %d%%%s (%d)\n", hour,
                   gSxPostureFrontPct[2], gSxPostureStalled[2] ? " STALLED" : "", gSxPostureStalls[2],
                   gSxPostureFrontPct[5], gSxPostureStalled[5] ? " STALLED" : "", gSxPostureStalls[5],
                   gSxPostureFrontPct[6], gSxPostureStalled[6] ? " STALLED" : "", gSxPostureStalls[6]);

            extern int gSxConvDiag[NUM_TEAMS][8], gSxConvRerouted[NUM_TEAMS], gSxConvDiverted[NUM_TEAMS], gSxConvRallied[NUM_TEAMS];

            for (int t : {2, 6})
                printf("SXCONV h=%d team %d columns spawned %d, arrived %d, destroyed %d, stalled %d | cargo sent %d, delivered %d, lost %d | "
                       "over the cap %d | put back on route %d, diverted %d, rallied %d (cumulative)\n", hour, t, gSxConvDiag[t][0],
                       gSxConvDiag[t][1], gSxConvDiag[t][2], gSxConvDiag[t][3], gSxConvDiag[t][4], gSxConvDiag[t][5], gSxConvDiag[t][6],
                       gSxConvDiag[t][7], gSxConvRerouted[t], gSxConvDiverted[t], gSxConvRallied[t]);

            extern int gPortDiag[NUM_TEAMS][3];

            for (int t : {2, 6})
                printf("PORTCARGO h=%d team %d port production passes: full %d, scaled by cargo ships lost %d, idle (no docking) %d "
                       "(cumulative)\n", hour, t, gPortDiag[t][0], gPortDiag[t][1], gPortDiag[t][2]);

            extern int gSxConvoyLost[NUM_TEAMS];
            printf("SXCONVOY h=%d supply lost to convoy interdiction: Blue %d, North %d (cumulative)\n", hour, gSxConvoyLost[2], gSxConvoyLost[6]);

            // REINF: each side's reinforcement clock (ReinforceHold stops it) and how many units still wait
            {
                int waiting[NUM_TEAMS] = {0};
                VuListIterator iit(InactiveList);

                for (Unit u = GetFirstUnit(&iit); u; u = GetNextUnit(&iit))
                    if (u->Inactive() && u->GetTeam() >= 0 && u->GetTeam() < NUM_TEAMS)
                        waiting[u->GetTeam()]++;

                extern char g_strReinforceHold[];
                printf("REINF h=%d clock: Blue %d, China %d, North %d | waiting: Blue %d, China %d, North %d | hold \"%s\", "
                       "events %d, event 12 fired %d\n", hour,
                       TeamInfo[2] ? TeamInfo[2]->GetReinforcement() : -1, TeamInfo[5] ? TeamInfo[5]->GetReinforcement() : -1,
                       TeamInfo[6] ? TeamInfo[6]->GetReinforcement() : -1, waiting[2], waiting[5], waiting[6], g_strReinforceHold,
                       (int)CE_Events, (CampEvents && CE_Events > 12 && CampEvents[12]) ? CampEvents[12]->HasFired() : -1);
            }
        }

        // ALERT flights rejected for too few aircraft: how many they had vs how many the request wanted
        extern int gAlertVeh[8][2][8];

        for (int t : {2, 6})
        {
            int *a = gAlertVeh[t][0], *b = gAlertVeh[t][1];
            printf("SCRAMBLE h=%d team %d too-few: alert flight planes 0:%d 1:%d 2:%d 3:%d 4:%d 5:%d 6:%d 7+:%d | "
                   "request wants 0:%d 1:%d 2:%d 3:%d 4:%d 5:%d 6:%d 7+:%d (cumulative)\n", hour, t, a[0], a[1], a[2],
                   a[3], a[4], a[5], a[6], a[7], b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
        }

        // intercepts by distance from the detected package to the team's nearest ALERT flight (atm.cpp)
        extern int gScrambleKm[8][6][5];
        static const char *kmb[] = {"<50km", "50-100km", "100-150km", "150-250km", "250km+", "no-alert"};

        for (int t : {1, 2, 6})
            for (int b = 0; b < 6; b++)
            {
                int *k = gScrambleKm[t][b];
                printf("SCRAMBLEKM h=%d team %d %-9s spotted %d, divert attempts %d, alert scrambled %d, other "
                       "diverted %d, none %d (cumulative)\n", hour, t, kmb[b], k[0], k[1], k[2], k[3], k[4]);
            }

        // why packages fail (package.cpp gPkgWhy), cumulative
        extern int gPkgWhy[8][4][5];
        static const char *cls[] = {"strike", "cas/bai", "counter-air", "anti-ship"};

        for (int t : {2, 6})
            for (int c = 0; c < 4; c++)
            {
                int *w = gPkgWhy[t][c];
                printf("ATMWHY h=%d team %d %-11s too dangerous %d, no flight %d, could not reach %d, cancelled %d, "
                       "built %d (cumulative)\n", hour, t, cls[c], w[0], w[1], w[2], w[3], w[4]);
            }

        // SQSTATE: every Blue squadron the ATM would not search, and why (atm.cpp rebuilds squadronList from AllAirList,
        // skipping scripted ones) -- reinforcements that never fly
        {
            VuListIterator uit(AllUnitList);

            for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            {
                if (u->GetTeam() != 2 || !u->IsSquadron())
                    continue;

                bool inAir = false;
                VuListIterator ait(AllAirList);

                for (Unit a = GetFirstUnit(&ait); a && !inAir; a = GetNextUnit(&ait))
                    inAir = a == u;

                Objective ab = (Objective)vuDatabase->Find(u->GetUnitAirbaseID());

                if (!inAir || u->Scripted() || !ab || u->Inactive())
                    printf("SQSTATE h=%d team 2 %-10s id %d: in AllAirList %d, scripted %d, inactive %d, dead %d, airbase %s, aircraft %d\n",
                           hour, GetVehicleName(u->GetVehicleID(0)), u->GetCampID(), inAir ? 1 : 0, u->Scripted() ? 1 : 0,
                           u->Inactive() ? 1 : 0, u->IsDead() ? 1 : 0, ab ? "ok" : "NONE", u->GetTotalVehicles());
            }
        }

        // AIRUSE: Blue's aircraft by type -- in its squadrons, and out on flights by mission class (what holds them)
        {
            struct AirUse
            {
                char name[24];
                int sq, total, ca, st, cas, oth;
            };
            std::vector<AirUse> au;
            auto slot = [&au](const char *n) -> AirUse & {
                for (AirUse &a : au)
                    if (!strcmp(a.name, n))
                        return a;
                AirUse a = {};
                strncpy(a.name, n, sizeof(a.name) - 1);
                au.push_back(a);
                return au.back();
            };
            VuListIterator uit(AllUnitList);

            for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            {
                if (u->GetTeam() != 2 || u->IsDead())
                    continue;

                if (u->IsSquadron() && u->GetUnitClassData())
                {
                    AirUse &a = slot(GetVehicleName(u->GetVehicleID(0))); // by aircraft type (F-16CG, B-52H ...)
                    a.sq++;
                    a.total += u->GetTotalVehicles();

                    // HEAVYSQ: the strike fighters and bombers -- did they arrive, and do they have a base?
                    if (!strcmp(u->GetUnitClassData()->Name, "Bomb") || !strcmp(u->GetUnitClassData()->Name, "Strike Fighter"))
                    {
                        GridIndex sx, sy;
                        u->GetLocation(&sx, &sy);
                        printf("HEAVYSQ h=%d %-8s camp %d at (%d,%d) inactive %d scripted %d level %d (team at %d) airbase %s, "
                               "aircraft %d\n", hour, GetVehicleName(u->GetVehicleID(0)), u->GetCampID(), sx, sy, u->Inactive() ? 1 : 0,
                               u->Scripted() ? 1 : 0, u->GetUnitReinforcementLevel(), TeamInfo[2]->GetReinforcement(),
                               vuDatabase->Find(((Squadron)u)->GetUnitAirbaseID()) ? "ok" : "NONE", u->GetTotalVehicles());
                    }
                }
                else if (u->IsFlight())
                {
                    Unit sq = (Unit)vuDatabase->Find(u->GetUnitSquadronID());

                    if (!sq || !sq->GetUnitClassData())
                        continue;

                    AirUse &a = slot(GetVehicleName(sq->GetVehicleID(0)));
                    const int m = u->GetUnitMission(), n = u->GetTotalVehicles();

                    if (m >= AMIS_BARCAP && m <= AMIS_ESCORT)
                        a.ca += n;
                    else if (m >= AMIS_SEADSTRIKE && m <= AMIS_STRATBOMB)
                        a.st += n;
                    else if (m >= AMIS_FAC && m <= AMIS_BAI)
                        a.cas += n;
                    else
                        a.oth += n;
                }
            }

            std::sort(au.begin(), au.end(), [](const AirUse &x, const AirUse &y) { return x.total > y.total; });

            for (const AirUse &a : au)
                printf("AIRUSE h=%d team 2 %-20s squadrons %2d aircraft %3d | flying: counter-air %3d, strike %3d, CAS/BAI %3d, "
                       "other %3d\n", hour, a.name, a.sq, a.total, a.ca, a.st, a.cas, a.oth);
        }

        // BOMBERWHY: why "Bomb" / "Strike Fighter" squadrons are passed over (atm.cpp FindBestAir gHeavyWhy)
        {
            extern int gHeavyWhy[2][12];
            static const char *hk[2] = {"bomber", "strike-fighter"};

            for (int k = 0; k < 2; k++)
            {
                int *w = gHeavyWhy[k];
                printf("BOMBERWHY h=%d %-14s relocating %d, score too low %d, capabilities %d, stealth by day %d, NPC-only %d, "
                       "range %d, speed %d, schedule %d, no aircraft free %d, airbase %d | passed all %d, best so far %d\n",
                       hour, hk[k], w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
            }
        }

        // strike-class packages by target type (package.cpp gPkgWhyType): what Blue's strikes go after, and why not
        extern int gPkgWhyType[8][32][5];
        static const char *otn[32] = {"?", "airbase", "airstrip", "armybase", "beach", "border", "bridge", "chemical", "city",
                                      "C2", "depot", "factory", "ford", "fort", "hilltop", "intersect", "navbeacon", "nuclear",
                                      "pass", "port", "power", "radar", "radiotower", "railterm", "railroad", "refinery",
                                      "road", "sea", "town", "village", "HARTS", "SAM"};

        for (int t : {2, 6})
            for (int ty = 0; ty < 32; ty++)
            {
                int *w = gPkgWhyType[t][ty];

                if (w[0] + w[1] + w[2] + w[3] + w[4])
                    printf("STRIKETYPE h=%d team %d %-10s too dangerous %d, no flight %d, could not reach %d, cancelled %d, "
                           "built %d (cumulative)\n", hour, t, otn[ty], w[0], w[1], w[2], w[3], w[4]);
            }

        // requests no squadron could fill, by the furthest check a squadron of the right role passed (atm.cpp)
        extern int gNoFlightWhy[8][4][11];

        for (int t : {2, 6})
            for (int c = 0; c < 2; c++)
            {
                int *w = gNoFlightWhy[t][c];
                printf("NOFLIGHT h=%d team %d %-7s no squadron with the role %d, relocating %d, capabilities %d, "
                       "range %d, speed %d, schedule %d, no aircraft free %d, airbase full %d, passed all %d "
                       "(cumulative)\n", hour, t, cls[c], w[0], w[1], w[2], w[5], w[6], w[7], w[8], w[9], w[10]);
            }

        // initiative inputs (team.cpp gInitDiag), last calculation
        extern int gInitDiag[8][12];

        for (int t = 0; t < 8; t++)
        {
            int *g = gInitDiag[t];

            if (g[0] || g[1])
                printf("INIT h=%d team %d vs %d: ground %d vs %d, aircraft %d vs %d, ground losses %d vs %d | terms "
                       "ground %d air %d losses %d -> long run %d, initiative %d\n", hour, t, g[11], g[0], g[1], g[2],
                       g[3], g[4], g[5], g[6], g[7], g[8], g[9], g[10]);
        }

        // why ALERT flights were passed over (atm.cpp gAlertWhy), cumulative
        extern int gAlertWhy[8][9];

        for (int t : {2, 6})
        {
            int *w = gAlertWhy[t];
            printf("SCRAMBLE h=%d team %d ALERT flights passed over: priority %d, aborted/diverted %d, caps %d, "
                   "aircraft/priority %d (too few aircraft %d), >250 km %d, busy %d, outscored %d | chosen %d "
                   "(cumulative)\n",
                   hour, t, w[1], w[2], w[3], w[4], w[0], w[5], w[6], w[7], w[8]);
        }
    }

    // Who is short of supply, once a day: ROK battalions under 50%, by distance to the front, whether in
    // combat, moving or airmobile, and how long since SupplyUnits last served them against their own
    // resupply interval (a unit is only resupplied once that interval has passed).
    if (hour % 24 == 0)
    {
        int n = 0, low = 0, near10 = 0, near30 = 0, beyond30 = 0, engaged = 0, moving = 0, airmob = 0, overdue = 0;
        long sinceSum = 0, intervalSum = 0;
        VuListIterator lit(AllUnitList);
        std::set<unsigned> seenLow;

        for (Unit u = GetFirstUnit(&lit); u; u = GetNextUnit(&lit))
        {
            if (u->GetTeam() != 2 || !u->IsBattalion() || !seenLow.insert((unsigned)u->Id().num_).second)
                continue;

            n++;

            if (u->GetUnitSupply() >= 50)
                continue;

            low++;
            GridIndex x, y;
            u->GetLocation(&x, &y);
            float df = DistanceToFront(x, y);
            (df <= 10 ? near10 : df <= 30 ? near30 : beyond30)++;
            engaged += u->Engaged() ? 1 : 0;
            moving += u->Moving() ? 1 : 0;
            airmob += u->GetSType() == STYPE_UNIT_AIRMOBILE || u->GetSType() == STYPE_UNIT_INFANTRY;
            long since = (long)((TheCampaign.CurrentTime - u->GetLastResupplyTime()) / CampaignMinutes);
            long interval = (long)(u->GetUnitSupplyTime() / CampaignMinutes);
            sinceSum += since, intervalSum += interval;
            overdue += since > 2 * interval;
        }

        printf("LOWSUP h=%d ROK: %d of %d battalions under 50%% | front distance <=10 km %d, 10-30 km %d, >30 km %d | "
               "engaged %d, moving %d, infantry/airmobile %d | last resupplied %ld min ago on average, interval %ld min, "
               "more than 2 intervals overdue %d\n",
               hour, low, n, near10, near30, beyond30, engaged, moving, airmob, low ? sinceSum / low : 0,
               low ? intervalSum / low : 0, overdue);
    }

    // AllUnitList should hold each unit once. Every system that walks it (supply needs, statistics, the
    // GTM) double-counts duplicates. Once a day: entries vs unique units per team, and what the duplicated
    // ones are (infantry / carried as cargo / flagged inactive / how many copies).
    if (hour % 24 == 0)
    {
        std::map<unsigned, int> copies;
        std::map<unsigned, Unit> byId;
        VuListIterator dit(AllUnitList);

        for (Unit u = GetFirstUnit(&dit); u; u = GetNextUnit(&dit))
            copies[(unsigned)u->Id().num_]++, byId[(unsigned)u->Id().num_] = u;

        for (int t : {2, 6})
        {
            int entries = 0, unique = 0, dupUnits = 0, inf = 0, cargo = 0, inactive = 0, maxc = 0;
            char ex[256];
            int en = 0;
            ex[0] = 0;

            for (std::map<unsigned, int>::iterator it = copies.begin(); it != copies.end(); ++it)
            {
                Unit u = byId[it->first];

                if (u->GetTeam() != t)
                    continue;

                entries += it->second, unique++;

                if (it->second > 1)
                {
                    dupUnits++;
                    inf += u->GetSType() == STYPE_UNIT_INFANTRY;
                    cargo += u->Cargo() ? 1 : 0;
                    inactive += u->Inactive() ? 1 : 0;
                    maxc = it->second > maxc ? it->second : maxc;

                    if (en < 200)
                        en += sprintf(ex + en, " %u%s x%d", it->first, u->IsBattalion() ? "bn" : u->IsBrigade() ? "bde" : "",
                                      it->second);
                }
            }

            printf("UNITLIST h=%d team %d: %d entries, %d unique units, %d duplicated (infantry %d, cargo %d, "
                   "inactive %d, most copies %d) |%s\n", hour, t, entries, unique, dupUnits, inf, cargo, inactive, maxc, ex);
        }
    }

    // Every DPRK-held objective within 40 km of Pyongyang, once a day: can ROK be ordered to take it
    // (IsValidObjective(CAPTURE) = secondary, near the front, capture allowed) and who is attacking it.
    if (hour % 24 == 0)
    {
        std::map<int, int> attackers;
        VuListIterator uit(AllUnitList);

        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            if (u->GetTeam() == 2 && u->IsBattalion() && u->GetUnitOrders() == GORD_CAPTURE && u->GetUnitObjective())
                attackers[u->GetUnitObjective()->GetCampID()]++;

        VuListIterator oit(AllObjList);
        int nNear = 0, valid = 0, sec = 0, front = 0, attacked = 0;
        char list[2048];
        int ln = 0;

        list[0] = 0;

        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            GridIndex x, y;
            o->GetLocation(&x, &y);
            float dd = sqrtf((float)((x - 301) * (x - 301) + (y - 580) * (y - 580)));

            if (o->GetTeam() != 6 || dd > 40.0F)
                continue;

            nNear++;
            int s = o->IsSecondary() ? 1 : 0, f = o->IsNearfront() ? 1 : 0;
            int a = attackers.count(o->GetCampID()) ? attackers[o->GetCampID()] : 0;
            sec += s;
            front += f;
            valid += s && f && GetRoE(2, 6, ROE_GROUND_CAPTURE) == ROE_ALLOWED;
            attacked += a > 0;

            if (s && ln < 1900)
                ln += sprintf(list + ln, " #%d@%.0fkm%s%s", o->GetCampID(), dd, f ? "/front" : "", a ? "/ATTACKED" : "");
        }

        printf("PYOBJ h=%d DPRK objectives within 40 km of Pyongyang: %d, secondary %d, near front %d, valid capture "
               "targets %d, under ROK attack %d | secondary:%s\n",
               hour, nNear, sec, front, valid, attacked, list);

        // From each Pyongyang city objective, the shortest route over the objective link network to an
        // ROK-held objective: link count and every objective on it (id, type, owner, S = secondary,
        // F/2/3 = front/second/third line). Capture orders only reach secondaries within three links of
        // the front; the objectives in between are taken only by units passing through.
        for (int target : {260, 680})
        {
            Objective start = (Objective)GetEntityByCampID(target);

            if (!start || start->GetTeam() == 2)
                continue;

            std::map<Objective, Objective> prevOf;
            std::vector<Objective> q;
            Objective found = NULL;
            prevOf[start] = NULL;
            q.push_back(start);

            for (size_t qi = 0; qi < q.size() && !found; qi++)
            {
                Objective c = q[qi];

                for (int l = 0; l < c->NumLinks(); l++)
                {
                    Objective nb = c->GetNeighbor(l);

                    if (!nb || prevOf.count(nb))
                        continue;

                    prevOf[nb] = c;

                    if (nb->GetTeam() == 2)
                    {
                        found = nb;
                        break;
                    }

                    q.push_back(nb);
                }
            }

            char route[1024];
            int rn = 0, hops = 0;
            route[0] = 0;

            for (Objective c = found; c && rn < 960; c = prevOf[c], hops++)
            {
                GridIndex x, y;
                c->GetLocation(&x, &y);
                rn += sprintf(route + rn, " #%d(t%d %s%s%s %d,%d)", c->GetCampID(), c->GetType(),
                              c->GetTeam() == 2 ? "ROK" : "DPRK", c->IsSecondary() ? " S" : "",
                              c->IsFrontline() ? " F" : c->IsSecondline() ? " 2" : c->IsThirdline() ? " 3" : "", x, y);
            }

            printf("PYPATH h=%d #%d -> nearest ROK objective: %d links:%s\n", hour, target, found ? hops - 1 : -1,
                   route);
        }
    }

    fflush(stdout);
}

// CAPTURE order life cycle (battalio.cpp gOrderChangeHook), ROK and DPRK battalions: who ends a capture
// order (caller file:line and the new order), whether the objective had been taken by then, how long the
// order lasted; plus a snapshot of the units holding one now (moving / stuck / low supply / broken).
extern "C++" void (*gOrderChangeHook)(BattalionClass *u, int oldOrders, int newOrders, VU_ID oid, void *caller);

struct CapEnd
{
    int team, newOrders, taken;
    void *caller;
    bool operator<(const CapEnd &o) const
    {
        if (team != o.team) return team < o.team;
        if (newOrders != o.newOrders) return newOrders < o.newOrders;
        if (taken != o.taken) return taken < o.taken;
        return caller < o.caller;
    }
};
static std::map<CapEnd, int> gCapEnds;
static std::map<unsigned, CampaignTime> gCapStart;
static int gCapAssigned[NUM_TEAMS], gCapLife[NUM_TEAMS][4]; // ended after <1 h, 1-6 h, 6-24 h, >24 h
static std::map<unsigned, std::pair<int, int>> gCapPos;    // last snapshot position of capture holders

static const char *CallerName(void *addr);

// Order churn: every order or objective change of an ROK/DPRK battalion, by (team, old order, new order,
// caller), and how far the new objective is from the old one. Printed daily as CHURN.
struct ChurnKey
{
    int team, oldOrders, newOrders;
    void *caller;
    bool operator<(const ChurnKey &o) const
    {
        if (team != o.team) return team < o.team;
        if (oldOrders != o.oldOrders) return oldOrders < o.oldOrders;
        if (newOrders != o.newOrders) return newOrders < o.newOrders;
        return caller < o.caller;
    }
};
struct ChurnVal
{
    int n;
    double km;
};
static std::map<ChurnKey, ChurnVal> gChurn;
static int gChurnSame[NUM_TEAMS]; // calls that changed nothing (same order, same objective)

// RESERVE -> RESERVE re-assignments from BattalionClass::MoveUnit (its objective failed IsValidObjective, so it
// fell back to FindRetreatPath): why the old objective failed, and whether the new one passes the same test.
// [0] old none, [1] old not secondary, [2] old not ours, [3] old near the front, [4] old valid(?),
// [5] new one valid for RESERVE, [6] new one invalid
static int gResWhy[NUM_TEAMS][7];

static int ReserveFailReason(int t, Objective o)
{
    if (!o)
        return 0;

    if (!o->IsSecondary())
        return 1;

    if (o->GetTeam() != t)
        return 2;

    if (o->IsNearfront())
        return 3;

    return 4;
}

// Who last gave each ROK/DPRK battalion its orders (and so its objective): the caller and the order, for
// attributing "no waypoints" failures (MoveFailHook) to the code that sent the unit somewhere it cannot go.
struct LastSetter
{
    void *caller;
    int newOrders;
};
static std::map<unsigned, LastSetter> gLastSetter;

static void CapOrderHook(BattalionClass *u, int oldOrders, int newOrders, VU_ID oid, void *caller)
{
    int t = u->GetTeam();

    if (t != 2 && t != 6)
        return;

    // CAPSECT: capture orders given, by the band of the objective (Korea x bands)
    if (newOrders == GORD_CAPTURE)
    {
        extern double gCapSect[8][3][4];
        Objective no = (Objective)vuDatabase->Find(oid);

        if (no && (oldOrders != GORD_CAPTURE || u->GetUnitObjective() != no))
        {
            GridIndex x, y;
            no->GetLocation(&x, &y);
            gCapSect[t][x < 400 ? 0 : x < 470 ? 1 : 2][2] += 1;
        }
    }

    unsigned id = u->Id().num_;
    LastSetter ls = {caller, newOrders};
    gLastSetter[id] = ls;

    {
        Objective oldObj = u->GetUnitObjective(), newObj = (Objective)vuDatabase->Find(oid);

        if (oldOrders == GORD_RESERVE && newOrders == GORD_RESERVE && oldObj != newObj &&
            strstr(CallerName(caller), "MoveUnit"))
        {
            gResWhy[t][ReserveFailReason(t, oldObj)]++;
            gResWhy[t][TeamInfo[t]->gtm->IsValidObjective(GORD_RESERVE, newObj) ? 5 : 6]++;
        }

        if (oldOrders == newOrders && oldObj == newObj)
            gChurnSame[t]++;
        else
        {
            ChurnKey k = {t, oldOrders, newOrders, caller};
            ChurnVal &v = gChurn[k];
            v.n++;

            if (oldObj && newObj)
            {
                GridIndex ax, ay, bx, by;
                oldObj->GetLocation(&ax, &ay);
                newObj->GetLocation(&bx, &by);
                v.km += Distance(ax, ay, bx, by);
            }
        }
    }

    if (oldOrders == GORD_CAPTURE)
    {
        // taken: 1 objective is ours now, 2 still a valid capture target (dropped anyway), 0 no longer valid
        Objective o = u->GetUnitObjective();
        int taken = !o ? 0 : o->GetTeam() == t ? 1
                    : TeamInfo[t]->gtm->IsValidObjective(GORD_CAPTURE, o) ? 2 : 0;
        CapEnd k = {t, newOrders, taken, caller};
        gCapEnds[k]++;
        std::map<unsigned, CampaignTime>::iterator it = gCapStart.find(id);

        if (it != gCapStart.end())
        {
            CampaignTime h = (TheCampaign.CurrentTime - it->second) / CampaignHours;
            gCapLife[t][h < 1 ? 0 : h < 6 ? 1 : h < 24 ? 2 : 3]++;
            gCapStart.erase(it);
        }
    }

    if (newOrders == GORD_CAPTURE)
    {
        gCapAssigned[t]++;
        gCapStart[id] = TheCampaign.CurrentTime;
    }
}

static const char *CallerName(void *addr)
{
    static std::map<void *, std::string> cache;
    std::map<void *, std::string>::iterator it = cache.find(addr);

    if (it != cache.end())
        return it->second.c_str();

    HANDLE proc = GetCurrentProcess();
    char symBuf[sizeof(IMAGEHLP_SYMBOL64) + 256];
    IMAGEHLP_SYMBOL64 *sym = (IMAGEHLP_SYMBOL64 *)symBuf;
    sym->SizeOfStruct = sizeof(IMAGEHLP_SYMBOL64);
    sym->MaxNameLength = 255;
    DWORD64 d64 = 0;
    DWORD d32 = 0;
    IMAGEHLP_LINE64 ln = {sizeof(IMAGEHLP_LINE64)};
    char out[512];
    const char *name = SymGetSymFromAddr64(proc, (DWORD64)addr - 1, &d64, sym) ? sym->Name : "?";

    if (SymGetLineFromAddr64(proc, (DWORD64)addr - 1, &d32, &ln))
    {
        const char *f = strrchr(ln.FileName, '\\');
        sprintf(out, "%s %s:%lu", name, f ? f + 1 : ln.FileName, ln.LineNumber);
    }
    else
        sprintf(out, "%s", name);

    return (cache[addr] = out).c_str();
}

static void ChurnLog(int hour)
{
    static const char *ord[] = {"RES", "CAP", "SEC", "ASL", "ABN", "CMD", "DEF", "SUP", "REP", "AD", "RCN", "RAD"};

    for (int t : {2, 6})
    {
        int total = 0, bns = 0;
        std::vector<std::pair<int, ChurnKey>> v;

        for (std::map<ChurnKey, ChurnVal>::iterator it = gChurn.begin(); it != gChurn.end(); ++it)
            if (it->first.team == t)
                total += it->second.n, v.push_back(std::make_pair(it->second.n, it->first));

        VuListIterator uit(AllUnitList);
        std::set<unsigned> seen;

        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            if (u->GetTeam() == t && u->IsBattalion() && seen.insert((unsigned)u->Id().num_).second)
                bns++;

        std::sort(v.begin(), v.end(), [](const std::pair<int, ChurnKey> &a, const std::pair<int, ChurnKey> &b) {
            return a.first > b.first;
        });
        printf("CHURN h=%d team %d: %d order/objective changes in 24 h (%.1f per battalion), %d calls that changed "
               "nothing\n", hour, t, total, bns ? (double)total / bns : 0.0, gChurnSame[t]);

        for (size_t i = 0; i < v.size() && i < 8; i++)
        {
            const ChurnVal &c = gChurn[v[i].second];
            printf("CHURN   %5d  %s -> %s by %s, new objective %.0f km from the old on average\n", c.n,
                   v[i].second.oldOrders >= 0 && v[i].second.oldOrders < 12 ? ord[v[i].second.oldOrders] : "?",
                   v[i].second.newOrders >= 0 && v[i].second.newOrders < 12 ? ord[v[i].second.newOrders] : "?",
                   CallerName(v[i].second.caller), c.n ? c.km / c.n : 0.0);
        }

        int *r = gResWhy[t];
        printf("CHURN   reserve fall-backs in MoveUnit: old objective none %d, not secondary %d, not ours %d, near the "
               "front %d, valid %d | the retreat objective is valid for RESERVE %d, invalid %d\n",
               r[0], r[1], r[2], r[3], r[4], r[5], r[6]);
        memset(gResWhy[t], 0, sizeof(gResWhy[t]));
        gChurnSame[t] = 0;
    }

    for (std::map<ChurnKey, ChurnVal>::iterator it = gChurn.begin(); it != gChurn.end(); ++it)
        it->second.n = 0, it->second.km = 0;
}

static void CapLog(int hour)
{
    static const char *ord[] = {"RES", "CAP", "SEC", "ASL", "ABN", "CMD", "DEF", "SUP", "REP", "AD", "RCN", "RAD"};

    if (hour % 24 == 0)
        ChurnLog(hour);
    int hold[NUM_TEAMS] = {0}, moving[NUM_TEAMS] = {0}, stuck[NUM_TEAMS] = {0}, lowsup[NUM_TEAMS] = {0},
        broken[NUM_TEAMS] = {0}, bns[NUM_TEAMS] = {0}, bnLow[NUM_TEAMS] = {0}, bnBroken[NUM_TEAMS] = {0};
    std::map<unsigned, std::pair<int, int>> pos;
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        int t = u->GetTeam();

        if ((t != 2 && t != 6) || !u->IsBattalion())
            continue;

        bns[t]++;
        bnLow[t] += u->GetUnitSupply() < 50;
        bnBroken[t] += u->Broken() ? 1 : 0;

        if (u->GetUnitOrders() != GORD_CAPTURE)
            continue;

        GridIndex x, y;
        u->GetLocation(&x, &y);
        unsigned id = u->Id().num_;
        pos[id] = std::make_pair((int)x, (int)y);
        hold[t]++;
        lowsup[t] += u->GetUnitSupply() < 50;
        broken[t] += u->Broken() ? 1 : 0;

        if (u->Moving())
        {
            moving[t]++;
            std::map<unsigned, std::pair<int, int>>::iterator p = gCapPos.find(id);

            if (p != gCapPos.end() && abs(p->second.first - x) + abs(p->second.second - y) <= 1)
                stuck[t]++;
        }
    }

    gCapPos.swap(pos);

    for (int t : {2, 6})
    {
        int ended = 0, taken = 0;

        for (std::map<CapEnd, int>::iterator it = gCapEnds.begin(); it != gCapEnds.end(); ++it)
            if (it->first.team == t)
                ended += it->second, taken += it->first.taken == 1 ? it->second : 0;

        printf("CAPORD h=%d team %d: battalions %d (supply<50 %d, broken %d) | CAPTURE held now %d: moving %d, "
               "stuck since last log %d, supply<50 %d, broken %d | since start assigned %d, ended %d (objective "
               "taken %d), lasted <1h %d 1-6h %d 6-24h %d >24h %d\n",
               hour, t, bns[t], bnLow[t], bnBroken[t], hold[t], moving[t], stuck[t], lowsup[t], broken[t],
               gCapAssigned[t], ended, taken, gCapLife[t][0], gCapLife[t][1], gCapLife[t][2], gCapLife[t][3]);

        // the eight biggest ways a capture order ends
        std::vector<std::pair<int, CapEnd>> v;

        for (std::map<CapEnd, int>::iterator it = gCapEnds.begin(); it != gCapEnds.end(); ++it)
            if (it->first.team == t)
                v.push_back(std::make_pair(it->second, it->first));

        std::sort(v.begin(), v.end(), [](const std::pair<int, CapEnd> &a, const std::pair<int, CapEnd> &b)
                  { return a.first > b.first; });

        for (size_t i = 0; i < v.size() && i < 8; i++)
            printf("CAPORD   %5d -> %s %s by %s\n", v[i].first,
                   v[i].second.newOrders >= 0 && v[i].second.newOrders < 12 ? ord[v[i].second.newOrders] : "?",
                   v[i].second.taken == 1 ? "(objective taken)"
                   : v[i].second.taken == 2 ? "(objective STILL VALID)" : "(objective no longer valid)",
                   CallerName(v[i].second.caller));
    }
}

// Why battalions that want to move do not (battalio.cpp gMoveDiag / gMoveFailHook). Every 6 h: per team
// the count of path failures, failed waypoint builds, brigade-column waits and holds; then the units that
// failed most often, with what lies on the straight line to where they wanted to go: water cells
// (rivers) and the bridges within 3 km of it (status, owner).
extern "C++" int gMoveDiag[NUM_TEAMS][4];
extern "C++" int gMovePartial[8];
extern "C++" int gMoveObjPartial[8];
extern "C++" int gWPFail[8][2];
extern "C++" int gWPFailLeg[3];
extern "C++" int gWPFailDiag;
extern "C++" int gWPWhy[8][8];
extern "C++" int gWPSample[24][8];
extern "C++" int gWPSampleN;
extern "C++" int gWPPair[256][7];
extern "C++" int gWPPairN;
extern "C++" void (*gMoveFailHook)(BattalionClass *u, int why, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny);

struct MoveFail
{
    int count, why, team;
    GridIndex x, y, nx, ny;
    GridIndex lx, ly; // "no waypoints" from the first leg: where that first waypoint was
    int lobj;
};
static std::map<unsigned, MoveFail> gMoveFails;

// "no waypoints" failures by (team, the order the unit holds, the code that last gave it orders), cumulative
struct FailSrc
{
    int team, orders;
    void *caller;
    bool operator<(const FailSrc &o) const
    {
        if (team != o.team) return team < o.team;
        if (orders != o.orders) return orders < o.orders;
        return caller < o.caller;
    }
};
static std::map<FailSrc, int> gFailSrc;

static void MoveFailHook(BattalionClass *u, int why, GridIndex x, GridIndex y, GridIndex nx, GridIndex ny)
{
    if (why == 1)
    {
        std::map<unsigned, LastSetter>::iterator ls = gLastSetter.find(u->Id().num_);
        FailSrc k = {u->GetTeam(), u->GetOrders(), ls == gLastSetter.end() ? NULL : ls->second.caller};
        gFailSrc[k]++;

        // a few failures in full: where the unit is, which objective it routes from, and whether the walk
        // from each candidate start to its objective exists
        static int shown;

        if (shown < 40 && ls != gLastSetter.end() && strstr(CallerName(ls->second.caller), "MoveUnit"))
        {
            extern int GroundReachable(Unit u, Objective o);
            GridIndex ux, uy, ox = 0, oy = 0, tx = 0, ty = 0;
            u->GetLocation(&ux, &uy);
            Objective nearest = FindNearestObjective(ux, uy, NULL);
            Objective last = u->last_obj != FalconNullId ? FindObjective(u->last_obj) : NULL;
            Objective t = u->GetUnitObjective();
            PathClass p;
            int fromNearest = nearest && t ? u->GetUnitObjectivePath(&p, nearest, t) : -9;
            int fromLast = last && t ? u->GetUnitObjectivePath(&p, last, t) : -9;

            if (nearest)
                nearest->GetLocation(&ox, &oy);

            if (t)
                t->GetLocation(&tx, &ty);

            printf("MOVE   fail detail: bn %u team %d at (%d,%d) nearest obj #%d (%d,%d) team %d, last obj #%d, "
                   "objective #%d (%d,%d) team %d type %d, route nearest->obj %d, last->obj %d, set by %s\n",
                   (unsigned)u->Id().num_, u->GetTeam(), ux, uy, nearest ? nearest->GetCampID() : -1, ox, oy,
                   nearest ? nearest->GetTeam() : -1, last ? last->GetCampID() : -1, t ? t->GetCampID() : -1, tx, ty,
                   t ? t->GetTeam() : -1, t ? (int)t->GetType() : -1, fromNearest, fromLast,
                   CallerName(ls->second.caller));
            shown++;
        }
    }

    MoveFail &f = gMoveFails[u->Id().num_];
    f.count++, f.why = why, f.team = u->GetTeam();
    f.x = x, f.y = y, f.nx = nx, f.ny = ny;
    if (why == 1)
        f.lx = gWPFailLeg[0], f.ly = gWPFailLeg[1], f.lobj = gWPFailLeg[2];
}

static void MoveLog(int hour)
{
    static int prev[NUM_TEAMS][4];

    for (int t : {2, 6})
    {
        int d[4];

        for (int k = 0; k < 4; k++)
            d[k] = gMoveDiag[t][k] - prev[t][k], prev[t][k] = gMoveDiag[t][k];

        int units = 0;

        for (std::map<unsigned, MoveFail>::iterator it = gMoveFails.begin(); it != gMoveFails.end(); ++it)
            units += it->second.team == t;

        static int prevPartial[NUM_TEAMS], prevObjPartial[NUM_TEAMS];
        int partial = gMovePartial[t % 8] - prevPartial[t];
        int objPartial = gMoveObjPartial[t % 8] - prevObjPartial[t];
        prevPartial[t] = gMovePartial[t % 8];
        prevObjPartial[t] = gMoveObjPartial[t % 8];

        static int prevWP[NUM_TEAMS][2];
        int wp0 = gWPFail[t % 8][0] - prevWP[t][0], wp1 = gWPFail[t % 8][1] - prevWP[t][1];
        prevWP[t][0] = gWPFail[t % 8][0];
        prevWP[t][1] = gWPFail[t % 8][1];

        printf("MOVE h=%d team %d: no grid path %d, no waypoints %d (objective route %d, first leg %d), column wait %d, "
               "hold %d, partial path taken %d, partial objective route taken %d (last 6 h); %d battalions with path "
               "failures\n", hour, t, d[0], d[1], wp0, wp1, d[2], d[3], partial, objPartial, units);

        static int prevWhy[NUM_TEAMS][8];
        int w[8];

        for (int k = 0; k < 8; k++)
            w[k] = gWPWhy[t % 8][k] - prevWhy[t][k], prevWhy[t][k] = gWPWhy[t % 8][k];

        printf("MOVE h=%d team %d: objective route failed because: cannot move %d, no link route %d, rules of "
               "engagement %d, broken bridge %d, longer than path buffer %d, search missed it %d, found with the "
               "whole node pool %d (last 6 h)\n", hour, t, w[0], w[1], w[2], w[3], w[4], w[5], w[6]);

        std::vector<std::pair<int, unsigned>> v;

        for (std::map<unsigned, MoveFail>::iterator it = gMoveFails.begin(); it != gMoveFails.end(); ++it)
            if (it->second.team == t)
                v.push_back(std::make_pair(it->second.count, it->first));

        std::sort(v.rbegin(), v.rend());

        for (size_t i = 0; i < v.size() && i < 6; i++)
        {
            const MoveFail &f = gMoveFails[v[i].second];
            int water = 0, cells = 0;
            int len = (int)Distance(f.x, f.y, f.nx, f.ny);

            for (int s = 0; s <= len; s++)
            {
                GridIndex cx = (GridIndex)(f.x + (f.nx - f.x) * (len ? (float)s / len : 0) + 0.5f);
                GridIndex cy = (GridIndex)(f.y + (f.ny - f.y) * (len ? (float)s / len : 0) + 0.5f);
                cells++;
                water += GetCover(cx, cy) == Water;
            }

            char bridges[256] = "";
            int nb = 0, n = 0;
            VuListIterator oit(AllObjList);

            for (Objective o = GetFirstObjective(&oit); o && nb < 4; o = GetNextObjective(&oit))
            {
                if (o->GetType() != TYPE_BRIDGE)
                    continue;

                GridIndex bx, by;
                o->GetLocation(&bx, &by);
                // distance from the bridge to the segment
                float vx = (float)(f.nx - f.x), vy = (float)(f.ny - f.y), wx = (float)(bx - f.x), wy = (float)(by - f.y);
                float l2 = vx * vx + vy * vy, tt = l2 > 0 ? (wx * vx + wy * vy) / l2 : 0;
                tt = tt < 0 ? 0 : tt > 1 ? 1 : tt;
                float ddx = wx - tt * vx, ddy = wy - tt * vy;

                if (ddx * ddx + ddy * ddy <= 9.0f)
                    n += sprintf(bridges + n, " #%d %d%% team%d", (int)o->GetCampID(), (int)o->GetObjectiveStatus(),
                                 (int)o->GetTeam()),
                        nb++;
            }

            printf("MOVE   bn %u: %d failures (%s) at (%d,%d) -> (%d,%d) %d km: water cells %d/%d, bridges:%s\n",
                   v[i].second, f.count, f.why ? "no waypoints" : "no grid path", f.x, f.y, f.nx, f.ny, len, water,
                   cells, nb ? bridges : " none within 3 km");

            if (f.why == 1 && f.lobj)
            {
                Objective lo = (Objective)GetEntityByCampID(f.lobj);
                printf("MOVE     first leg to #%d (type %d, team %d) at (%d,%d), %.0f km from the unit; cell cost here "
                       "%.1f there %.1f (road ok %.1f)\n",
                       f.lobj, lo ? (int)lo->GetType() : -1, lo ? (int)lo->GetTeam() : -1, f.lx, f.ly,
                       Distance(f.x, f.y, f.lx, f.ly), GetMovementCost(f.x, f.y, Tracked, 0, Here),
                       GetMovementCost(f.lx, f.ly, Tracked, 0, Here),
                       GetMovementCost(f.lx, f.ly, Tracked, PATH_ROADOK, Here));
            }
        }
    }

    static int shown;

    for (; shown < gWPSampleN; shown++)
    {
        const int *s = gWPSample[shown];
        printf("MOVE   route fail sample: unit #%d team %d, from objective #%d to #%d: code %d, %d hops by the "
               "rules, first-hop link cost %d, whole-pool search %d\n", s[0], s[1], s[2], s[3], s[4], s[5], s[6],
               s[7]);
    }

    {
        // cumulative: which code last gave the failing units their orders
        static const char *ord[] = {"RES", "CAP", "SEC", "ASL", "ABN", "CMD", "DEF", "SUP", "REP", "AD", "RCN", "RAD"};
        std::vector<std::pair<int, FailSrc>> sv;

        for (std::map<FailSrc, int>::iterator it = gFailSrc.begin(); it != gFailSrc.end(); ++it)
            sv.push_back(std::make_pair(it->second, it->first));

        std::sort(sv.begin(), sv.end(), [](const std::pair<int, FailSrc> &a, const std::pair<int, FailSrc> &b) {
            return a.first > b.first;
        });

        for (size_t k = 0; k < sv.size() && k < 12; k++)
            printf("MOVE   no-waypoints source h=%d: %5d team %d orders %s, last set by %s\n", hour, sv[k].first,
                   sv[k].second.team, sv[k].second.orders >= 0 && sv[k].second.orders < 12 ? ord[sv[k].second.orders] : "?",
                   sv[k].second.caller ? CallerName(sv[k].second.caller) : "(scenario start, never re-ordered)");

        // cumulative: the routes that failed most often
        std::vector<std::pair<int, int>> pv;

        for (int i = 0; i < gWPPairN; i++)
            pv.push_back(std::make_pair(gWPPair[i][6], i));

        std::sort(pv.rbegin(), pv.rend());

        for (size_t k = 0; k < pv.size() && k < 15; k++)
        {
            const int *p = gWPPair[pv[k].second];
            Objective a = (Objective)GetEntityByCampID(p[1]), b = (Objective)GetEntityByCampID(p[2]);
            GridIndex ax = 0, ay = 0, bx = 0, by = 0;

            if (a)
                a->GetLocation(&ax, &ay);

            if (b)
                b->GetLocation(&bx, &by);

            printf("MOVE   route fail pair h=%d: team %d #%d (%d,%d) type %d -> #%d (%d,%d) type %d: %d times, code %d, "
                   "tactic %d orders %d\n", hour, p[0], p[1], ax, ay, a ? (int)a->GetType() : -1, p[2], bx, by,
                   b ? (int)b->GetType() : -1, p[6], p[3], p[4], p[5]);
        }
    }

    gMoveFails.clear();
}

// ---------------------------------------------------------------------------
// China reinforcement wave (prototype). prcwave=MIN:MAX -- when event 11 (China joins) fires, China's
// ground units arrive as a wave: each brigade (with its battalions) and each independent battalion is
// moved to a DPRK-held secondary objective MIN-MAX km behind the front, spread west to east, instead
// of starting its war 300+ km away on the Yalu. prcoff=H -- then put DPRK on the OFFENSIVE for H hours
// (re-asserted every hour, since Blue's own offensives force DPRK back onto the defensive), aimed at the
// Blue-held primary objective nearest the wave.
static int gPrcWaveMin, gPrcWaveMax, gPrcOffHours, gPrcWaveDone;
static CampaignTime gPrcOffUntil;
static VU_ID gPrcOffObjective;
static std::vector<VU_ID> gPrcGroups; // brigades and independent battalions of team 5 at load

static void PrcRecord()
{
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        if (u->GetTeam() == 5 && u->GetDomain() == DOMAIN_LAND &&
            (u->IsBrigade() || (u->IsBattalion() && !u->GetUnitParent())))
            gPrcGroups.push_back(u->Id());

    printf("PRCWAVE recorded %d Chinese brigades / independent battalions\n", (int)gPrcGroups.size());
}

static void PrcMove(Unit u, Objective o, int jitter)
{
    GridIndex ox, oy;
    o->GetLocation(&ox, &oy);
    u->DisposeWayPoints();
    u->SetLocation(ox + (jitter % 3) - 1, oy + ((jitter / 3) % 3) - 1);
    u->SetUnitDestination(ox, oy);
}

static void PrcWave(int hour)
{
    std::vector<Objective> cand;
    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (o->GetTeam() != 6 || !o->IsSecondary())
            continue;

        GridIndex x, y;
        o->GetLocation(&x, &y);
        float d = DistanceToFront(x, y);

        if (d >= gPrcWaveMin && d <= gPrcWaveMax)
            cand.push_back(o);
    }

    if (cand.empty())
    {
        printf("PRCWAVE h=%d: no DPRK objective %d-%d km behind the front\n", hour, gPrcWaveMin, gPrcWaveMax);
        return;
    }

    std::sort(cand.begin(), cand.end(), [](Objective a, Objective b) {
        GridIndex ax, ay, bx, by;
        a->GetLocation(&ax, &ay);
        b->GetLocation(&bx, &by);
        return ax < bx;
    });

    int groups = 0, bns = 0, veh = 0;
    long sx = 0, sy = 0;
    float dsum = 0;
    const int n = (int)gPrcGroups.size();

    for (int i = 0; i < n; i++)
    {
        Unit g = (Unit)vuDatabase->Find(gPrcGroups[i]);

        if (!g || g->IsDead())
            continue;

        Objective o = cand[(size_t)i * cand.size() / n];
        GroundTaskingManagerClass *gtm = TeamInfo[g->GetTeam()]->gtm;
        int orders = gtm->IsValidObjective(GORD_DEFEND, o) ? GORD_DEFEND : GORD_RESERVE;
        PrcMove(g, o, 0);
        int j = 1;

        for (Unit e = g->IsBrigade() ? g->GetFirstUnitElement() : NULL; e; e = g->GetNextUnitElement())
        {
            PrcMove(e, o, j++);
            bns++;
            veh += e->GetTotalVehicles();
        }

        if (g->IsBattalion())
            bns++, veh += g->GetTotalVehicles();

        g->SetUnitOrders(orders, o->Id());
        GridIndex x, y;
        o->GetLocation(&x, &y);
        sx += x, sy += y, dsum += DistanceToFront(x, y);
        groups++;
    }

    printf("PRCWAVE h=%d: moved %d groups (%d battalions, %d vehicles) to %d objectives %d-%d km behind the front, "
           "mean %.0f km, centre (%ld,%ld)\n",
           hour, groups, bns, veh, (int)cand.size(), gPrcWaveMin, gPrcWaveMax, groups ? dsum / groups : 0.0f,
           groups ? sx / groups : 0, groups ? sy / groups : 0);

    if (gPrcOffHours > 0 && groups)
    {
        // aim at the Blue-held primary objective nearest the wave's centre
        GridIndex cx = (GridIndex)(sx / groups), cy = (GridIndex)(sy / groups);
        Objective best = NULL;
        float bd = 1e9f;
        VuListIterator pit(POList);

        for (Objective p = GetFirstObjective(&pit); p; p = GetNextObjective(&pit))
        {
            if (GetRoE(6, p->GetTeam(), ROE_GROUND_CAPTURE) != ROE_ALLOWED)
                continue;

            GridIndex x, y;
            p->GetLocation(&x, &y);
            float d = Distance(cx, cy, x, y);

            if (d < bd)
                bd = d, best = p;
        }

        if (best)
        {
            gPrcOffObjective = best->Id();
            gPrcOffUntil = TheCampaign.CurrentTime + gPrcOffHours * CampaignHours;
            printf("PRCOFF h=%d: DPRK on the offensive for %d h against PO %d (%.0f km from the wave)\n", hour,
                   gPrcOffHours, (int)best->GetCampID(), bd);
        }
    }
}

static void PrcTick(int iter)
{
    if (gPrcWaveMax > 0 && !gPrcWaveDone && CampEvents && 11 < CE_Events && CampEvents[11] &&
        CampEvents[11]->HasFired())
    {
        gPrcWaveDone = 1;
        PrcWave(iter / 60);
    }

    // every tick: Blue's own offensives push DPRK back to DEFENSIVE, and a GTM cycle that cannot staff
    // half its capture objectives zeroes the action's points (consolidate)
    if (gPrcOffUntil && TheCampaign.CurrentTime < gPrcOffUntil)
    {
        TeamClass *t = TeamInfo[6];
        Objective o = (Objective)vuDatabase->Find(gPrcOffObjective);

        if (t && o && GetRoE(6, o->GetTeam(), ROE_GROUND_CAPTURE) == ROE_ALLOWED &&
            t->GetGroundActionType() != GACTION_OFFENSIVE)
        {
            TeamGndActionType a = *t->GetGroundAction();
            a.actionType = GACTION_OFFENSIVE;
            a.actionObjective = o->Id();
            a.actionTime = TheCampaign.CurrentTime;
            a.actionTimeout = gPrcOffUntil;
            a.actionTempo = 50;
            a.actionPoints = 80;
            t->SetGroundAction(&a);

            if (t->GetInitiative() < 60)
                t->SetInitiative(60);
        }
    }
}

// Squadron rebasing: per team, how many squadrons have left the base they started the run on.
static std::map<VU_ID, VU_ID> gSqStartBase;

static void RebaseLog(int hour)
{
    int moved[NUM_TEAMS] = {0}, total[NUM_TEAMS] = {0};
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        if (!u->IsSquadron() || u->GetTeam() >= NUM_TEAMS)
            continue;

        VU_ID ab = u->GetUnitAirbaseID();
        auto it = gSqStartBase.find(u->Id());

        if (it == gSqStartBase.end())
            gSqStartBase[u->Id()] = ab;
        else if (it->second != ab)
            moved[u->GetTeam()]++;

        total[u->GetTeam()]++;
    }

    printf("REBASE h=%d ROK %d/%d US %d/%d DPRK %d/%d PRC %d/%d squadrons on a different base than at start\n", hour,
           moved[2], total[2], moved[1], total[1], moved[6], total[6], moved[5], total[5]);
}

// allylog=1 -- hourly, what the AI has told China's and Russia's starting battalions to do.
static int gAllyLog;
static std::vector<VU_ID> gAllyIds;

static void AllyLog(int hour)
{
    if (gAllyIds.empty())
    {
        VuListIterator uit(AllUnitList);

        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
            if (u->IsBattalion() && (u->GetTeam() == 5 || u->GetTeam() == 4))
                gAllyIds.push_back(u->Id());
    }

    std::map<std::string, int> hist;

    for (size_t i = 0; i < gAllyIds.size(); i++)
    {
        Unit u = FindUnit(gAllyIds[i]);

        if (!u)
            continue;

        GridIndex x, y, dx, dy, ox = -1, oy = -1;
        u->GetLocation(&x, &y);
        u->GetUnitDestination(&dx, &dy);
        Objective o = u->GetUnitObjective();

        if (o)
            o->GetLocation(&ox, &oy);

        char key[128];
        sprintf(key, "team%d orders=%d assigned=%d obj=%s tactic=%d %s", (int)u->GetTeam(), u->GetUnitOrders(),
                u->Assigned() ? 1 : 0, o ? "yes" : "none", u->GetUnitTactic(),
                (o && Distance(x, y, ox, oy) < 3.0f) ? "AT-obj" : (o ? "away-from-obj" : ""));
        hist[key]++;

        if (i < 2)
            printf("ALLY h=%d bn=%d team=%d at %d,%d dest %d,%d orders=%d obj %d,%d assigned=%d tactic=%d moving=%d\n",
                   hour, (int)u->GetCampID(), (int)u->GetTeam(), x, y, dx, dy, u->GetUnitOrders(), ox, oy,
                   u->Assigned() ? 1 : 0, u->GetUnitTactic(), u->Moving() ? 1 : 0);
    }

    for (auto &h : hist)
        printf("ALLYSUM h=%d %3d x %s\n", hour, h.second, h.first.c_str());
}

// Engineers answer only their own division's requests (gtm.cpp RequestEngineer), so list, per
// team and division: battalions, engineer battalions (active + reinforcements).
static void DumpEngineers(void)
{
    std::map<std::pair<int, int>, int> bn, eng, engInact;
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        if (u->IsBattalion())
        {
            std::pair<int, int> k(u->GetTeam(), u->GetUnitDivision());
            bn[k]++;

            if (u->GetUnitNormalRole() == GRO_ENGINEER)
                eng[k]++;
        }

    VuListIterator iit(InactiveList);

    for (Unit u = GetFirstUnit(&iit); u; u = GetNextUnit(&iit))
        if (u->IsBattalion() && u->GetUnitNormalRole() == GRO_ENGINEER)
            engInact[std::pair<int, int>(u->GetTeam(), u->GetUnitDivision())]++;

    for (auto &e : bn)
        printf("ENGDIV team=%d div=%d battalions=%d engineers=%d reinfEngineers=%d\n", e.first.first, e.first.second,
               e.second, eng[e.first], engInact[e.first]);
}

// Hourly: per team, bridges blown (<30%: impassable unless an engineer is within 1 km, path.cpp),
// damaged (<50%: what engineers are sent to, gndunit.cpp), and how many have an engineer on them.
static void BridgeLog(int hour)
{
    int blown[NUM_TEAMS] = {0}, damaged[NUM_TEAMS] = {0}, covered[NUM_TEAMS] = {0}, engBusy[NUM_TEAMS] = {0},
        engTotal[NUM_TEAMS] = {0};
    std::vector<Unit> engs;
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        if (u->IsBattalion() && u->GetUnitNormalRole() == GRO_ENGINEER && !u->IsDead())
            engs.push_back(u), engTotal[u->GetTeam()]++;

    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (o->GetType() != TYPE_BRIDGE || o->GetObjectiveStatus() >= 50)
            continue;

        int t = o->GetTeam();
        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);
        (o->GetObjectiveStatus() < 30 ? blown : damaged)[t]++;

        for (Unit e : engs)
        {
            GridIndex ex, ey;
            e->GetLocation(&ex, &ey);

            if (e->GetTeam() == t && Distance(ex, ey, ox, oy) <= 1.0f)
            {
                covered[t]++;
                break;
            }
        }
    }

    for (Unit e : engs)
    {
        GridIndex ex, ey;
        e->GetLocation(&ex, &ey);
        Objective o = GetObjectiveByXY(ex, ey);

        if (o && o->GetType() == TYPE_BRIDGE)
            engBusy[e->GetTeam()]++;
    }

    for (int t : {2, 6})
        printf("BRIDGES h=%d team %d: blown(<30%%)=%d damaged(30-49%%)=%d withEngineer=%d | engineers %d, %d on a bridge\n",
               hour, t, blown[t], damaged[t], covered[t], engTotal[t], engBusy[t]);
}

static void DumpCampaign(const char *tag)
{
    printf("== %s\n", tag);
    printf("scenario=%s theater=%s save=%s day=%d endgame=%d time=%u seedrand=%d\n",
           TheCampaign.Scenario, TheCampaign.TheaterName, TheCampaign.SaveFile,
           TheCampaign.GetCampaignDay(), TheCampaign.EndgameResult,
           (unsigned int)TheCampaign.CurrentTime, rand());
    fflush(stdout);

    for (int t = 0; t < NUM_TEAMS; t++)
    {
        if (!TeamInfo[t])
            continue;
        TeamStatusType *cs = TeamInfo[t]->GetCurrentStats();
        printf("team %d %-12s gnd=%d air=%d ad=%d sea=%d ab=%d init=%d\n", t,
               TeamInfo[t]->name, cs->groundVehs, cs->aircraft,
               cs->airDefenseVehs, cs->ships, cs->airbases,
               TeamInfo[t]->GetInitiative());
    }

    int active = 0, inactive = 0;
    int counts[NUM_TEAMS][6];
    int inactiveCounts[NUM_TEAMS][6];
    memset(counts, 0, sizeof(counts));
    memset(inactiveCounts, 0, sizeof(inactiveCounts));

    CountUnitList(AllUnitList, counts, &active);
    CountUnitList(InactiveList, inactiveCounts, &inactive);

    printf("units=%d (active=%d inactive=%d)\n", active + inactive, active,
           inactive);

    {
        std::set<unsigned int> ids;
        int n = 0, dup = 0;
        VuListIterator iit(InactiveList);
        Unit u = GetFirstUnit(&iit);

        while (u)
        {
            n++;

            if (!ids.insert(u->Id().num_).second)
                dup++;

            u = GetNextUnit(&iit);
        }

        printf("  inactive total=%d unique=%d dup=%d\n", n, (int)ids.size(),
               dup);
    }

    for (int t = 0; t < NUM_TEAMS; t++)
    {
        int sum = 0;

        for (int k = 0; k < 6; k++)
            sum += counts[t][k] + inactiveCounts[t][k];

        if (!sum)
            continue;

        printf("  team %d %-12s bat=%d+%d bde=%d+%d sqn=%d+%d tf=%d+%d "
               "flt=%d+%d pkg=%d+%d total=%d\n",
               t, TeamInfo[t]->name, counts[t][0], inactiveCounts[t][0],
               counts[t][1], inactiveCounts[t][1], counts[t][2],
               inactiveCounts[t][2], counts[t][3], inactiveCounts[t][3],
               counts[t][4], inactiveCounts[t][4], counts[t][5],
               inactiveCounts[t][5], sum);
    }

    int objs = 0;
    int airbases[NUM_TEAMS];
    int airstrips[NUM_TEAMS];
    memset(airbases, 0, sizeof(airbases));
    memset(airstrips, 0, sizeof(airstrips));

    {
        VuListIterator oit(AllObjList);
        Objective o = GetFirstObjective(&oit);

        while (o)
        {
            objs++;
            int t = o->GetTeam();

            if (t >= 0 && t < NUM_TEAMS)
            {
                if (o->GetType() == TYPE_AIRBASE)
                    airbases[t]++;
                else if (o->GetType() == TYPE_AIRSTRIP)
                    airstrips[t]++;
            }

            o = GetNextObjective(&oit);
        }
    }

    printf("objectives=%d\n", objs);

    for (int t = 0; t < NUM_TEAMS; t++)
    {
        if (!airbases[t] && !airstrips[t])
            continue;

        printf("  team %d %-12s airbases=%d airstrips=%d\n", t,
               TeamInfo[t]->name, airbases[t], airstrips[t]);
    }

    fflush(stdout);
}


// ---------------------------------------------------------------------------
// Timeline recorder (tools/campsim/viewer.html plays it back).
//
// One JSON object per line. Line 1 is "meta": every objective once, with its
// grid position. Each later line is a frame: the objectives whose owner
// changed since the last frame, every mobile unit's position and strength,
// and per-team totals. Grid units are the campaign's own (1 km).
// ---------------------------------------------------------------------------
// The engine's headers swap in ResFOpen for fopen, and the CRT FILE machinery
// corrupted the (SmartHeap) heap here, so the timeline goes through plain
// Win32 file I/O instead.
static HANDLE gTl = INVALID_HANDLE_VALUE;
static std::string gTlBuf;

static void TlFlush(void)
{
    DWORD w;

    if (gTl != INVALID_HANDLE_VALUE && !gTlBuf.empty())
        WriteFile(gTl, gTlBuf.data(), (DWORD)gTlBuf.size(), &w, NULL);

    gTlBuf.clear();
}

static void TlPrintf(const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(tmp, sizeof(tmp) - 1, fmt, ap);
    va_end(ap);

    if (n < 0)
        n = (int)sizeof(tmp) - 1;

    gTlBuf.append(tmp, n);

    if (gTlBuf.size() > 65536)
        TlFlush();
}
static std::map<int, int> gTlObjTeam;
static std::set<unsigned int> gTlNamed;     // units whose name the timeline has written ("nm")

// longer than TlPrintf's 512-byte buffer (the "nm" list of the first frame is ~100 KB)
static void TlAppend(const std::string &s)
{
    gTlBuf.append(s);

    if (gTlBuf.size() > 65536)
        TlFlush();
}

static std::string TlEscape(const char *s)
{
    std::string o;

    for (; s && *s; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\')
            o += '\\';

        if (c >= 32 && c < 127)
            o += (char)c;
    }

    return o;
}

static void TimelineMeta(const char *save, unsigned int seed, int days)
{
    if (gTl == INVALID_HANDLE_VALUE)
        return;

    TlPrintf("{\"meta\":1,\"scenario\":\"%s\",\"seed\":%u,\"days\":%d,"
                 "\"day0\":%d,\"teams\":[",
            save, seed, days, TheCampaign.GetCampaignDay());

    for (int t = 0; t < NUM_TEAMS; t++)
        TlPrintf("%s\"%s\"", t ? "," : "",
                TeamInfo[t] ? TeamInfo[t]->name : "");

    TlPrintf("],\"roe\":[");

    for (int a = 0; a < NUM_TEAMS; a++)
    {
        TlPrintf("%s[", a ? "," : "");

        for (int b = 0; b < NUM_TEAMS; b++)
            TlPrintf("%s%d", b ? "," : "", GetRoE(a, b, ROE_GROUND_CAPTURE));

        TlPrintf("]");
    }

    {
        int po = 0;
        VuListIterator pit(POList);
        Objective p = GetFirstObjective(&pit);

        while (p)
        {
            po++;
            p = GetNextObjective(&pit);
        }

        TlPrintf("],\"po\":%d,\"objs\":[", po);
    }

    VuListIterator oit(AllObjList);
    Objective o = GetFirstObjective(&oit);
    int first = 1;

    while (o)
    {
        GridIndex x, y;
        _TCHAR nm[80] = "";
        Objective par = o->GetObjectiveParent();
        o->GetLocation(&x, &y);
        o->GetName(nm, sizeof(nm) - 1, FALSE);
        nm[sizeof(nm) - 1] = 0;
        // 5, 6 (appended): name, parent objective id
        TlPrintf("%s[%d,%d,%d,%d,%d,\"%s\",%d]", first ? "" : ",", (int)o->GetCampID(),
                (int)x, (int)y, (int)o->GetType(), (int)o->GetTeam(), TlEscape(nm).c_str(),
                par ? (int)par->GetCampID() : 0);
        gTlObjTeam[o->GetCampID()] = o->GetTeam();
        first = 0;
        o = GetNextObjective(&oit);
    }

    TlPrintf("]}\n");
    TlFlush();
}

// Which source objective each team's battalions are resupplied from (supply.cpp gSupplyPairs): the busiest
// source -> nearest-friendly-objective pairs, and the objectives that found no source. Cumulative.
extern std::map<std::pair<int, int>, int> gSupplyPairs[];
extern std::map<int, int> gSupplyNoSource[];

static void SupplySourceLog(int hour)
{
    for (int t : {2, 6})
    {
        auto tag = [](int id, char *buf, size_t n)
        {
            Objective o = id >= 0 ? (Objective)GetEntityByCampID(id) : NULL;
            GridIndex x = 0, y = 0;

            if (o)
                o->GetLocation(&x, &y);

            snprintf(buf, n, o ? "#%d (%d,%d) type %d owner %d" : "#%d none", id, x, y, o ? (int)o->GetType() : -1,
                     o ? (int)o->GetTeam() : -1);
        };
        std::vector<std::pair<int, std::pair<int, int>>> pv;
        int total = 0;

        for (auto &kv : gSupplyPairs[t])
            pv.push_back({kv.second, kv.first}), total += kv.second;

        std::sort(pv.rbegin(), pv.rend());
        printf("SUPSRC h=%d team %d: %d resupplies with a source, %zu distinct source->destination pairs (cumulative)\n",
               hour, t, total, pv.size());

        for (size_t k = 0; k < pv.size() && k < 10; k++)
        {
            char a[96], b[96];
            tag(pv[k].second.first, a, sizeof(a));
            tag(pv[k].second.second, b, sizeof(b));
            printf("SUPSRC   %d times: from %s -> to %s\n", pv[k].first, a, b);
        }

        std::vector<std::pair<int, int>> nv;
        int nototal = 0;

        for (auto &kv : gSupplyNoSource[t])
            nv.push_back({kv.second, kv.first}), nototal += kv.second;

        std::sort(nv.rbegin(), nv.rend());
        printf("SUPSRC h=%d team %d: %d resupplies found no source, from %zu nearest-friendly objectives\n", hour, t,
               nototal, nv.size());

        for (size_t k = 0; k < nv.size() && k < 8; k++)
        {
            char b[96];
            tag(nv[k].second, b, sizeof(b));
            printf("SUPSRC   %d times, nearest friendly objective %s\n", nv[k].first, b);
        }
    }
}

static int CountList(ListClass *l);

// One "sp" row per team, the supply chain end to end (indices are what tools read):
//  0-2   pools: supplyAvail fuelAvail replacementsAvail
//  3-4   supplyLevel fuelLevel (% the .tri IF_SUPPLY triggers read: units' have / (have + need))
//  5-7   last distribution ratio x1000 for supply, fuel, replacements (500 = the cap)
//  8-19  gSupplyDiag cumulative (SUPDIAG_* order: prod supply/fuel/repl, sent/got supply, sent/got fuel,
//        resupplies, lost-all, no-source, repl ground/air)
//  20-26 producers: supply sites, supply capacity/day, refineries, fuel capacity/day (what ProduceSupplies
//        sums: data rate x power), sites captured (produce 0), sites under 50% power, sites under 50% status
//  27-28 power stations owned (power + nuclear plants), their mean status
//  29-33 battalions, mean supply, within 30 km of the front, their mean supply, battalions under 25% supply
static void SupplyFrame()
{
    extern bool g_bPowerGrid;
    long v[NUM_TEAMS][34];
    memset(v, 0, sizeof(v));

    {
        VuListIterator oit(AllObjList);

        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            int tm = o->GetTeam();

            if (tm < 0 || tm >= NUM_TEAMS)
                continue;

            int type = o->GetType();
            extern bool g_bStoresNoProd;
            bool sup = type == TYPE_FACTORY || type == TYPE_PORT || (!g_bStoresNoProd && (type == TYPE_ARMYBASE || type == TYPE_DEPOT));
            bool ref = type == TYPE_REFINERY;

            // FindNearestFriendlyPowerStation takes nuclear plants too.
            if (type == TYPE_POWERPLANT || type == TYPE_NUCLEAR)
            {
                v[tm][27]++;
                v[tm][28] += o->GetObjectiveStatus();
                continue;
            }

            if (!sup && !ref)
                continue;

            v[tm][sup ? 20 : 22]++;

            if (o->GetObjectiveStatus() < 50)
                v[tm][26]++;

            if (o->GetObjectiveOldown() != o->GetOwner())
            {
                v[tm][24]++;
                continue;
            }

            long power = 100;

            if (g_bPowerGrid)
            {
                GridIndex x, y;
                o->GetLocation(&x, &y);
                Objective po = FindNearestFriendlyPowerStation(AllObjList, tm, x, y);
                power = po ? po->GetObjectiveStatus() : 0;
            }

            if (power < 50)
                v[tm][25]++;

            v[tm][sup ? 21 : 23] += o->GetObjectiveDataRate() * power / 100;
        }
    }

    {
        VuListIterator uit(AllUnitList);

        for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        {
            int tm = u->GetTeam();

            if (tm < 0 || tm >= NUM_TEAMS || !u->IsBattalion())
                continue;

            GridIndex x, y;
            u->GetLocation(&x, &y);
            int s = u->GetUnitSupply();
            v[tm][29]++;
            v[tm][30] += s;

            if (DistanceToFront(x, y) <= 30.0F)
                v[tm][31]++, v[tm][32] += s;

            if (s < 25)
                v[tm][33]++;
        }
    }

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        TeamClass *t = TeamInfo[tm];

        if (t)
        {
            TeamStatusType *cs = t->GetCurrentStats();
            v[tm][0] = t->GetSupplyAvail();
            v[tm][1] = t->GetFuelAvail();
            v[tm][2] = t->GetReplacementsAvail();
            v[tm][3] = cs->supplyLevel;
            v[tm][4] = cs->fuelLevel;
        }

        for (int k = 0; k < 3; k++)
            v[tm][5 + k] = gSupplyRatio[tm][k];

        for (int k = 0; k < SUPDIAG_LAST; k++)
            v[tm][8 + k] = gSupplyDiag[tm][k];

        if (v[tm][27])
            v[tm][28] /= v[tm][27];

        if (v[tm][29])
            v[tm][30] /= v[tm][29];

        if (v[tm][31])
            v[tm][32] /= v[tm][31];

        TlPrintf("%s[", tm ? "," : "");

        for (int k = 0; k < 34; k++)
            TlPrintf("%s%ld", k ? "," : "", v[tm][k]);

        TlPrintf("]");
    }
}

// kind: 0 battalion 1 brigade 2 squadron 3 taskforce 4 flight
static void TimelineFrame(CampaignTime startTime)
{
    if (gTl == INVALID_HANDLE_VALUE)
        return;

    EnterCriticalSection(&gVuLock);
    CampaignTime t = TheCampaign.CurrentTime;
    long sum[NUM_TEAMS][4]; // ground, air defense, aircraft, ships
    int objsOwned[NUM_TEAMS];
    std::string names;
    memset(sum, 0, sizeof(sum));
    memset(objsOwned, 0, sizeof(objsOwned));

    TlPrintf("{\"t\":%d,\"day\":%d,\"hour\":%d,\"o\":[",
            (int)((t - startTime) / CampaignMinutes),
            TheCampaign.GetCampaignDay(),
            (int)((t % CampaignDay) / CampaignHours));

    {
        VuListIterator oit(AllObjList);
        Objective o = GetFirstObjective(&oit);
        int first = 1;

        while (o)
        {
            int team = o->GetTeam();
            int id = o->GetCampID();

            if (team >= 0 && team < NUM_TEAMS)
                objsOwned[team]++;

            std::map<int, int>::iterator it = gTlObjTeam.find(id);

            if (it == gTlObjTeam.end() || it->second != team)
            {
                TlPrintf("%s[%d,%d,%d]", first ? "" : ",", id, team,
                        (int)o->GetObjectiveStatus());
                gTlObjTeam[id] = team;
                first = 0;
            }

            o = GetNextObjective(&oit);
        }
    }

    TlPrintf("],\"u\":[");
    {
        VuListIterator uit(AllUnitList);
        Unit u = GetFirstUnit(&uit);
        std::set<unsigned int> seen;
        int first = 1;

        names.clear();

        while (u)
        {
            int k = KindOf(u);
            int team = u->GetTeam();

            if (k >= 0 && k != 5 && team >= 0 && team < NUM_TEAMS &&
                seen.insert(u->Id().num_).second)
            {
                GridIndex x, y;
                u->GetLocation(&x, &y);
                int veh = u->GetTotalVehicles();
                int full = u->GetFullstrengthVehicles();

                if (k <= 1)
                    sum[team][u->GetUnitNormalRole() == GRO_AIRDEFENSE ? 1 : 0] += veh;
                else if (k == 2 || k == 4)
                    sum[team][2] += veh;
                else
                    sum[team][3] += veh;

                // Squadrons sit on their airbase and never move; the summary
                // counts them but the frame does not need them.
                if (k != 2)
                {
                    GridIndex ox = 0, oy = 0, dx = 0, dy = 0;
                    int oid = 0;

                    if (k <= 1)
                    {
                        Objective uo = u->GetUnitObjective();

                        if (uo)
                        {
                            uo->GetLocation(&ox, &oy);
                            oid = uo->GetCampID();
                        }

                        u->GetUnitDestination(&dx, &dy);
                    }

                    // 17..20 (appended, so readers of 0..16 are unaffected): status flags, fatigue,
                    // ground role or flight mission, parent brigade id
                    int flags = (u->Engaged() ? 1 : 0) | (u->Combat() ? 2 : 0) | (u->Broken() ? 4 : 0) |
                                (u->Losses() ? 8 : 0) | (u->Retreating() ? 16 : 0) | (u->Refused() ? 32 : 0) |
                                (u->Targeted() ? 64 : 0) | (u->Detached() ? 128 : 0);
                    Unit par = k == 0 ? u->GetUnitParent() : NULL;

                    TlPrintf("%s[%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u]", first ? "" : ",",
                             (unsigned)u->Id().num_, k, team, (int)x, (int)y, veh,
                             full, u->Moving() ? 1 : 0,
                             k <= 1 ? u->GetUnitMorale() : 0,
                             k <= 1 ? (int)u->GetUnitOrders() : 0,
                             k <= 1 ? (int)u->GetUnitTactic() : 0,
                             k <= 1 ? (int)u->GetUnitSupply() : 0,
                             oid, (int)ox, (int)oy, (int)dx, (int)dy,
                             flags, k <= 1 ? u->GetUnitFatigue() : 0,
                             k <= 1 ? u->GetUnitNormalRole() : (k == 4 ? (int)u->GetUnitMission() : 0),
                             par ? (unsigned)par->Id().num_ : 0u);
                    first = 0;

                    // a unit's name and class once, in the first frame it appears in ("nm")
                    if (gTlNamed.insert(u->Id().num_).second && u->GetUnitClassData())
                    {
                        _TCHAR nm[80] = "";
                        u->GetName(nm, sizeof(nm) - 1, FALSE);
                        nm[sizeof(nm) - 1] = 0;
                        names += names.empty() ? "[[" : ",[";
                        names += std::to_string((unsigned)u->Id().num_) + ",\"" + TlEscape(nm) + "\",\"" +
                                 TlEscape(u->GetUnitClassName()) + "\"]";
                    }
                }
            }

            u = GetNextUnit(&uit);
        }
    }

    TlPrintf("],\"nm\":");
    TlAppend(names.empty() ? std::string("[]") : names + "]");
    TlPrintf(",\"a\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        TeamGndActionType *ga = TeamInfo[tm] ? TeamInfo[tm]->GetGroundAction() : NULL;

        TlPrintf("%s[%d,%d,%d,%d,%d]", tm ? "," : "", ga ? (int)ga->actionType : 0,
                 ga ? (int)ga->actionTempo : 0, ga ? (int)ga->actionPoints : 0,
                 TeamInfo[tm] ? (int)TeamInfo[tm]->GetInitiative() : 0,
                 ga ? (int)(ga->actionObjective.num_ & 0xFFFF) : 0);
    }

    TlPrintf("],\"ad\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        AirTaskingManagerClass *atm = TeamInfo[tm] ? TeamInfo[tm]->atm : NULL;
        int pkgs = 0, ab = 0, abLow = 0, abSum = 0;

        if (atm && atm->packageList)
        {
            VuListIterator pit(atm->packageList);

            for (Unit pk = GetFirstUnit(&pit); pk; pk = GetNextUnit(&pit))
                pkgs++;
        }

        {
            VuListIterator oit(AllObjList);
            Objective o = GetFirstObjective(&oit);

            while (o)
            {
                if (o->GetTeam() == tm && (o->GetType() == TYPE_AIRBASE || o->GetType() == TYPE_AIRSTRIP))
                {
                    ab++;
                    abSum += o->GetObjectiveStatus();

                    if (o->GetObjectiveStatus() < 50)
                        abLow++;
                }

                o = GetNextObjective(&oit);
            }
        }

        TlPrintf("%s[%d,%d,%d,%d,%d,%d,%d]", tm ? "," : "", atm ? CountList(atm->requestList) : 0,
                 atm ? atm->missionsToFill : 0, atm ? atm->missionsFilled : 0, pkgs, ab, abLow,
                 ab ? abSum / ab : 0);
    }

    // cumulative FindBestAir rejects [0..9] and BuildPackage results [10..22]
    TlPrintf("],\"af\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        TlPrintf("%s[", tm ? "," : "");

        for (int k = 0; k < 24; k++)
            TlPrintf("%s%d", k ? "," : "", gAtmDiag[tm][k]);

        TlPrintf("]");
    }

    // cumulative vehicles lost by the team, by shooter (unit.cpp gLossDiag)
    TlPrintf("],\"lo\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        TlPrintf("%s[", tm ? "," : "");

        for (int k = 0; k < 6; k++)
            TlPrintf("%s%d", k ? "," : "", gLossDiag[tm][k]);

        TlPrintf("]");
    }

    // fights since the last frame: [x km, y km, kind (0 artillery, 1 ground, 2 air, 3 naval), shooting team, shots, losses,
    // mean shooter x km, mean shooter y km], per 4 km target cell (unit.cpp gFightCells)
    {
        TlPrintf("],\"fx\":[");
        int first = 1;

        for (auto &kv : gFightCells)
        {
            const long k = kv.first;
            const FightCell &c = kv.second;
            TlPrintf("%s[%ld,%ld,%ld,%ld,%d,%d,%ld,%ld]", first ? "" : ",", ((k >> 20) & 0xFFF) * 4 + 2, ((k >> 8) & 0xFFF) * 4 + 2,
                     (k >> 4) & 15, k & 15, c.shots, c.losses, c.n ? c.sx / c.n : 0, c.n ? c.sy / c.n : 0);
            first = 0;
        }

        gFightCells.clear();
    }

    TlPrintf("],\"ev\":[");

    for (int i = 1, f = 0; i < CE_Events && i < 64; i++)
        if (CampEvents && CampEvents[i] && CampEvents[i]->HasFired())
            TlPrintf("%s%d", f++ ? "," : "", i);

    TlPrintf("],\"st\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
    {
        TeamStatusType *cs = TeamInfo[tm] ? TeamInfo[tm]->GetCurrentStats() : NULL;
        TlPrintf("%s[%d,%d,%d]", tm ? "," : "", cs ? (int)cs->supplyLevel : 0, cs ? (int)cs->aircraft : 0,
                 cs ? (int)cs->groundVehs : 0);
    }

    TlPrintf("],\"s\":[");

    for (int tm = 0; tm < NUM_TEAMS; tm++)
        TlPrintf("%s[%ld,%ld,%ld,%ld,%d]", tm ? "," : "", sum[tm][0],
                sum[tm][1], sum[tm][2], sum[tm][3], objsOwned[tm]);

    // "sp": the supply chain per team (see SupplyFrame).
    TlPrintf("],\"sp\":[");
    SupplyFrame();

    TlPrintf("]}\n");
    TlFlush();
    LeaveCriticalSection(&gVuLock);
}


// ---------------------------------------------------------------------------
// Experiment knobs: extra args of the form key=value after the positionals.
//   speed=F     scale every ground unit class's MovementSpeed
//   cost=F      scale the ground terrain cost table (foot/wheeled/tracked)
//   strip=T:P   remove P% of the vehicles of every battalion of team T
//   abheal=T     team T's airbases/airstrips are fully repaired every 10 ticks
//   airtempo=T:P ATM of team T may task at least P% of its pending mission requests each tick
//   stripair=T:P remove P% of the aircraft of every squadron of team T
//   init=T:V    set team T's initiative
//   simtogrid=0 restore the old (buggy) sim->grid rounding, for A/B runs
//   usecfg=1    load FFViper.cfg from the game dir (as the real game does) before the campaign loads
// ---------------------------------------------------------------------------
// airtempo=T:P -- every tick, make sure team T's ATM may task at least P% of the mission requests it
// has pending (the engine sets missionsToFill = requested * groundAction.actionTempo / 100).
static int gAirTempo[NUM_TEAMS];
// abheal=T -- every few ticks, repair every damaged feature of team T's airbases and airstrips.
static int gAbHeal[NUM_TEAMS];
// crashtest=N -- fault on purpose at tick N (checks the crash logger)
static int gCrashTest;
// noend=1 -- keep simulating after the engine declares the campaign over (crash hunting)
static int gNoEnd;
// startfill=PCT (default 100) -- at the start every battalion's ammo pools hold PCT % and its supply is PCT % of what the save gives
static int gStartFill = 100;

static void ApplyStartFill()
{
    extern bool g_bAmmoPools;
    extern float gAmmoDef[][2];

    if (gStartFill == 100)
        return;

    int n = 0;
    double before = 0, after = 0;
    VuListIterator it(AllUnitList);

    for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
    {
        const int id = u->GetCampID();

        if (!u->IsBattalion() || u->IsDead() || id < 0 || id >= MAX_CAMP_ENTITIES)
            continue;

        if (g_bAmmoPools)
            gAmmoDef[id][0] = gAmmoDef[id][1] = (float)(100 - gStartFill);

        before += u->GetUnitSupply();
        u->SetUnitSupply(u->GetUnitSupply() * gStartFill / 100);
        after += u->GetUnitSupply();
        n++;
    }

    printf("STARTFILL %d%%: %d battalions, pools %s, mean supply %.1f -> %.1f\n", gStartFill, n, g_bAmmoPools ? "set" : "off (ammopools=0)",
           n ? before / n : 0.0, n ? after / n : 0.0);
}

// RUNOUT (scan every hour, print every 24 h): per team and unit class (Name in the .UCD), for every battalion ever seen: the first hour
// its missile / shell pool was empty and its supply fell below 50 (no offensive orders), to 30 or less, to 10 or less. A battalion
// that dies keeps what it reached. "now" columns count living battalions only.
static struct RunOutRec
{
    VU_ID vid;
    unsigned char team;
    char cls[24];
    bool pool[2], alive;
    short first[5]; // hour + 1, 0 = never: missile empty, shell empty, supply < 50, <= 30, <= 10
    float left[2];
    int supply;
} gRunOut[MAX_CAMP_ENTITIES];

// FIRECOST (scan every hour, print every 24 h): per team and unit class, per living battalion over the last 24 h: hours engaged,
// salvos at ground and at aircraft, rounds and lbs fired and what share of the battalion's carried load (every weapon listed for
// its vehicles, times the vehicles it has) that is, and the supply % it was charged for firing.
static float gFireCap[MAX_CAMP_ENTITIES], gFireMov[MAX_CAMP_ENTITIES]; // hours on capture orders / moving
static float gFireContact[MAX_CAMP_ENTITIES], gFirePrev[MAX_CAMP_ENTITIES][16];

static void FireCostScan(int hour)
{
    extern float gFireAcct[][16];
    static VU_ID ids[MAX_CAMP_ENTITIES];

    struct Row { int n; double contact, gs, as, rounds, lbs, carR, carL, sup, dc, dce, dcf, pk, pin, plost, pkm, anyin, miss, nkm, nn, cap, mov; };
    std::map<std::string, Row> rows[8];
    const bool print = hour > 0 && hour % 24 == 0;

    // FIREMAX (hour 0 only): the upper bound -- one full salvo at a tank target 1 km away (stock weapon choice, default damage
    // modifiers) at full supply and full pools, as CollectWeapons would size and charge it, on every combat check of a day
    // (FIRECOST counts 720). Per team and class: vehicles, rounds per salvo, supply % per salvo and hours of continuous fire to 0%,
    // pooled rounds per salvo against the pool and minutes to empty it.
    if (hour == 0)
    {
        extern int g_nSupplyUseMult;
        float AmmoPoolRounds(UnitClass * u, int p);
        int AmmoPoolOf(int wid);
        struct Mx { int n; double veh, rounds, cost, pool[2], load[2], over255; };
        std::map<std::string, Mx> mx[8];
        VuListIterator mit(AllUnitList);

        for (Unit u = GetFirstUnit(&mit); u; u = GetNextUnit(&mit))
        {
            UnitClassDataType *uc = u->GetUnitClassData();

            if (!u->IsBattalion() || u->IsDead() || !uc)
                continue;

            double rounds = 0, total = 0, pr[2] = {0, 0};
            bool over = false;

            for (int i = 0; i < VEHICLE_GROUPS_PER_UNIT; i++)
            {
                VehicleClassDataType *vc = uc->VehicleType[i] ? GetVehicleClassData(uc->VehicleType[i]) : NULL;

                if (!vc)
                    continue;

                for (int h = 0; h < HARDPOINT_MAX; h++)
                    if (vc->Weapons[h] < 255)
                        total += vc->Weapons[h];

                const int k = u->GetNumVehicles(i);
                int hp = 0;
                const int bw = k > 0 ? u->GetBestVehicleWeapon(i, DefaultDamageMods, Tracked, 1, &hp) : 0;

                if (bw <= 0)
                    continue;

                const double r = (double)k * GetWeaponFireRate(bw);
                rounds += r, over |= r > 255;
                const int p = AmmoPoolOf(bw);

                if (p >= 0)
                    pr[p] += r;
            }

            Mx &m = mx[u->GetTeam() % 8][uc->Name];

            if (!m.n)
                memset(&m, 0, sizeof(m));

            m.n++, m.veh += u->GetTotalVehicles(), m.rounds += rounds, m.over255 += over;
            m.cost += total > 0 ? 100.0 * rounds / total * g_nSupplyUseMult : 0.0;

            for (int p = 0; p < 2; p++)
                m.pool[p] += pr[p], m.load[p] += AmmoPoolRounds(u, p);
        }

        for (int t = 1; t < 8; t++)
            for (auto &kv : mx[t])
            {
                const Mx &m = kv.second;
                const double n = m.n, c = m.cost / n;
                printf("FIREMAX team %d %-20s battalions %3d, vehicles %5.1f | full salvo %6.1f rounds, supply %6.2f%% per salvo -> 0%% after %5.1f h "
                       "of fire on every check (%5.0f%% a day) | missiles %5.1f per salvo of %6.1f (%4.0f min to empty) | shells %6.1f per salvo of %7.1f (%4.0f min to empty) | salvo over 255: %.0f\n",
                       t, kv.first.c_str(), m.n, m.veh / n, m.rounds / n, c, c > 0 ? 100.0 / c * 2.0 / 60.0 : 0.0, c * 720.0,
                       m.pool[0] / n, m.load[0] / n, m.pool[0] > 0 ? m.load[0] / m.pool[0] * 2.0 : 0.0,
                       m.pool[1] / n, m.load[1] / n, m.pool[1] > 0 ? m.load[1] / m.pool[1] * 2.0 : 0.0, m.over255);
            }

        fflush(stdout);
    }

    VuListIterator it(AllUnitList);

    for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
    {
        const int id = u->GetCampID();
        UnitClassDataType *uc = u->GetUnitClassData();

        if (!u->IsBattalion() || u->IsDead() || id < 0 || id >= MAX_CAMP_ENTITIES || !uc)
            continue;

        if (!(ids[id] == u->Id()))
        {
            ids[id] = u->Id(), gFireContact[id] = 0;

            for (int k = 0; k < 16; k++)
                gFirePrev[id][k] = gFireAcct[id][k];
        }

        if (u->Engaged())
            gFireContact[id] += 1.0F;

        if (u->GetUnitOrders() == GORD_CAPTURE)
            gFireCap[id] += 1.0F;

        if (u->Moving())
            gFireMov[id] += 1.0F;

        if (!print)
            continue;

        double carR = 0, carL = 0;

        for (int i = 0; i < VEHICLE_GROUPS_PER_UNIT; i++)
        {
            const int k = u->GetNumVehicles(i);
            VehicleClassDataType *vc = k > 0 && uc->VehicleType[i] ? GetVehicleClassData(uc->VehicleType[i]) : NULL;

            for (int h = 0; vc && h < HARDPOINT_MAX; h++)
                if (vc->Weapon[h] > 0 && vc->Weapons[h] > 0 && vc->Weapons[h] < 255)
                    carR += (double)k * vc->Weapons[h], carL += (double)k * vc->Weapons[h] * WeaponDataTable[vc->Weapon[h]].Weight;
        }

        const int t = u->GetTeam() % 8;
        Row &w = rows[t][uc->Name];

        if (!w.n)
            memset(&w, 0, sizeof(w));

        w.n++, w.contact += gFireContact[id], w.carR += carR, w.carL += carL;
        w.gs += gFireAcct[id][0] - gFirePrev[id][0], w.as += gFireAcct[id][1] - gFirePrev[id][1];
        w.rounds += gFireAcct[id][2] - gFirePrev[id][2], w.lbs += gFireAcct[id][3] - gFirePrev[id][3];
        w.sup += gFireAcct[id][4] - gFirePrev[id][4];
        w.dc += gFireAcct[id][5] - gFirePrev[id][5], w.dce += gFireAcct[id][6] - gFirePrev[id][6], w.dcf += gFireAcct[id][7] - gFirePrev[id][7];
        w.pk += gFireAcct[id][8] - gFirePrev[id][8], w.pin += gFireAcct[id][9] - gFirePrev[id][9];
        w.plost += gFireAcct[id][10] - gFirePrev[id][10], w.pkm += gFireAcct[id][11] - gFirePrev[id][11];
        w.anyin += gFireAcct[id][12] - gFirePrev[id][12], w.miss += gFireAcct[id][13] - gFirePrev[id][13];
        w.nkm += gFireAcct[id][14] - gFirePrev[id][14], w.nn += gFireAcct[id][15] - gFirePrev[id][15];
        w.cap += gFireCap[id], w.mov += gFireMov[id];
        gFireCap[id] = gFireMov[id] = 0;

        gFireContact[id] = 0;

        for (int k = 0; k < 16; k++)
            gFirePrev[id][k] = gFireAcct[id][k];
    }

    if (!print)
        return;

    for (int t = 1; t < 8; t++)
        for (auto &kv : rows[t])
        {
            const Row &w = kv.second;
            const double n = w.n;
            printf("FIRECOST h=%d team %d %-20s battalions %3d | per battalion, last 24 h: engaged %4.1f h, salvos ground %5.1f air %5.1f, "
                   "rounds %7.0f (%5.2f%% of %6.0f carried), lbs %8.0f (%5.2f%% of %8.0f carried), supply charged %5.2f%% | combat checks %5.0f, with a ground target %5.0f, fought it %5.0f | target picks %5.0f, in weapon range %3.0f%%, then cleared by an air target %3.0f%%, mean %4.1f km | some enemy in range %3.0f%%, picked one out of range then %3.0f%%, nearest enemy %4.1f km | capture orders %4.1f h, moving %4.1f h\n",
                   hour, t, kv.first.c_str(), w.n, w.contact / n, w.gs / n, w.as / n, w.rounds / n, w.carR > 0 ? 100.0 * w.rounds / w.carR : 0.0,
                   w.carR / n, w.lbs / n, w.carL > 0 ? 100.0 * w.lbs / w.carL : 0.0, w.carL / n, w.sup / n, w.dc / n, w.dce / n, w.dcf / n, w.pk / n, w.pk > 0 ? 100.0 * w.pin / w.pk : 0.0, w.pk > 0 ? 100.0 * w.plost / w.pk : 0.0, w.pk > 0 ? w.pkm / w.pk : 0.0, w.pk > 0 ? 100.0 * w.anyin / w.pk : 0.0, w.pk > 0 ? 100.0 * w.miss / w.pk : 0.0, w.nn > 0 ? w.nkm / w.nn : 0.0, w.cap / n, w.mov / n);
        }

    fflush(stdout);
}

int gLinkDump = 0; // linkdump=1: OBJLINKS at hour 0

// CAPDEF (scan every hour, print every 24 h): objectives that changed owner in the last hour, per new owner: how far the old owner's
// nearest battalion (any role but air defence) was, and the new owner's nearest -- were captures fought for or walked into?
static void CapDefScan(int hour)
{
    static std::map<int, int> owner;
    static int cnt[8][7]; // per new owner: captures, defender <2 km, 2-5, 5-10, 10-20, >20, sum of defender km (x10)
    static double attKm[8];
    std::vector<Unit> bns;
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
        if (u->IsBattalion() && !u->IsDead() && u->GetUnitNormalRole() != GRO_AIRDEFENSE)
            bns.push_back(u);

    // ADPOS (hour 0 and every 24 h): per team and class of air-defence battalion: count, immobile (NoMove), orders AIRDEFENSE, km to the
    // front (DistanceToFront), within 20 km of the front, moved since the last print, and air / ground salvos in the last 24 h (FIRECOST)
    if (hour % 24 == 0)
    {
        extern float gFireAcct[][16];
        static float lastX[MAX_CAMP_ENTITIES], lastY[MAX_CAMP_ENTITIES], lastAS[MAX_CAMP_ENTITIES], lastGS[MAX_CAMP_ENTITIES];
        struct Ad { int n, still, ordAD, nearF, moved, r5, r10, r20, rbig, follow; double km, as, gs; };
        std::map<std::string, Ad> ad[8];
        VuListIterator ait(AllUnitList);

        for (Unit u = GetFirstUnit(&ait); u; u = GetNextUnit(&ait))
        {
            UnitClassDataType *uc = u->GetUnitClassData();
            const int id = u->GetCampID();

            if (!u->IsBattalion() || u->IsDead() || !uc || u->GetUnitNormalRole() != GRO_AIRDEFENSE || id < 0 || id >= MAX_CAMP_ENTITIES)
                continue;

            GridIndex x, y;
            u->GetLocation(&x, &y);
            Ad &a = ad[u->GetTeam() % 8][uc->Name];

            if (!a.n)
                memset(&a, 0, sizeof(a));

            const float f = DistanceToFront(x, y);
            a.n++, a.still += u->GetMovementType() == NoMove, a.ordAD += u->GetUnitOrders() == GORD_AIRDEFENSE;
            a.km += f, a.nearF += f <= 20.0F;
            {
                bool AdFollower(Unit u);
                const int rr = u->GetAproxWeaponRange(LowAir);
                a.r5 += rr <= 5, a.r10 += rr > 5 && rr <= 10, a.r20 += rr > 10 && rr <= 20, a.rbig += rr > 20, a.follow += AdFollower(u);
            }
            a.moved += hour > 0 && (fabs(lastX[id] - x) + fabs(lastY[id] - y)) >= 1.0F;
            a.as += gFireAcct[id][1] - lastAS[id], a.gs += gFireAcct[id][0] - lastGS[id];
            lastX[id] = x, lastY[id] = y, lastAS[id] = gFireAcct[id][1], lastGS[id] = gFireAcct[id][0];
        }

        for (int t = 1; t < 8; t++)
            for (auto &kv : ad[t])
            {
                const Ad &a = kv.second;
                printf("ADPOS h=%d team %d %-14s battalions %3d, immobile %3d, on air-defence orders %3d | km to the front %5.1f, within 20 km %3d | "
                       "moved in 24 h %3d | salvos per battalion in 24 h: air %5.1f ground %4.1f | air reach <=5 km %d, 5-10 %d, 10-20 %d, >20 %d | "
                       "following the front %d\n",
                       hour, t, kv.first.c_str(), a.n, a.still, a.ordAD, a.km / a.n, a.nearF, a.moved, a.as / a.n, a.gs / a.n, a.r5, a.r10, a.r20,
                       a.rbig, a.follow);
            }
    }

    // CLOSEPAIR (hourly, printed daily): pairs of enemy battalions (any role) within 2 km of each other -- is either engaged, does
    // either target the other, is either moving, is one of them fire support / air defence
    {
        static int cp[8]; // pairs, within 1 km, either engaged, both engaged, a targets b or b targets a, either moving, one is FS/AD, pairs where neither engaged and both manoeuvre
        static int days = 0;
        (void)days;

        for (size_t i = 0; i < bns.size(); i++)
            for (size_t j = i + 1; j < bns.size(); j++)
            {
                Unit a = bns[i], b = bns[j];

                if (GetRoE(a->GetTeam(), b->GetTeam(), ROE_GROUND_FIRE) != ROE_ALLOWED)
                    continue;

                GridIndex ax, ay, bx, by;
                a->GetLocation(&ax, &ay);
                b->GetLocation(&bx, &by);
                const float d = Distance(ax, ay, bx, by);

                if (d > 2.0F)
                    continue;

                const bool ae = a->Engaged(), be = b->Engaged();
                const bool sup = a->GetUnitNormalRole() == GRO_FIRESUPPORT || b->GetUnitNormalRole() == GRO_FIRESUPPORT;
                cp[0]++, cp[1] += d <= 1.0F, cp[2] += ae || be, cp[3] += ae && be;
                cp[4] += (a->GetTargetID() == b->Id()) || (b->GetTargetID() == a->Id());
                cp[5] += a->Moving() || b->Moving(), cp[6] += sup, cp[7] += !ae && !be && !sup;
            }

        if (hour > 0 && hour % 24 == 0)
        {
            printf("CLOSEPAIR h=%d: enemy battalion pairs within 2 km (hourly samples, 24 h) %d, within 1 km %d | either engaged %d, both %d | one targets the other %d | "
                   "either moving %d | one is artillery %d | neither engaged, no artillery %d\n",
                   hour, cp[0], cp[1], cp[2], cp[3], cp[4], cp[5], cp[6], cp[7]);
            memset(cp, 0, sizeof(cp));
        }
    }

    // OBJLINKS (hour 0, linkdump=1): the objective network -- id, x, y, owner, type, then each neighbour id and its tracked/foot cost
    {
        extern int gLinkDump;

        if (hour == 0 && gLinkDump)
        {
            VuListIterator lit(AllObjList);

            for (Objective o = GetFirstObjective(&lit); o; o = GetNextObjective(&lit))
            {
                GridIndex x, y;
                o->GetLocation(&x, &y);
                printf("OBJLINKS %d %d %d %d %d :", o->GetCampID(), (int)x, (int)y, (int)o->GetOwner(), (int)o->GetType());

                for (int n = 0; n < o->NumLinks(); n++)
                {
                    Objective nb = o->GetNeighbor(n);

                    if (nb)
                        printf(" %d/%.0f/%.0f", nb->GetCampID(), o->GetNeighborCost(n, Tracked), o->GetNeighborCost(n, Foot));
                }

                printf("\n");
            }
        }
    }

    // FRONTGAP (hours 0, 6, 12, 24, then every 24): per team, manoeuvre battalions (not fire support / air defence) by the distance
    // to the nearest enemy manoeuvre battalion -- are the armies in contact at the start (the DMZ) and later?
    if (hour == 0 || hour == 6 || hour == 12 || hour % 24 == 0)
    {
        std::vector<Unit> man;

        for (Unit u : bns)
            if (u->GetUnitNormalRole() != GRO_FIRESUPPORT && u->GetDomain() == DOMAIN_LAND)
                man.push_back(u);

        for (int t = 1; t < 8; t++)
        {
            int b[7] = {0};
            double sum = 0;

            for (Unit u : man)
            {
                if (u->GetTeam() != t)
                    continue;

                GridIndex x, y;
                u->GetLocation(&x, &y);
                float dmin = 9999.0F;

                for (Unit e : man)
                {
                    if (GetRoE(t, e->GetTeam(), ROE_GROUND_FIRE) != ROE_ALLOWED)
                        continue;

                    GridIndex ex, ey;
                    e->GetLocation(&ex, &ey);
                    const float d = Distance(x, y, ex, ey);

                    if (d < dmin)
                        dmin = d;
                }

                if (dmin > 9000.0F)
                    continue;

                b[0]++, sum += dmin;
                b[dmin < 2 ? 1 : dmin < 5 ? 2 : dmin < 10 ? 3 : dmin < 20 ? 4 : dmin < 50 ? 5 : 6]++;
            }

            if (b[0])
                printf("FRONTGAP h=%d team %d: %d manoeuvre battalions, nearest enemy one <2 km %d, 2-5 %d, 5-10 %d, 10-20 %d, 20-50 %d, >50 %d, mean %.1f km\n",
                       hour, t, b[0], b[1], b[2], b[3], b[4], b[5], b[6], sum / b[0]);
        }
    }

    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        const int id = o->GetCampID(), now = o->GetOwner();
        auto f = owner.find(id);

        if (f == owner.end())
        {
            owner[id] = now;
            continue;
        }

        const int was = f->second;
        f->second = now;

        if (was == now || hour == 0 || now < 1 || now > 7)
            continue;

        GridIndex ox, oy;
        o->GetLocation(&ox, &oy);
        float dmin = 9999.0F, amin = 9999.0F;

        for (Unit u : bns)
        {
            GridIndex x, y;
            u->GetLocation(&x, &y);
            const float d = Distance(ox, oy, x, y);

            if (u->GetTeam() == was && d < dmin)
                dmin = d;

            if (u->GetTeam() == now && d < amin)
                amin = d;
        }

        int *c = cnt[now];
        c[0]++;
        c[dmin < 2 ? 1 : dmin < 5 ? 2 : dmin < 10 ? 3 : dmin < 20 ? 4 : 5]++;
        c[6] += (int)((dmin > 200 ? 200 : dmin) * 10);
        attKm[now] += amin > 200 ? 200 : amin;
    }

    if (hour % 24 || hour == 0)
        return;

    for (int t = 1; t < 8; t++)
        if (cnt[t][0])
            printf("CAPDEF h=%d team %d: %d objectives taken in 24 h | loser's nearest battalion <2 km %d, 2-5 %d, 5-10 %d, 10-20 %d, >20 %d, mean %.1f km | "
                   "taker's nearest %.1f km\n",
                   hour, t, cnt[t][0], cnt[t][1], cnt[t][2], cnt[t][3], cnt[t][4], cnt[t][5], cnt[t][6] / 10.0 / cnt[t][0], attKm[t] / cnt[t][0]);

    memset(cnt, 0, sizeof(cnt));
    memset(attKm, 0, sizeof(attKm));

    {
        extern double gCapSect[8][3][4];
        static const char *bn[3] = {"west", "centre", "east"};

        for (int t = 2; t <= 6; t += 4)
        {
            printf("CAPSECT h=%d team %d (per 24 h; listed objectives and candidate units summed over capture cycles):", hour, t);

            for (int b = 0; b < 3; b++)
            {
                const double *c = gCapSect[t][b];
                printf(" %s: objectives %.0f (mean score %.0f), candidate units %.0f, orders given %.0f%s", bn[b], c[0], c[0] > 0 ? c[3] / c[0] : 0.0,
                       c[1], c[2], b < 2 ? " |" : "\n");
            }
        }

        memset(gCapSect, 0, sizeof(gCapSect));
    }

    {
        extern int gKeepWhy[NUM_TEAMS][8], gReCap[NUM_TEAMS][5];

        for (int t = 2; t <= 6; t += 4)
        {
            const int *k = gKeepWhy[t], *r = gReCap[t];
            printf("KEEPWHY h=%d team %d (24 h, per tasking cycle and unit): capture kept %d | dropped: no objective %d, broken %d, target now ours %d, "
                   "target no longer near the front %d, other invalid %d, stalled %d | capture -> other capture target %d: new target <10 km %d, 10-30 %d, >30 %d, mean %.0f km\n",
                   hour, t, k[0], k[1], k[2], k[3], k[4], k[5], k[6], r[0], r[1], r[2], r[3], r[0] ? (double)r[4] / r[0] : 0.0);
        }

        {
            extern int gSameHex[NUM_TEAMS][3];

            for (int t = 2; t <= 6; t += 4)
                printf("SAMEHEX h=%d team %d: steps blocked by an enemy battalion in the same cell in 24 h -- by air defence %d, artillery %d, others %d\n",
                       hour, t, gSameHex[t][0], gSameHex[t][1], gSameHex[t][2]), gSameHex[t][0] = gSameHex[t][1] = gSameHex[t][2] = 0;
        }

        {
            extern bool g_bSupportNoCapture;
            extern int gSupNoCap[NUM_TEAMS];

            if (g_bSupportNoCapture)
                for (int t = 2; t <= 6; t += 4)
                    printf("SUPNOCAP h=%d team %d: captures refused to artillery / air defence in 24 h %d\n", hour, t, gSupNoCap[t]), gSupNoCap[t] = 0;
        }

        {
            extern int g_nCaptureNextKm, gCapNext[NUM_TEAMS][2];

            if (g_nCaptureNextKm)
                for (int t = 2; t <= 6; t += 4)
                    printf("CAPNEXT h=%d team %d: attackers whose target fell given the next target nearby %d, none in reach %d (24 h)\n", hour, t, gCapNext[t][0], gCapNext[t][1]);

            memset(gCapNext, 0, sizeof(gCapNext));
        }

        memset(gKeepWhy, 0, sizeof(gKeepWhy));
        memset(gReCap, 0, sizeof(gReCap));
    }

    {
        extern int gHoldRel[NUM_TEAMS][2];
        extern int g_nHoldReleaseKm;
        extern bool g_bAttackersAttack;

        if (g_nHoldReleaseKm || g_bAttackersAttack)
            for (int t = 2; t <= 6; t += 4)
            {
                printf("HOLDREL h=%d team %d: holders released to attack in 24 h -- no enemy near %d, attack role %d\n", hour, t, gHoldRel[t][0], gHoldRel[t][1]);
                gHoldRel[t][0] = gHoldRel[t][1] = 0;
            }
    }

    {
        extern int gCapHow[8][8];

        for (int t = 2; t <= 6; t += 4)
            if (gCapHow[t][0] + gCapHow[t][1])
            {
                printf("CAPHOW h=%d team %d: objectives taken in 24 h by a unit entering %d, by the cut-off rule (no unit) %d | secondaries among them %d | Kaesong #234 taken %d (cut-off %d) | taken in passing (not the unit's objective) %d, by units on capture orders %d | Kaesong in passing %d\n",
                       hour, t, gCapHow[t][0], gCapHow[t][1], gCapHow[t][2], gCapHow[t][3], gCapHow[t][4], gCapHow[t][5], gCapHow[t][7], gCapHow[t][6]);
                memset(gCapHow[t], 0, sizeof(gCapHow[t]));
            }
    }

    {
        extern int gDetGate[8][7];

        for (int t = 2; t <= 6; t += 4)
            if (gDetGate[t][0])
            {
                printf("DETGATE h=%d team %d: battalion shots at ground targets %d, dropped because the shooter could not detect the target %d (%.0f%%), mean %.1f km, within 2 km %d | "
                       "dropped by fire support %d, by direct-fire battalions %d (mean %.1f km)\n",
                       hour, t, gDetGate[t][0], gDetGate[t][1], 100.0 * gDetGate[t][1] / gDetGate[t][0], gDetGate[t][1] ? (double)gDetGate[t][2] / gDetGate[t][1] : 0.0, gDetGate[t][3],
                       gDetGate[t][4], gDetGate[t][5], gDetGate[t][5] ? (double)gDetGate[t][6] / gDetGate[t][5] : 0.0);
                memset(gDetGate[t], 0, sizeof(gDetGate[t]));
            }
    }

    {
        extern int g_nTargetInRange, gTgtSwitch[8];

        if (g_nTargetInRange)
            for (int t = 1; t < 8; t++)
                if (gTgtSwitch[t])
                    printf("TGTRANGE h=%d team %d: %d target picks switched to an enemy in weapon range in 24 h\n", hour, t, gTgtSwitch[t]), gTgtSwitch[t] = 0;
    }

    extern int g_nZoc, gZocStops[8], gZocWhy[8][2], gZocRetarget[8];

    if (g_nZoc >= 2)
        for (int t = 1; t < 8; t++)
            if (gZocStops[t])
                printf("ZOCTGT h=%d team %d: %d stops switched the target to the enemy that stopped the unit\n", hour, t, gZocRetarget[t]), gZocRetarget[t] = 0;
    extern float gZocKm[8][2];

    if (g_nZoc)
        for (int t = 1; t < 8; t++)
            if (gZocStops[t])
            {
                printf("ZOC h=%d team %d: %d steps stopped by a zone of control in 24 h | we could shoot it %d (%.1f km), only it could shoot us %d (%.1f km)\n",
                       hour, t, gZocStops[t], gZocWhy[t][1], gZocWhy[t][1] ? gZocKm[t][1] / gZocWhy[t][1] : 0.0, gZocWhy[t][0],
                       gZocWhy[t][0] ? gZocKm[t][0] / gZocWhy[t][0] : 0.0);
                gZocStops[t] = gZocWhy[t][0] = gZocWhy[t][1] = 0, gZocKm[t][0] = gZocKm[t][1] = 0;
            }

    fflush(stdout);
}

static void RunOutScan(int hour)
{
    extern bool g_bAmmoPools;
    extern float gAmmoDef[][2];
    float AmmoPoolRounds(UnitClass * u, int p);

    for (int i = 0; i < MAX_CAMP_ENTITIES; i++)
        gRunOut[i].alive = false;

    VuListIterator it(AllUnitList);

    for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
    {
        const int id = u->GetCampID();

        if (!u->IsBattalion() || u->IsDead() || id < 0 || id >= MAX_CAMP_ENTITIES || !u->GetUnitClassData())
            continue;

        RunOutRec &r = gRunOut[id];

        if (!r.team || !(r.vid == u->Id()))
        {
            memset(&r, 0, sizeof(r));
            r.vid = u->Id();
            r.team = (unsigned char)u->GetTeam();
            snprintf(r.cls, sizeof(r.cls), "%s", u->GetUnitClassData()->Name);
        }

        r.alive = true;
        r.supply = u->GetUnitSupply();
        const short h1 = (short)(hour + 1);

        for (int p = 0; p < 2; p++)
        {
            r.pool[p] = g_bAmmoPools && AmmoPoolRounds(u, p) > 0.0F;
            r.left[p] = r.pool[p] ? 100.0F - gAmmoDef[id][p] : 0.0F;

            if (r.pool[p] && gAmmoDef[id][p] >= 100.0F && !r.first[p])
                r.first[p] = h1;
        }

        if (r.supply < 50 && !r.first[2])
            r.first[2] = h1;

        if (r.supply <= 30 && !r.first[3])
            r.first[3] = h1;

        if (r.supply <= 10 && !r.first[4])
            r.first[4] = h1;
    }

    if (hour % 24)
        return;

    for (int t = 1; t < 8; t++)
    {
        struct Row { int seen, alive, pools[2], emptyNow[2], ever[5]; double left[2], sup; };
        std::map<std::string, Row> rows;

        for (int i = 0; i < MAX_CAMP_ENTITIES; i++)
        {
            const RunOutRec &r = gRunOut[i];

            if (r.team != t)
                continue;

            Row &w = rows[r.cls];

            if (!w.seen)
                memset(&w, 0, sizeof(w));

            w.seen++;

            for (int k = 0; k < 5; k++)
                w.ever[k] += r.first[k] != 0;

            if (!r.alive)
                continue;

            w.alive++, w.sup += r.supply;

            for (int p = 0; p < 2; p++)
                if (r.pool[p])
                    w.pools[p]++, w.left[p] += r.left[p], w.emptyNow[p] += r.left[p] <= 0.0F;
        }

        for (auto &kv : rows)
        {
            const Row &w = kv.second;
            printf("RUNOUT h=%d team %d %-20s seen %3d alive %3d | missile pools %3d left %3.0f%% empty now %3d ever %3d | shell pools %3d left %3.0f%% empty now %3d ever %3d | "
                   "supply %3.0f, ever <50 %3d, <=30 %3d, <=10 %3d\n",
                   hour, t, kv.first.c_str(), w.seen, w.alive, w.pools[0], w.pools[0] ? w.left[0] / w.pools[0] : 0.0, w.emptyNow[0], w.ever[0],
                   w.pools[1], w.pools[1] ? w.left[1] / w.pools[1] : 0.0, w.emptyNow[1], w.ever[1], w.alive ? w.sup / w.alive : 0.0,
                   w.ever[2], w.ever[3], w.ever[4]);
        }
    }

    fflush(stdout);
}
// holdtest=N -- give N ROK battalions a "player" order (capture the nearest DPRK objective),
// exactly as the campaign map's waypoint drag does, and log hourly whether the AI keeps it.
static int gHoldTest;
// holdat=H -- the holdtest orders start at campaign hour H (default 1); holdchain=1 -- a held battalion whose target has fallen (or that
// the AI took back) is sent at the next nearest DPRK objective within 60 km, as a player pushing the army north would. HOLDCAP lines count
// the objectives the ordered battalions took.
static int gHoldAt = 1, gHoldChain = 0, gHoldCaptures = 0, gHoldOrders = 0;
static VU_ID gHoldIds[64];
static VU_ID gHoldObj[64];
static bool gHoldCredited[64];
extern int gPlayerOrdering;
extern bool g_bPlayerGroundHold;

static void HoldTestStart(void)
{
    VuListIterator uit(AllUnitList);
    int n = 0;

    for (Unit u = GetFirstUnit(&uit); u && n < gHoldTest && n < 64; u = GetNextUnit(&uit))
    {
        if (!u->IsBattalion() || u->GetTeam() != 2 || !u->Parent() || u->GetMovementType() == NoMove ||
            u->GetUnitNormalRole() == GRO_AIRDEFENSE || u->GetUnitNormalRole() == GRO_FIRESUPPORT)
            continue;

        GridIndex x, y, ox, oy;
        u->GetLocation(&x, &y);
        Objective best = NULL;
        float bd = 1e9f;
        VuListIterator oit(AllObjList);

        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            if (o->GetTeam() != 6)
                continue;

            o->GetLocation(&ox, &oy);
            float d = Distance(x, y, ox, oy);

            if (d < bd)
                bd = d, best = o;
        }

        if (!best || bd > (gHoldAt > 1 ? 80.0f : 40.0f))
            continue;

        gPlayerOrdering = 1;
        ((Battalion)u)->SetUnitOrders(GORD_CAPTURE, best->Id());
        gPlayerOrdering = 0;

        if (g_bPlayerGroundHold)
            u->SetPlayerHeld(1);

        gHoldIds[n] = u->Id();
        gHoldObj[n] = best->Id();
        gHoldCredited[n] = false;
        gHoldOrders++;
        printf("HOLDTEST start bn camp=%d -> capture obj %d (%.0f km) held=%d\n", (int)u->GetCampID(),
               (int)best->GetCampID(), bd, u->PlayerHeld() ? 1 : 0);
        n++;
    }
}

static void HoldTestLog(int hour)
{
    for (int i = 0; i < 64 && gHoldIds[i] != FalconNullId; i++)
    {
        Unit u = FindUnit(gHoldIds[i]);

        if (!u)
            continue;

        GridIndex x, y, ox, oy;
        u->GetLocation(&x, &y);
        Objective o = (Objective)vuDatabase->Find(gHoldObj[i]);
        o ? o->GetLocation(&ox, &oy) : (void)(ox = x, oy = y);

        if (o and o->GetTeam() == 2 and not gHoldCredited[i])
        {
            gHoldCredited[i] = true;
            gHoldCaptures++;
        }

        if (gHoldChain and u->IsBattalion() and ((o and o->GetTeam() == 2) or not u->PlayerHeld() or u->GetUnitOrders() != GORD_CAPTURE or u->GetUnitObjectiveID() != gHoldObj[i]))
        {
            Objective best = NULL;
            float bd = 1e9f;
            VuListIterator oit(AllObjList);

            for (Objective q = GetFirstObjective(&oit); q; q = GetNextObjective(&oit))
            {
                if (q->GetTeam() != 6)
                    continue;

                GridIndex qx, qy;
                q->GetLocation(&qx, &qy);
                float d = Distance(x, y, qx, qy);

                if (d < bd)
                    bd = d, best = q;
            }

            if (best and bd <= 60.0f and not u->Broken())
            {
                gPlayerOrdering = 1;
                ((Battalion)u)->SetUnitOrders(GORD_CAPTURE, best->Id());
                gPlayerOrdering = 0;

                if (g_bPlayerGroundHold)
                    u->SetPlayerHeld(1);

                gHoldObj[i] = best->Id();
                gHoldCredited[i] = false;
                gHoldOrders++;
                o = best;
            }
        }

        if ((hour % 6) != 0)
            continue;

        printf("HOLD h=%d bn=%d orders=%d keepsPlayerObj=%d held=%d dist=%.1f km objTeam=%d broken=%d\n", hour,
               (int)u->GetCampID(), (int)u->GetUnitOrders(), u->GetUnitObjectiveID() == gHoldObj[i] ? 1 : 0,
               u->PlayerHeld() ? 1 : 0, Distance(x, y, ox, oy), o ? (int)o->GetTeam() : -1,
               u->Broken() ? 1 : 0);
    }
}

// relsquad=F -- set RelSquadBonus (Falcon4.AII, stock 4.0) for this run: SupplyUnits gives squadrons lambda = min(1, airNeedShare * F)
// of the replacement pool and ground units the rest. REPLSPLIT lines (every 6 hours) show each team's air and ground vehicle
// shortfall and the lambda that results, so a team whose air losses dominate (lambda 1) can be seen starving its ground units.
extern float RelSquadBonus;
static float gRelSquad = -1.0f;

// airliftlog=1 -- one AIRLIFTLAND line per credited airlift landing: squadron, its home airbase, where it landed, the distance
static int gAirliftLog;
extern void (*gAirliftHook)(Unit, WayPoint);

static void AirliftLandLog(Unit u, WayPoint w)
{
    GridIndex lx = 0, ly = 0, hx = 0, hy = 0;
    char sq[64] = "?", hn[64] = "?", dn[64] = "?";
    w->GetWPLocation(&lx, &ly);
    Objective dest = FindNearestAirbase(lx, ly);
    Unit s = u->GetUnitSquadron();
    CampEntity home = u->GetUnitAirbase();

    if (s)
        s->GetName(sq, 60, 0);

    if (home)
        home->GetLocation(&hx, &hy), home->GetName(hn, 60, 0);

    GridIndex dx = 0, dy = 0;

    if (dest)
        dest->GetLocation(&dx, &dy), dest->GetName(dn, 60, 0);

    printf("AIRLIFTLAND h%d team %d | %s | home %s (%d,%d) -> landed %s (%d,%d) at wp (%d,%d) | %.0f km home-to-landing, %.0f km wp-to-airbase | elements %d vehicles %d | dest status %d%% team %d\n",
           (int)(Camp_GetCurrentTime() / CampaignHours), (int)u->GetTeam(), sq, hn, (int)hx, (int)hy, dn, (int)dx, (int)dy, (int)lx, (int)ly,
           home && dest ? Distance(hx, hy, dx, dy) : -1.0f, dest ? Distance(lx, ly, dx, dy) : -1.0f, (int)u->CountUnitElements(),
           (int)u->GetTotalVehicles(), dest ? (int)dest->GetObjectiveStatus() : -1, dest ? (int)dest->GetTeam() : -1);
}

// What is left of a team's economy and what it makes, per producer type, every 6 hours (PRODMIX lines): originally its own (n0),
// still its own, captured by the other side, damaged (status under 100), nearly dead (under 25), the class rate it would make undamaged
// (full), what it makes now (damage and power applied), and where the rest went: captured, damage, power.
static void ProdMixLog(int hour)
{
    extern bool g_bPowerGrid;
    static const int types[5] = {TYPE_FACTORY, TYPE_ARMYBASE, TYPE_DEPOT, TYPE_PORT, TYPE_REFINERY};
    static const char *tn[5] = {"factory", "armybase", "depot", "port", "refinery"};
    static const int teams[2] = {6, 2};

    for (int ti = 0; ti < 2; ti++)
    {
        for (int k = 0; k < 5; k++)
        {
            int n0 = 0, own = 0, cap = 0, dmg = 0, dead = 0;
            double full = 0, now = 0, lostCap = 0, lostDmg = 0, lostPow = 0;
            VuListIterator oit(AllObjList);

            for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
            {
                if (o->GetType() != types[k] || o->GetObjectiveOldown() != teams[ti])
                    continue;

                int rate = o->static_data.class_data ? o->static_data.class_data->DataRate : 0;
                n0++;
                full += rate;

                if (o->GetOwner() != teams[ti])
                {
                    cap++;
                    lostCap += rate;
                    continue;
                }

                own++;
                int st = o->GetObjectiveStatus();

                if (st < 100)
                    dmg++;

                if (st < 25)
                    dead++;

                long power = 100;

                if (g_bPowerGrid)
                {
                    GridIndex x, y;
                    o->GetLocation(&x, &y);
                    Objective po = FindNearestFriendlyPowerStation(AllObjList, teams[ti], x, y);
                    power = po ? po->GetObjectiveStatus() : 0;
                }

                double afterDmg = (double)rate * st / 100.0;
                lostDmg += rate - afterDmg;
                lostPow += afterDmg * (100 - power) / 100.0;
                now += afterDmg * power / 100.0;
            }

            printf("PRODMIX h%d team %d %-8s n0 %d own %d captured %d damaged %d dead %d | full %.0f now %.0f | lost: captured %.0f damage %.0f power %.0f\n",
                   hour, teams[ti], tn[k], n0, own, cap, dmg, dead, full, now, lostCap, lostDmg, lostPow);
        }
    }
}

static void ReplSplitLog(int hour)
{
    int air[NUM_TEAMS] = {0}, gnd[NUM_TEAMS] = {0}, nAir[NUM_TEAMS] = {0}, nGnd[NUM_TEAMS] = {0};
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        int t = u->GetTeam();

        if (t < 0 || t >= NUM_TEAMS || !(u->IsBattalion() || u->IsSquadron()))
            continue;

        int need = u->GetFullstrengthVehicles() - u->GetTotalVehicles();

        if (u->IsSquadron())
            air[t] += need, nAir[t]++;
        else
            gnd[t] += need, nGnd[t]++;
    }

    extern int gAirliftDiag[8][9];

    for (int t = 0; t < NUM_TEAMS; t++)
    {
        if (t < 8 && gAirliftDiag[t][0])
            printf("AIRLIFT h%d team %d %-6s landings %d, added supply %d fuel %d replacements %d (cumulative); flights would have brought supply %d replacements %d; refused for runway %d, credit cut by need %d; fuel offered %d\n",
                   hour, t, TeamInfo[t] ? TeamInfo[t]->name : "?", gAirliftDiag[t][0], gAirliftDiag[t][1], gAirliftDiag[t][2], gAirliftDiag[t][3],
                   gAirliftDiag[t][6], gAirliftDiag[t][7], gAirliftDiag[t][4], gAirliftDiag[t][5], gAirliftDiag[t][8]);

        extern bool g_bSupplyStocks;
        extern int gStoreDiag[NUM_TEAMS][8];
        extern void StoreStats(int team, int *count, int *stockS, int *capS, int *stockF, int *low);

        if (g_bSupplyStocks)
        {
            int sn, ss, sc, sf, sl;
            StoreStats(t, &sn, &ss, &sc, &sf, &sl);

            if (sn)
                printf("STORES h%d team %d %-6s stores %d, stock supply %d of %d fuel %d, under 25%% %d | drawn supply %d fuel %d, asked but not in stock %d, no store behind the unit %d | refilled supply %d fuel %d, stock lost %d, pool fallback %d\n",
                       hour, t, TeamInfo[t] ? TeamInfo[t]->name : "?", sn, ss, sc, sf, sl, gStoreDiag[t][0], gStoreDiag[t][1], gStoreDiag[t][2],
                       gStoreDiag[t][3], gStoreDiag[t][4], gStoreDiag[t][6], gStoreDiag[t][5], gStoreDiag[t][7]);
        }

        if (!air[t] && !gnd[t])
            continue;

        extern bool g_bReplSplitFix;
        float share = (air[t] + gnd[t]) > 0 ? (float)air[t] / (air[t] + gnd[t]) : 1.0f;
        float lambda = share * RelSquadBonus;                          // stock: capped at 1, ground then gets nothing

        if (g_bReplSplitFix)                                           // the fix: weight the need, never reach 1
        {
            float wa = RelSquadBonus * air[t];
            lambda = (wa + gnd[t]) > 0.0f ? wa / (wa + gnd[t]) : 1.0f;
        }

        if (lambda > 1.0f)
            lambda = 1.0f;

        printf("REPLSPLIT h%d team %d %-6s airNeed %d (%d sqn) groundNeed %d (%d bn) airShare %.2f RelSquadBonus %.2f lambda %.2f -> ground gets %.0f%% of its ratio\n",
               hour, t, TeamInfo[t] ? TeamInfo[t]->name : "?", air[t], nAir[t], gnd[t], nGnd[t], share, RelSquadBonus, lambda,
               100.0f * (1.0f - lambda));
    }
}

// blow=<type>:<team>[:hold] -- destroy every feature of the team's objectives of that type at the start (hold: every tick, a
// bombing campaign that is never repaired). type: factory refinery power depot port armybase bridge road railroad airbase producers all.
// team: a number, or "red" for teams 4, 5 and 6 (China and Russia fold into DPRK). Measures how much the supply chain depends on it.
struct BlowRule { int type; int team; int hold; int done; };
static BlowRule gBlow[32];
static int gBlowN;
static int gBlowLimit[32];          // blow=TYPE:TEAM:hold:N -- only N objectives (0 = all)
static std::set<int> gBlowPicked[32];
static int gBlowSkip[32];           // blowsel: skip the SKIP nearest the enemy first

static int BlowMatches(const BlowRule &r, Objective o)
{
    int t = o->GetType(), tm = o->GetTeam();

    if (r.team >= 0 ? tm != r.team : !(tm == 4 || tm == 5 || tm == 6))
        return 0;

    return r.type == TYPE_POWERPLANT ? (t == TYPE_POWERPLANT || t == TYPE_NUCLEAR) : t == r.type;
}

// blowat=HOUR: the blow rules start at that campaign hour (a strike campaign that begins on day 2 or 3, not at the start)
static int gBlowAt = 0;

static void ApplyBlow(int hour)
{
    if (hour < gBlowAt)
        return;

    for (int i = 0; i < gBlowN; i++)
    {
        BlowRule &r = gBlow[i];

        if (r.done && !r.hold)
            continue;

        // blow=TYPE:TEAM:hold:N -- a player-sized strike: only the N objectives of the type nearest the enemy, picked when the strike starts
        if (gBlowLimit[i] > 0 && !r.done)
        {
            std::vector<std::pair<float, int>> cand;
            std::vector<std::pair<GridIndex, GridIndex>> enemy, where;
            VuListIterator eit(AllObjList);

            for (Objective o = GetFirstObjective(&eit); o; o = GetNextObjective(&eit))
                if (BlowMatches(r, o))
                {
                    GridIndex x, y;
                    o->GetLocation(&x, &y);
                    cand.push_back(std::make_pair(0.0f, (int)o->GetCampID()));
                    where.push_back(std::make_pair(x, y));
                }

            VuListIterator fit(AllObjList);
            int myTeam = r.team >= 0 ? r.team : 6;

            for (Objective o = GetFirstObjective(&fit); o; o = GetNextObjective(&fit))
                if (o->GetTeam() != myTeam && GetTTRelations(myTeam, o->GetTeam()) == War && o->IsSecondary())
                {
                    GridIndex x, y;
                    o->GetLocation(&x, &y);
                    enemy.push_back(std::make_pair(x, y));
                }

            for (size_t ci = 0; ci < cand.size(); ci++)
            {
                auto &c = cand[ci];
                GridIndex x = where[ci].first, y = where[ci].second;
                float best = 1e9f;

                for (auto &e : enemy)
                    best = min(best, (float)((x - e.first) * (x - e.first) + (y - e.second) * (y - e.second)));

                c.first = best;
            }

            std::sort(cand.begin(), cand.end());

            for (int k = gBlowSkip[i]; k < (int)cand.size() && k < gBlowSkip[i] + gBlowLimit[i]; k++)
                gBlowPicked[i].insert(cand[k].second);
        }

        int n = 0, rate = 0, feats = 0;
        VuListIterator oit(AllObjList);

        for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
        {
            if (!BlowMatches(r, o))
                continue;

            if (gBlowLimit[i] > 0 && !gBlowPicked[i].count((int)o->GetCampID()))
                continue;

            for (int f = 0; f < o->GetTotalFeatures(); f++)
            {
                feats++;

                if (o->GetFeatureStatus(f) != VIS_DESTROYED)
                    o->SetFeatureStatus(f, VIS_DESTROYED);
            }

            o->ResetObjectiveStatus();
            n++;
            rate += o->GetObjectiveDataRate();
        }

        if (!r.done)
            printf("BLOW type %d team %d%s: %d objectives, %d features destroyed (data rate %d)\n", r.type, r.team, r.hold ? " (held down)" : "", n, feats, rate);

        r.done = 1;
    }
}

// objpri=NAME:VALUE[,NAME:VALUE...] -- set the campaign's target-priority sliders (TeamClass objtype_priority, 0-100) of every team that is not
// DPRK / China / Russia, every tick, as the priority screen does. NAME is the screen's slider: prod (factory, chemical, nuclear), pol (power
// plant, refinery), depot, armybase (army base, fortification), roads (road, bridge, rail terminal), airbase, airstrip, radar. A request for a
// target type at 0 is dropped; otherwise the value / 2 is the type's share of the request's priority. OBJPRI lines show the values at the start.
static int gObjPriN, gObjPriVal[16];
static char gObjPriName[16][16];

static int ObjPriTypes(const char *n, int *out)
{
    if (!strcmp(n, "prod")) { out[0] = TYPE_FACTORY; out[1] = TYPE_CHEMICAL; out[2] = TYPE_NUCLEAR; return 3; }
    if (!strcmp(n, "pol")) { out[0] = TYPE_POWERPLANT; out[1] = TYPE_REFINERY; return 2; }
    if (!strcmp(n, "depot")) { out[0] = TYPE_DEPOT; return 1; }
    if (!strcmp(n, "armybase")) { out[0] = TYPE_ARMYBASE; out[1] = TYPE_FORTIFICATION; return 2; }
    if (!strcmp(n, "roads")) { out[0] = TYPE_ROAD; out[1] = TYPE_BRIDGE; out[2] = TYPE_RAIL_TERMINAL; return 3; }
    if (!strcmp(n, "airbase")) { out[0] = TYPE_AIRBASE; return 1; }
    if (!strcmp(n, "airstrip")) { out[0] = TYPE_AIRSTRIP; return 1; }
    if (!strcmp(n, "radar")) { out[0] = TYPE_RADAR; out[1] = TYPE_COM_CONTROL; return 2; }
    return 0;
}

// prodsup= / prodrepl= / resup=: Falcon4.AII values (read at campaign load) kept at the knob's value
extern float DataRateModSup, DataRateModRepl;
extern short MIN_RESUPPLY;
static float gProdSup = -1.0F, gProdRepl = -1.0F;
static int gResup = -1;

static void ApplyAiiKnobs(void)
{
    if (gProdSup >= 0.0F)
        DataRateModSup = gProdSup;

    if (gProdRepl >= 0.0F)
        DataRateModRepl = gProdRepl;

    if (gResup > 0)
        MIN_RESUPPLY = (short)gResup;
}

static void ApplyObjPri(void)
{
    for (int i = 0; i < gObjPriN; i++)
    {
        int ty[4], n = ObjPriTypes(gObjPriName[i], ty);

        for (int t = 1; t < NUM_TEAMS; t++)
        {
            if (t == 4 || t == 5 || t == 6 || !TeamInfo[t])
                continue;

            for (int k = 0; k < n; k++)
                TeamInfo[t]->SetObjTypePriority(ty[k], (uchar)gObjPriVal[i]);
        }
    }
}

static void ObjPriLog(void)
{
    static const char *nm[] = {"prod", "pol", "depot", "armybase", "roads", "airbase", "airstrip", "radar"};

    for (int t = 1; t < NUM_TEAMS; t++)
    {
        if (!TeamInfo[t])
            continue;

        printf("OBJPRI team %d %s:", t, TeamInfo[t]->name);

        for (int k = 0; k < 8; k++)
        {
            int ty[4], n = ObjPriTypes(nm[k], ty);
            printf(" %s=%d", nm[k], n ? (int)TeamInfo[t]->GetObjTypePriority(ty[0]) : 0);
        }

        printf("\n");
    }
}

static void ApplyAbHeal(void)
{
    VuListIterator oit(AllObjList);
    Objective o = GetFirstObjective(&oit);

    while (o)
    {
        int t = o->GetTeam();

        if (t >= 0 && t < NUM_TEAMS && gAbHeal[t] &&
            (o->GetType() == TYPE_AIRBASE || o->GetType() == TYPE_AIRSTRIP) && o->GetObjectiveStatus() < 100)
            for (int f = 0; f < o->GetTotalFeatures(); f++)
                o->RepairFeature(f);

        o = GetNextObjective(&oit);
    }
}

static int CountList(ListClass *l)
{
    int n = 0;

    for (ListNode e = l ? l->GetFirstElement() : NULL; e; e = e->GetNext())
        n++;

    return n;
}

static void ApplyAirTempo(void)
{
    for (int t = 0; t < NUM_TEAMS; t++)
    {
        if (!gAirTempo[t] || !TeamInfo[t] || !TeamInfo[t]->atm)
            continue;

        AirTaskingManagerClass *atm = TeamInfo[t]->atm;
        int need = (CountList(atm->requestList) * gAirTempo[t]) / 100;

        if (atm->missionsToFill < need)
            atm->missionsToFill = need;
    }
}

extern short NumUnitEntries;
extern int g_nSimToGridFix;
extern VU_TIME SimLibElapsedTime;
extern void ReadFalcon4Config();
extern void ParseFalcon4Config(FILE *file);
extern bool g_bRealisticAttrition, g_bFireOntheMove, g_bLargeStrike;
extern int g_nNoPlayerPlay;

// newgame=1 (default when no event has fired yet) -- run the setup the UI runs when the player starts a NEW
// campaign (campjoin.cpp -> AdjustCampaignOptions): enemy experience, force-ratio company chop,
// every unit resupplied to the team's start supply level, squadrons fuelled and armed, initial
// events. Without it the save's raw unit supply (~40%) drives the China/Russia supply triggers.
//   ratio=G:A:D:N   force ratios as on the campaign setup screen (0-4, default 2:2:2:2)
//   exp=A:G         enemy air / ground experience (0 green .. 4 ace, default from player options)
extern void AdjustCampaignOptions(void);

// Squadron stores against their stores table, at load: how many squadrons hold weapon types their table
// does not stock (SupplyUnit never draws those down, so they count as a permanent surplus), active
// versus waiting in the reinforcement (inactive) list.
static void StoresAudit(const char *when)
{
    for (int pass = 0; pass < 2; pass++)
    {
        int n = 0, bad = 0;
        long off = 0;
        VuListIterator it(pass ? (VuLinkedList *)InactiveList : (VuLinkedList *)AllUnitList);

        for (Unit u = GetFirstUnit(&it); u; u = GetNextUnit(&it))
        {
            UnitClassDataType *uc = u->IsSquadron() ? u->GetUnitClassData() : NULL;

            if (!uc)
                continue;

            int types = 0;

            for (int i = 0; i < MAXIMUM_WEAPTYPES; i++)
                if (!SquadronStoresDataTable[uc->SpecialIndex].Stores[i] && ((SquadronClass *)u)->GetUnitStores(i))
                    types++, off += ((SquadronClass *)u)->GetUnitStores(i);

            n++;
            bad += types > 0;
        }

        printf("STORES %s %s: %d squadrons, %d hold weapon types not in their table (%ld shots in all)\n", when,
               pass ? "inactive (reinforcements)" : "active", n, bad, off);
    }
}

static void ApplyNewGame(int argc, char **argv, const char *savefile)
{
    // A save no campaign event has fired in yet is a campaign start (save0 and every variant built
    // from it); a mid-campaign save keeps the supply it was saved with.
    int on = 1;

    for (int i = 1; CampEvents && i < CE_Events; i++)
        if (CampEvents[i] && CampEvents[i]->HasFired())
            on = 0;

    int r[4] = {2, 2, 2, 2};

    for (int a = 7; a < argc; a++)
    {
        if (!strncmp(argv[a], "newgame=", 8))
            on = atoi(argv[a] + 8);
        else if (!strncmp(argv[a], "ratio=", 6))
            sscanf(argv[a] + 6, "%d:%d:%d:%d", &r[0], &r[1], &r[2], &r[3]);
        else if (!strncmp(argv[a], "exp=", 4))
            sscanf(argv[a] + 4, "%d:%d", &PlayerOptions.CampEnemyAirExperience,
                   &PlayerOptions.CampEnemyGroundExperience);
    }

    if (!on)
    {
        printf("KNOB newgame=0: units keep the supply stored in the save (%s)\n", savefile);
        return;
    }

    TheCampaign.GroundRatio = (short)r[0];
    TheCampaign.AirRatio = (short)r[1];
    TheCampaign.AirDefenseRatio = (short)r[2];
    TheCampaign.NavalRatio = (short)r[3];
    TheCampaign.EnemyAirExp = (uchar)PlayerOptions.CampEnemyAirExperience;
    TheCampaign.EnemyADExp = (uchar)PlayerOptions.CampEnemyGroundExperience;
    AdjustCampaignOptions();
    printf("KNOB newgame: ratios %d:%d:%d:%d, enemy exp %d:%d, units resupplied to start level\n",
           r[0], r[1], r[2], r[3], PlayerOptions.CampEnemyAirExperience,
           PlayerOptions.CampEnemyGroundExperience);
}

static void ApplyKnobs(int argc, char **argv)
{
    for (int a = 7; a < argc; a++)
    {
        char *eq = strchr(argv[a], '=');

        if (!eq)
            continue;

        *eq = 0;
        const char *key = argv[a];
        const char *val = eq + 1;

        if (!strcmp(key, "supfix"))
        {
            extern bool g_bSupplyChargeFix;
            g_bSupplyChargeFix = atoi(val) != 0;
            printf("KNOB supfix %d (refused steps cost no supply; firing keeps its fractional cost)\n", (int)g_bSupplyChargeFix);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "artgun"))
        {
            extern int g_nArtGunTrace;
            g_nArtGunTrace = atoi(val);
            printf("KNOB artgun %d (ARTGUN per-gun trace every 6 h)\n", g_nArtGunTrace);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "artfollow"))
        {
            extern bool g_bArtFollowFront;
            extern int g_nArtFollowKm;
            const int v = atoi(val);
            g_bArtFollowFront = v != 0;
            g_nArtFollowKm = v > 1 ? v : 0;
            printf("KNOB artfollow %d (guns without a brigade follow the nearest friendly attack/defence at the front, search limit %d km, 0 = none)\n", (int)g_bArtFollowFront, g_nArtFollowKm);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "offfuel"))
        {
            extern int g_nOffFuelCheat;
            g_nOffFuelCheat = atoi(val);
            printf("KNOB offfuel: an offensive sets the fuel pools (%d)\n", g_nOffFuelCheat);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "tracereq"))
        {
            extern int g_nTraceReqMin;
            g_nTraceReqMin = atoi(val);
            printf("KNOB tracereq %d min\n", g_nTraceReqMin);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "roeclamp"))
        {
            extern int g_nRoEClamp;
            g_nRoEClamp = atoi(val);
            printf("KNOB roeclamp %d (1, default: an out-of-range team stance reads as NoRelations; 0: reads past the table as before)\n", g_nRoEClamp);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "samintel"))
        {
            extern int g_nSamIntel;
            g_nSamIntel = atoi(val);
            printf("KNOB samintel %d (a SAM battalion out of missiles for %d h leaves the threat map air tasking reads)\n", g_nSamIntel, g_nSamIntel);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "artspot"))
        {
            extern int g_nArtSpot;
            g_nArtSpot = atoi(val);
            printf("KNOB artspot %d (a battalion on a support call fires without detecting the target itself)\n", g_nArtSpot);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "artsupport"))
        {
            extern int g_nArtSupport;
            g_nArtSupport = atoi(val);
            printf("KNOB artsupport %d (1: any engaged battalion's enemy calls artillery; 2: and every engaged battalion calls its own)\n", g_nArtSupport);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "prodcutfuel"))
        {
            extern bool g_bProdCutGndFuel;
            g_bProdCutGndFuel = atoi(val) != 0;
            printf("KNOB prodcutfuel %d: the cut team's ground units also lose that share of their fuel top-up\n", (int)g_bProdCutGndFuel);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "startfill"))
        {
            gStartFill = atoi(val);
            printf("KNOB startfill: battalions start with %d%% of their ammo pools and supply\n", gStartFill);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "ammopools") or !strcmp(key, "ammoweight") or !strcmp(key, "ammoload"))
        {
            extern bool g_bAmmoPools;
            extern int g_nAmmoWeight, g_nAmmoLoad;

            if (!strcmp(key, "ammopools"))
                g_bAmmoPools = atoi(val) != 0;
            else if (!strcmp(key, "ammoload"))
                g_nAmmoLoad = atoi(val);
            else
                g_nAmmoWeight = atoi(val);

            printf("KNOB ammopools %d (missiles and 75 mm+ shells counted per battalion), refill weight %d%%, load %d%%\n", (int)g_bAmmoPools, g_nAmmoWeight, g_nAmmoLoad);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "keepsup") or !strcmp(key, "keeprepl"))
        {
            extern int g_nKeepSupTeam, g_nKeepReplTeam;
            (!strcmp(key, "keepsup") ? g_nKeepSupTeam : g_nKeepReplTeam) = atoi(val);
            printf("KNOB %s: team %d's factories and ports make it as if undamaged\n", key, atoi(val));
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "noa2g"))
        {
            extern int g_nNoA2GTeams;
            g_nNoA2GTeams = 0;

            for (const char *p = val; *p;)
            {
                int t = atoi(p);

                if (t > 0 and t < NUM_TEAMS)
                    g_nNoA2GTeams |= 1 << t;

                const char *c = strchr(p, ',');

                if (!c)
                    break;

                p = c + 1;
            }

            printf("KNOB noa2g: team mask 0x%x requests no air-to-ground missions\n", g_nNoA2GTeams);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "supnocap"))
        {
            extern bool g_bSupportNoCapture;
            g_bSupportNoCapture = atoi(val) != 0;
            printf("KNOB supnocap %d: artillery and air-defence battalions do not capture objectives\n", (int)g_bSupportNoCapture);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "weapmaxalt"))
        {
            extern int g_nWeaponMaxAlt;
            g_nWeaponMaxAlt = atoi(val);
            printf("KNOB weapmaxalt %d: ground/naval weapons respect WCD MaxAlt (1=all flights, 2=except ARO_GA)\n", g_nWeaponMaxAlt);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "unitfix"))
        {
            extern bool g_bUnitLogicFixes;
            g_bUnitLogicFixes = atoi(val) != 0;
            printf("KNOB unitfix %d: UnitLogicFixes (dead slots, ChooseTactic reset, DetectVs IsUnit, bridge GetType, wp arrival)\n", (int)g_bUnitLogicFixes);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "airdetfix"))
        {
            extern bool g_bAirDetectFixes;
            g_bAirDetectFixes = atoi(val) != 0;
            printf("KNOB airdetfix %d: AirDetectFixes (CanDetect !IsEmitting, SamMapData alliance, RequestIntercept, max_salvos loop)\n", (int)g_bAirDetectFixes);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "supbugfix"))
        {
            extern bool g_bSupplyLogicFixes;
            g_bSupplyLogicFixes = atoi(val) != 0;
            printf("KNOB supbugfix %d: SupplyLogicFixes (replacement-pool deletion fix, FindNearestSupplySource owner, no ground fuel top-up)\n", (int)g_bSupplyLogicFixes);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "offsup"))
        {
            extern int g_nOffSupCheat;
            g_nOffSupCheat = atoi(val);
            printf("KNOB offsup %d: StartOffensive supply/replacement top-up (0 = off, 1 = stock)\n", g_nOffSupCheat);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "railfix"))
        {
            extern bool g_bRailFixes;
            g_bRailFixes = atoi(val) != 0;
            printf("KNOB railfix %d: RailFixes (no aircraft FuelAvail drain, allied railhead supply, s==1 truncation fix)\n", (int)g_bRailFixes);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "sepecon"))
        {
            extern bool g_bSeparatedEconomy;
            g_bSeparatedEconomy = atoi(val) != 0;
            printf("KNOB sepecon %d: SeparatedEconomy (Factories/Ports produce only; Depots gate ground supply; Army Bases gate ground replacements)\n", (int)g_bSeparatedEconomy);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "navalfix"))
        {
            extern bool g_bNavalFixes;
            g_bNavalFixes = atoi(val) != 0;
            printf("KNOB navalfix %d: NavalFixes (allied ports, NORD_STATION dock/resupply, ChooseTarget SetCombat fix, carrier XY sync & hull-kill, Aegis GCI, port damage & sea-supply blockade)\n", (int)g_bNavalFixes);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "navaltactics"))
        {
            extern int g_nNavalTactics;
            g_nNavalTactics = atoi(val);
            printf("KNOB navaltactics %d: NavalTactics (NTM Task: SAG intercept NORD_ATTACK, shore bombardment NORD_BOMBARD, carrier standoff withdrawal)\n", g_nNavalTactics);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "navalconvoys"))
        {
            extern bool g_bNavalConvoys;
            g_bNavalConvoys = atoi(val) != 0;
            printf("KNOB navalconvoys %d: NavalConvoys (rear-to-front coastal fuel & supply shipping lanes with real delivery)\n", (int)g_bNavalConvoys);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "navalconvoyrespawn"))
        {
            extern int g_nNavalConvoyRespawnH;
            g_nNavalConvoyRespawnH = atoi(val);
            printf("KNOB navalconvoyrespawn %d: NavalConvoyRespawnH (hours between spawning coastal fuel/supply convoys)\n", g_nNavalConvoyRespawnH);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "navalconvoyload"))
        {
            extern int g_nNavalConvoyLoad;
            g_nNavalConvoyLoad = atoi(val);
            printf("KNOB navalconvoyload %d: NavalConvoyLoad (fuel/supply units delivered per full convoy)\n", g_nNavalConvoyLoad);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "adfollow"))
        {
            extern int g_nAdFollowFront;
            g_nAdFollowFront = atoi(val);
            printf("KNOB adfollow %d: mobile air defence with air reach up to %d km follows the front\n", g_nAdFollowFront, g_nAdFollowFront);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "capnext"))
        {
            extern int g_nCaptureNextKm;
            g_nCaptureNextKm = atoi(val);
            printf("KNOB capnext %d: an attacker whose target fell takes the best capture target within %d km\n", g_nCaptureNextKm, g_nCaptureNextKm);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "holdrelease") || !strcmp(key, "attackers"))
        {
            extern int g_nHoldReleaseKm;
            extern bool g_bAttackersAttack;

            if (!strcmp(key, "holdrelease"))
                g_nHoldReleaseKm = atoi(val), printf("KNOB holdrelease %d: on the offensive, holders with no enemy battalion within %d km may attack\n", g_nHoldReleaseKm, g_nHoldReleaseKm);
            else
                g_bAttackersAttack = atoi(val) != 0, printf("KNOB attackers %d: on the offensive, attack-role battalions do not hold\n", (int)g_bAttackersAttack);

            *eq = '=';
            continue;
        }

        if (!strcmp(key, "teamspot"))
        {
            extern int g_nTeamSpotFire;
            g_nTeamSpotFire = atoi(val);
            printf("KNOB teamspot %d: a battalion may fire on a ground unit its side has spotted\n", g_nTeamSpotFire);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "tgtrange"))
        {
            extern int g_nTargetInRange;
            g_nTargetInRange = atoi(val);
            printf("KNOB tgtrange %d: a battalion targets an enemy in weapon range before a higher-scoring one out of range\n", g_nTargetInRange);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "linkdump"))
        {
            extern int gLinkDump;
            gLinkDump = atoi(val);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "zoc"))
        {
            extern int g_nZoc;
            g_nZoc = atoi(val);
            printf("KNOB zoc %d: a moving battalion in weapon contact with an enemy battalion stops\n", g_nZoc);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "noair"))
        {
            extern int g_nNoAirTeams;
            g_nNoAirTeams = 0;

            for (const char *p = val; *p;)
            {
                int t = atoi(p);

                if (t > 0 and t < NUM_TEAMS)
                    g_nNoAirTeams |= 1 << t;

                const char *c = strchr(p, ',');

                if (!c)
                    break;

                p = c + 1;
            }

            printf("KNOB noair: team mask 0x%x requests no air missions at all\n", g_nNoAirTeams);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "ascheck"))
        {
            extern bool g_bAsCheck;
            g_bAsCheck = atoi(val) != 0;
            printf("KNOB ascheck = %d (A* tried table checked against the stock list walk)\n", (int)g_bAsCheck);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "storepool"))
        {
            extern int g_nStorePool;
            g_nStorePool = atoi(val);
            printf("KNOB g_nStorePool = %d (percent of a store shortfall a battalion gets from the pool)\n", g_nStorePool);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "storefuel"))
        {
            extern bool g_bStoreFuel;
            g_bStoreFuel = atoi(val) != 0;
            printf("KNOB g_bStoreFuel = %d (0: depots and army bases hold supply only, no fuel)\n", (int)g_bStoreFuel);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "fueltank") or !strcmp(key, "movefuel") or !strcmp(key, "fuelslow") or !strcmp(key, "fuelfight"))
        {
            // fueltank=1 gives wheeled and tracked battalions a tank; movefuel=N burns N points of it per move event;
            // fuelslow=AT:MIN slows a unit under AT percent tank down to MIN percent speed at empty (no hard stop); fuelfight=PCT scales
            // the same shortfall into combat strength (PCT = strength lost at an empty tank)
            extern int g_nFuelTank, g_nMoveFuel, g_nFuelSlowAt, g_nFuelMinSpeed, g_nFuelFight;

            if (!strcmp(key, "fueltank"))
                g_nFuelTank = atoi(val);
            else if (!strcmp(key, "movefuel"))
                g_nMoveFuel = atoi(val), g_nFuelTank = g_nMoveFuel > 0 ? 1 : g_nFuelTank;
            else if (!strcmp(key, "fuelslow"))
            {
                g_nFuelSlowAt = atoi(val);
                const char *c = strchr(val, ':');

                if (c)
                    g_nFuelMinSpeed = atoi(c + 1);
            }
            else
                g_nFuelFight = atoi(val);

            printf("KNOB fuel tank = %d, move fuel = %d per move event; slow under %d%% tank to %d%% speed (0 = hard stop at empty); empty-tank strength loss %d%%\n",
                   g_nFuelTank, g_nMoveFuel, g_nFuelSlowAt, g_nFuelMinSpeed, g_nFuelFight);
            *eq = '=';
            continue;
        }

        if (!strcmp(key, "airdays") or !strcmp(key, "airrates") or !strcmp(key, "airaware") or !strcmp(key, "airliftfuelpct") or !strcmp(key, "airtopup"))
        {
            // cfg AirFuelDays / AirFuelRates / AirFuelAware / AirliftFuelPct as run knobs (airtopup is always on in the model, accepted for old scripts)
            extern float g_fAirFuelDays;
            extern char g_strAirFuelRates[], g_strAirliftFuelPct[];
            extern bool g_bAirFuelAware;

            if (!strcmp(key, "airdays"))
                g_fAirFuelDays = (float)atof(val);
            else if (!strcmp(key, "airrates"))
                strncpy(g_strAirFuelRates, val, 0xff);
            else if (!strcmp(key, "airaware"))
                g_bAirFuelAware = atoi(val) != 0;
            else if (!strcmp(key, "airliftfuelpct"))
                strncpy(g_strAirliftFuelPct, val, 0xff);

            printf("KNOB %s = %s (air fuel: days %.2f, rates \"%s\", aware %d, airlift fuel pct \"%s\")\n", key, val, g_fAirFuelDays, g_strAirFuelRates,
                   (int)g_bAirFuelAware, g_strAirliftFuelPct);
            *eq = '=';
            continue;
        }

        // (outside the chain below: one more else-if there hits the compiler's nesting limit, C1061)
        if (!strcmp(key, "retreatlinks"))
        {
            extern bool g_bRetreatGroundLinks;
            g_bRetreatGroundLinks = atoi(val) != 0;
            printf("KNOB g_bRetreatGroundLinks = %d\n", (int)g_bRetreatGroundLinks);
            continue;
        }

        if (!strcmp(key, "landpieces"))
        {
            extern bool g_bLandPieces;
            g_bLandPieces = atoi(val) != 0;
            printf("KNOB g_bLandPieces = %d\n", (int)g_bLandPieces);
            continue;
        }

        if (!strcmp(key, "speed"))
        {
            float f = (float)atof(val);
            int n = 0;

            for (int i = 0; i < NumUnitEntries; i++)
            {
                UnitClassDataType *uc = &UnitDataTable[i];

                if (uc->MovementType == Foot or uc->MovementType == Wheeled or
                    uc->MovementType == Tracked)
                {
                    int s = (int)(uc->MovementSpeed * f);
                    uc->MovementSpeed = (short)(s > 32000 ? 32000 : s);
                    n++;
                }
            }

            printf("KNOB speed x%.2f on %d ground unit classes\n", f, n);
        }
        else if (!strcmp(key, "cost"))
        {
            float f = (float)atof(val);

            for (int c = 0; c < COVER_TYPES; c++)
                for (int m = Foot; m <= Tracked; m++)
                    if (CostTable[c][m] < 50.0F)
                    {
                        CostTable[c][m] *= f;

                        if (CostTable[c][m] < 0.5F)
                            CostTable[c][m] = 0.5F;
                    }

            printf("KNOB terrain cost x%.2f\n", f);
        }
        else if (!strcmp(key, "strip"))
        {
            int team = atoi(val);
            const char *colon = strchr(val, ':');
            int pct = colon ? atoi(colon + 1) : 0;
            int units = 0, removed = 0;
            VuListIterator uit(AllUnitList);
            Unit u = GetFirstUnit(&uit);

            while (u)
            {
                if (u->IsBattalion() and u->GetTeam() == team)
                {
                    int n = (u->GetTotalVehicles() * pct) / 100;

                    if (n > 0)
                    {
                        u->ChangeVehicles(-n);
                        removed += n;
                    }

                    units++;
                }

                u = GetNextUnit(&uit);
            }

            printf("KNOB strip team %d by %d%%: %d battalions, %d vehicles removed\n", team, pct, units,
                   removed);
        }
        else if (!strcmp(key, "simtogrid"))
        {
            g_nSimToGridFix = atoi(val);
            printf("KNOB g_nSimToGridFix = %d\n", g_nSimToGridFix);
        }
        else if (!strcmp(key, "abheal"))
        {
            int team = atoi(val);

            if (team >= 0 && team < NUM_TEAMS)
                gAbHeal[team] = 1;

            printf("KNOB abheal team %d: airbases and airstrips repaired every 10 ticks\n", team);
        }
        else if (!strcmp(key, "replfix"))
        {
            extern bool g_bReplSplitFix;
            g_bReplSplitFix = atoi(val) != 0;
            printf("KNOB g_bReplSplitFix = %d\n", (int)g_bReplSplitFix);
        }
        else if (!strcmp(key, "airliftlog"))
        {
            gAirliftLog = atoi(val) != 0;
            gAirliftHook = gAirliftLog ? AirliftLandLog : NULL;
            printf("KNOB airliftlog = %d\n", gAirliftLog);
        }
        else if (!strcmp(key, "prodsup"))
        {
            gProdSup = (float)atof(val);
            printf("KNOB DataRateModSup = %.2f (Falcon4.AII 1.5)\n", gProdSup);
        }
        else if (!strcmp(key, "prodrepl"))
        {
            gProdRepl = (float)atof(val);
            printf("KNOB DataRateModRepl = %.2f (Falcon4.AII 1.0)\n", gProdRepl);
        }
        else if (!strcmp(key, "gndsupoff") || !strcmp(key, "gndsupdef"))
        {
            extern int g_nGndSupplyOffMin, g_nGndSupplyDefMin;
            (!strcmp(key, "gndsupoff") ? g_nGndSupplyOffMin : g_nGndSupplyDefMin) = atoi(val);
            printf("KNOB ground resupply interval %s = %d minutes (stock 20 / 180)\n", key, atoi(val));
        }
        else if (!strcmp(key, "resup"))
        {
            gResup = atoi(val);
            printf("KNOB MIN_RESUPPLY = %d minutes\n", gResup);
        }
        else if (!strcmp(key, "maxratio"))
        {
            extern float g_fMaxSupplyRatio;
            g_fMaxSupplyRatio = (float)atof(val);
            printf("KNOB MAX_SUPPLY_RATIO = %.2f (stock 0.5)\n", g_fMaxSupplyRatio);
        }
        else if (!strcmp(key, "alliedteams"))
        {
            extern char g_strAlliedCounterTeams[];
            strncpy(g_strAlliedCounterTeams, val, 255);
            g_strAlliedCounterTeams[255] = 0;
            printf("KNOB g_strAlliedCounterTeams = \"%s\"\n", g_strAlliedCounterTeams);
        }
        else if (!strcmp(key, "alliedcapture"))
        {
            extern bool g_bAlliedCapture;
            extern int g_nAlliedCounterMin, g_nAlliedCounterKm;
            int mn = 8, km = 80;
            g_bAlliedCapture = atoi(val) != 0;
            const char *c = strchr(val, ':');

            if (c)
                sscanf(c + 1, "%d:%d", &mn, &km);

            g_nAlliedCounterMin = mn;
            g_nAlliedCounterKm = km;
            printf("KNOB g_bAlliedCapture = %d (min %d battalions within %d km of the front)\n", (int)g_bAlliedCapture, mn, km);
        }
        else if (!strcmp(key, "alliedcounter"))
        {
            extern bool g_bAlliedCounterattack;
            extern int g_nAlliedCounterMin, g_nAlliedCounterKm, g_nAlliedCounterRestH;
            int mn = 8, km = 80, rest = 0;
            g_bAlliedCounterattack = atoi(val) != 0;
            const char *c = strchr(val, ':');

            if (c)
                sscanf(c + 1, "%d:%d:%d", &mn, &km, &rest);

            g_nAlliedCounterMin = mn;
            g_nAlliedCounterKm = km;
            g_nAlliedCounterRestH = rest;
            printf("KNOB g_bAlliedCounterattack = %d (min %d battalions within %d km of the front)\n", (int)g_bAlliedCounterattack, mn, km);
        }
        else if (!strcmp(key, "noprod"))
        {
            extern bool g_bStoresNoProd;
            g_bStoresNoProd = atoi(val) != 0;
            printf("KNOB g_bStoresNoProd = %d\n", (int)g_bStoresNoProd);
        }
        else if (!strcmp(key, "prodcut"))
        {
            extern int g_nProdCutTeam, g_nProdCutPct;
            sscanf(val, "%d:%d", &g_nProdCutTeam, &g_nProdCutPct);
            printf("KNOB prodcut: team %d makes %d%% of its supply production\n", g_nProdCutTeam, g_nProdCutPct);
        }
        else if (!strcmp(key, "reinfhold"))
        {
            extern char g_strReinforceHold[];
            strncpy(g_strReinforceHold, val, 0xff);
            printf("KNOB ReinforceHold \"%s\" (team:event -- reinforcements wait for the event)\n", g_strReinforceHold);
        }
        else if (!strcmp(key, "reinffwd"))
        {
            extern char g_strReinforceForwardTypes[];
            strncpy(g_strReinforceForwardTypes, val, 0xff);
            printf("KNOB ReinforceForwardTypes \"%s\" (arriving squadrons of these types go to the most forward airbase)\n",
                   g_strReinforceForwardTypes);
        }
        else if (!strcmp(key, "airreinf"))
        {
            extern bool g_bAirReinforcementFix;
            g_bAirReinforcementFix = atoi(val) != 0;
            printf("KNOB g_bAirReinforcementFix = %d (arriving air squadrons get tasked; no base -> nearest carrier)\n",
                   (int)g_bAirReinforcementFix);
        }
        else if (!strcmp(key, "useteam"))
        {
            extern int g_nSupplyUseTeam, g_nSupplyUseTeamMult;
            sscanf(val, "%d:%d", &g_nSupplyUseTeam, &g_nSupplyUseTeamMult);
            printf("KNOB useteam: team %d uses %dx the supply moving and firing\n", g_nSupplyUseTeam, g_nSupplyUseTeamMult);
        }
        else if (!strcmp(key, "portcargo"))
        {
            extern int g_nPortCargoHours;
            g_nPortCargoHours = atoi(val);
            printf("KNOB g_nPortCargoHours = %d (ports produce only after a cargo ship docks)\n", g_nPortCargoHours);
        }
        else if (!strcmp(key, "usemult"))
        {
            extern int g_nSupplyUseMult;
            g_nSupplyUseMult = atoi(val);
            printf("KNOB g_nSupplyUseMult = %d\n", g_nSupplyUseMult);
        }
        else if (!strcmp(key, "storestart"))
        {
            extern int g_nStoreStartPct;
            g_nStoreStartPct = atoi(val);
            printf("KNOB g_nStoreStartPct = %d\n", g_nStoreStartPct);
        }
        else if (!strcmp(key, "startsup"))
        {
            // startsup=PCT (every battalion) or startsup=TEAM:PCT (that team's)
            int team = 0, pct = atoi(val), n = 0;
            const char *colon = strchr(val, ':');
            if (colon)
                team = atoi(val), pct = atoi(colon + 1);
            VuListIterator uit(AllUnitList);
            for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
                if (u->IsBattalion() and (team == 0 or u->GetTeam() == team)) { u->SetUnitSupply(pct); n++; }
            printf("KNOB startsup = %d on %d battalions (team %d, 0 = all)\n", pct, n, team);
        }
        else if (!strcmp(key, "stocks"))
        {
            extern bool g_bSupplyStocks;
            g_bSupplyStocks = atoi(val) != 0;
            printf("KNOB g_bSupplyStocks = %d\n", (int)g_bSupplyStocks);
        }
        else if (!strcmp(key, "storesproduce"))
        {
            extern bool g_bStoresProduce;
            g_bStoresProduce = atoi(val) != 0;
            printf("KNOB g_bStoresProduce = %d\n", (int)g_bStoresProduce);
        }
        else if (!strcmp(key, "storecap"))
        {
            extern int g_nStoreCapPct;
            g_nStoreCapPct = atoi(val);
            printf("KNOB g_nStoreCapPct = %d\n", g_nStoreCapPct);
        }
        else if (!strcmp(key, "storefill"))
        {
            extern int g_nStoreFillPct;
            g_nStoreFillPct = atoi(val);
            printf("KNOB g_nStoreFillPct = %d\n", g_nStoreFillPct);
        }
        else if (!strcmp(key, "airliftneed"))
        {
            extern bool g_bAirliftNeed;
            g_bAirliftNeed = atoi(val) != 0;
            printf("KNOB g_bAirliftNeed = %d\n", (int)g_bAirliftNeed);
        }
        else if (!strcmp(key, "airliftrunway"))
        {
            extern bool g_bAirliftRunway;
            g_bAirliftRunway = atoi(val) != 0;
            printf("KNOB g_bAirliftRunway = %d\n", (int)g_bAirliftRunway);
        }
        else if (!strcmp(key, "noairlift"))
        {
            extern int gAirliftOff;
            gAirliftOff = atoi(val) != 0;
            printf("KNOB noairlift = %d (airlift landings add no supply, fuel or replacements)\n", gAirliftOff);
        }
        else if (!strcmp(key, "relsquad"))
        {
            RelSquadBonus = (float)atof(val);
            gRelSquad = RelSquadBonus;
            printf("KNOB RelSquadBonus = %.2f (stock 4.0 in Falcon4.AII)\n", RelSquadBonus);
        }
        else if (!strcmp(key, "objpri"))
        {
            char buf[256];
            strncpy(buf, val, 255);
            buf[255] = 0;

            for (char *tok = strtok(buf, ","); tok && gObjPriN < 16; tok = strtok(NULL, ","))
            {
                char nm[16] = "";
                int v = 0, ty[4];

                if (sscanf(tok, "%15[^:]:%d", nm, &v) == 2 && ObjPriTypes(nm, ty))
                {
                    strcpy(gObjPriName[gObjPriN], nm);
                    gObjPriVal[gObjPriN++] = v;
                    printf("KNOB objpri %s = %d\n", nm, v);
                }
                else
                    printf("KNOB objpri: unknown %s\n", tok);
            }

            ObjPriLog();
        }
        else if (!strcmp(key, "starvemorale"))
        {
            extern int g_nStarveMorale, g_nStarveBreak;
            g_nStarveMorale = atoi(val);
            const char *colon = strchr(val, ':');
            if (colon)
                g_nStarveBreak = atoi(colon + 1);
            printf("KNOB starvation drains morale: %d points an hour at 0 supply, a battalion breaks under %d\n", g_nStarveMorale, g_nStarveBreak);
        }
        else if (!strcmp(key, "neutralnouse"))
        {
            extern bool g_bNeutralNoUse;
            g_bNeutralNoUse = atoi(val) != 0;
            printf("KNOB a team at war with nobody uses no battalion supply = %d\n", g_bNeutralNoUse ? 1 : 0);
        }
        else if (!strcmp(key, "det"))
        {
            // det=1: replayable seeds -- for now the ATM build budget (atmbudget=20 unless set). Same seed, two runs: identical to ~h45-65
            // (stock: part at h1). Holding the VU pump off during a step made it worse (part at h1), so it is not done.
            extern int g_nAtmBuildBudget;
            if (atoi(val) != 0 && g_nAtmBuildBudget <= 0)
                g_nAtmBuildBudget = 20;
            printf("KNOB deterministic: atmbudget %d\n", g_nAtmBuildBudget);
        }
        else if (!strcmp(key, "sxmapreach") || !strcmp(key, "sxmapship") || !strcmp(key, "sxmapair"))
        {
            extern int g_nSxMapReach, g_nSxMapShipPct, g_nSxMapAirPct;
            int *p = !strcmp(key, "sxmapreach") ? &g_nSxMapReach : !strcmp(key, "sxmapship") ? &g_nSxMapShipPct : &g_nSxMapAirPct;
            *p = atoi(val);
            printf("KNOB %s = %d\n", key, *p);
        }
        else if (!strcmp(key, "sxattackuse") || !strcmp(key, "sxpocket") || !strcmp(key, "sxmap"))
        {
            // supply research round 2 (supply.cpp): offensive consumption, pockets, the supply map (sxmap implies regional stores)
            extern int g_nSxAttackUse, g_nSxPocketH, g_nSxMap;
            extern bool g_bSupplyStocks;
            int v = atoi(val);
            int *p = !strcmp(key, "sxattackuse") ? &g_nSxAttackUse : !strcmp(key, "sxpocket") ? &g_nSxPocketH : &g_nSxMap;
            *p = v;
            if (p == &g_nSxMap && v)
                g_bSupplyStocks = true;
            printf("KNOB %s = %d\n", key, v);
        }
        else if (!strcmp(key, "sxconvoys"))
        {
            extern int g_nSxConvoys;
            g_nSxConvoys = atoi(val);
            printf("KNOB sxconvoys: deliveries over %d+ links travel as real truck columns\n", g_nSxConvoys);
        }
        else if (!strcmp(key, "sxscorch") || !strcmp(key, "sxsrcmin"))
        {
            // supply.cpp: stores wrecked when lost (P% of features), and sources counting only at S% status or more
            extern int g_nSxScorch, g_nSxSrcMin;
            (!strcmp(key, "sxscorch") ? g_nSxScorch : g_nSxSrcMin) = atoi(val);
            printf("KNOB %s = %d\n", key, atoi(val));
        }
        else if (!strcmp(key, "sxposture"))
        {
            // sxposture=P[:R] (team.cpp SelectGroundAction): consolidate while more than P% of front battalions are under 50% supply,
            // resume at R% (default P - 15)
            extern int g_nSxPostureHi, g_nSxPostureLo;
            g_nSxPostureLo = -1;
            sscanf(val, "%d:%d", &g_nSxPostureHi, &g_nSxPostureLo);
            if (g_nSxPostureLo < 0)
                g_nSxPostureLo = g_nSxPostureHi - 15;
            printf("KNOB sxposture: consolidate above %d%% of front battalions starved, resume at %d%%\n", g_nSxPostureHi, g_nSxPostureLo);
        }
        else if (!strcmp(key, "sxconvoyhit"))
        {
            extern int g_nSxConvoyTeam, g_nSxConvoyHit;
            sscanf(val, "%d:%d", &g_nSxConvoyTeam, &g_nSxConvoyHit);
            printf("KNOB sxconvoyhit: team %d convoys lose %d%% per hour on the road\n", g_nSxConvoyTeam, g_nSxConvoyHit);
        }
        else if (!strcmp(key, "atmbudget"))
        {
            extern int g_nAtmBuildBudget;
            g_nAtmBuildBudget = atoi(val);
            printf("KNOB ATM builds at most %d packages per call instead of 200 ms of wall clock (0 = stock)\n", g_nAtmBuildBudget);
        }
        else if (!strcmp(key, "sxown") || !strcmp(key, "sxrear") || !strcmp(key, "sxhops") || !strcmp(key, "sxloss") || !strcmp(key, "sxrail") ||
                 !strcmp(key, "sxfront") || !strcmp(key, "sxdelay") || !strcmp(key, "sxwheeled") || !strcmp(key, "sxnocity"))
        {
            // supply research switches (supply.cpp, top of SxFindSource)
            extern int g_nSxOwn, g_nSxRearH, g_nSxHops, g_nSxLoss, g_nSxRail, g_nSxFront, g_nSxDelay, g_nSxWheeled, g_nSxNoCity;
            int v = atoi(val);
            int *p = !strcmp(key, "sxown") ? &g_nSxOwn : !strcmp(key, "sxrear") ? &g_nSxRearH : !strcmp(key, "sxhops") ? &g_nSxHops
                   : !strcmp(key, "sxloss") ? &g_nSxLoss : !strcmp(key, "sxfront") ? &g_nSxFront : !strcmp(key, "sxdelay") ? &g_nSxDelay : !strcmp(key, "sxwheeled") ? &g_nSxWheeled : !strcmp(key, "sxnocity") ? &g_nSxNoCity : &g_nSxRail;
            *p = v;
            printf("KNOB %s = %d\n", key, v);
        }
        else if (!strcmp(key, "neutralhold"))
        {
            extern bool g_bNeutralHold;
            g_bNeutralHold = atoi(val) != 0;
            printf("KNOB battalions of a team at war with nobody hold where they are = %d\n", g_bNeutralHold ? 1 : 0);
        }
        else if (!strcmp(key, "turnmode"))
        {
            extern int g_nTurnMode;
            g_nTurnMode = atoi(val);
            printf("KNOB turnmode = %d (1 spent offensives release the other side, 4 offensives shared, 8 allied strike needs fit units)\n", g_nTurnMode);
        }
        else if (!strcmp(key, "teambar"))
        {
            // teambar=T:BAR,T:BAR... -- initiative team T needs to start an offensive (overrides CounterAttackInitiative for that team)
            extern int g_nTeamOffenseBar[NUM_TEAMS];
            extern char g_strTeamOffenseBars[];
            g_strTeamOffenseBars[0] = 0; // the knob wins over a cfg TeamOffenseBars (usecfg=1)
            for (const char *p = val; *p;)
            {
                int t = 0, b = 0;
                if (sscanf(p, "%d:%d", &t, &b) == 2 && t > 0 && t < NUM_TEAMS)
                    g_nTeamOffenseBar[t] = b, printf("KNOB teambar team %d = %d\n", t, b);
                const char *c = strchr(p, ',');
                if (!c)
                    break;
                p = c + 1;
            }
        }
        else if (!strcmp(key, "chinaown"))
        {
            extern bool g_bChinaOwn;
            g_bChinaOwn = atoi(val) != 0;
            printf("KNOB China stays a team of its own when it joins = %d\n", g_bChinaOwn ? 1 : 0);
        }
        else if (!strcmp(key, "initindep") or !strcmp(key, "defendon") or !strcmp(key, "counterloss") or
                 !strcmp(key, "garblock"))
        {
            extern bool g_bInitIndependent;

            if (!strcmp(key, "initindep"))
            {
                g_bInitIndependent = atoi(val) != 0;
                printf("KNOB independent initiative per team = %d\n", g_bInitIndependent ? 1 : 0);
            }
            else if (!strcmp(key, "defendon"))
            {
                extern bool g_bDefendOccupy;
                g_bDefendOccupy = atoi(val) != 0;
                printf("KNOB defenders garrison their objective's cell = %d\n", g_bDefendOccupy ? 1 : 0);
            }
            else if (!strcmp(key, "garblock"))
            {
                extern bool g_bGarrisonBlocks;
                g_bGarrisonBlocks = atoi(val) != 0;
                printf("KNOB a garrison in the objective's cell holds it = %d\n", g_bGarrisonBlocks ? 1 : 0);
            }
            else
            {
                extern float g_fCounterLossKm;
                g_fCounterLossKm = (float)atof(val);
                printf("KNOB defenders counter-attack a lost objective within %g km\n", g_fCounterLossKm);
            }
        }
        else if (!strcmp(key, "gactlog"))
        {
            extern bool g_bGActLog;
            g_bGActLog = atoi(val) != 0;
            printf("KNOB ground-action log = %d\n", g_bGActLog ? 1 : 0);
        }
        else if (!strcmp(key, "initw"))
        {
            extern int g_nInitWG, g_nInitWA, g_nInitWL;
            sscanf(val, "%d:%d:%d", &g_nInitWG, &g_nInitWA, &g_nInitWL);
            if (g_nInitWG + g_nInitWA + g_nInitWL <= 0)
                g_nInitWG = 5, g_nInitWA = 4, g_nInitWL = 1;
            printf("KNOB initiative weights ground:air:losses = %d:%d:%d (stock 5:4:1)\n", g_nInitWG, g_nInitWA, g_nInitWL);
        }
        else if (!strcmp(key, "initsupply"))
        {
            extern bool g_bInitSupply;
            extern int g_nInitSupplyMode;
            g_bInitSupply = atoi(val) != 0;
            g_nInitSupplyMode = atoi(val);
            printf("KNOB initiative counts supply-weighted ground vehicles = %d (2 = also times the front's mean supply)\n", g_nInitSupplyMode);
        }
        else if (!strcmp(key, "strikeshock"))
        {
            extern int g_nStrikeShock, g_nStrikeShockKm;
            g_nStrikeShock = atoi(val);
            const char *colon = strchr(val, ':');
            if (colon)
                g_nStrikeShockKm = atoi(colon + 1);
            printf("KNOB strike shock: %d morale points an hour at full damage next to the unit, radius %d km\n", g_nStrikeShock, g_nStrikeShockKm);
        }
        else if (!strcmp(key, "supplyfall"))
        {
            extern bool g_bSupplyFallback;
            g_bSupplyFallback = atoi(val) != 0;
            printf("KNOB supply-aware fall-back = %d\n", g_bSupplyFallback ? 1 : 0);
        }
        else if (!strcmp(key, "blowat"))
        {
            gBlowAt = atoi(val);
            printf("KNOB blow rules start at hour %d\n", gBlowAt);
        }
        else if (!strcmp(key, "blow") || !strcmp(key, "blowlim") || !strcmp(key, "blowsel"))
        {
            char tn[32] = "", tm[16] = "", hd[16] = "";
            int lim = 0;

            // blowlim=TYPE:TEAM:N (new, 2026-10-18): held down, only the N objectives of the type nearest the enemy. blow= is unchanged.
            int skip = 0, hold1 = 1;

            if (!strcmp(key, "blowlim"))
                sscanf(val, "%31[^:]:%15[^:]:%d", tn, tm, &lim), strcpy(hd, "hold");
            // blowsel=TYPE:TEAM:SKIP:N:HOLD (new): skip the SKIP nearest the enemy, take the next N; HOLD 0 = struck once, then repairable
            else if (!strcmp(key, "blowsel"))
                sscanf(val, "%31[^:]:%15[^:]:%d:%d:%d", tn, tm, &skip, &lim, &hold1), strcpy(hd, hold1 ? "hold" : "once");
            else
                sscanf(val, "%31[^:]:%15[^:]:%15s", tn, tm, hd);
            int team = !strcmp(tm, "red") ? -1 : atoi(tm), hold = !strcmp(hd, "hold");
            static const struct { const char *n; int t; } names[] = {
                {"factory", TYPE_FACTORY}, {"refinery", TYPE_REFINERY}, {"power", TYPE_POWERPLANT}, {"depot", TYPE_DEPOT},
                {"port", TYPE_PORT}, {"armybase", TYPE_ARMYBASE}, {"bridge", TYPE_BRIDGE}, {"road", TYPE_ROAD},
                {"railroad", TYPE_RAILROAD}, {"airbase", TYPE_AIRBASE}, {"nuclear", TYPE_NUCLEAR}};
            int found = 0;
            bool prod = !strcmp(tn, "producers") || !strcmp(tn, "all");

            for (int k = 0; k < (int)(sizeof(names) / sizeof(names[0])); k++)
            {
                bool want = !strcmp(tn, names[k].n) ||
                            (!strcmp(tn, "grid") && (names[k].t == TYPE_POWERPLANT || names[k].t == TYPE_NUCLEAR)) || // what FindNearestFriendlyPowerStation takes
                            (prod && (names[k].t == TYPE_FACTORY || names[k].t == TYPE_REFINERY || names[k].t == TYPE_DEPOT ||
                                      names[k].t == TYPE_PORT || names[k].t == TYPE_ARMYBASE)) ||
                            (!strcmp(tn, "all") && names[k].t == TYPE_POWERPLANT);

                if (want && gBlowN < 32)
                {
                    gBlow[gBlowN].type = names[k].t, gBlow[gBlowN].team = team, gBlow[gBlowN].hold = hold, gBlow[gBlowN].done = 0;
                    gBlowLimit[gBlowN] = lim;
                    gBlowSkip[gBlowN] = skip;
                    gBlowN++;
                    found++;
                }
            }

            printf("KNOB blow %s team %s%s: %d rule(s)\n", tn, tm, hold ? " held down" : "", found);
        }
        else if (!strcmp(key, "airtempo"))
        {
            int team = atoi(val);
            const char *colon = strchr(val, ':');
            int pct = colon ? atoi(colon + 1) : 0;

            if (team >= 0 && team < NUM_TEAMS)
                gAirTempo[team] = pct;

            printf("KNOB airtempo team %d floor %d%% of pending requests\n", team, pct);
        }
        else if (!strcmp(key, "crashtest"))
            gCrashTest = atoi(val);
        else if (!strcmp(key, "reserves"))
        {
            extern int g_nGtmReservesPerCycle;
            g_nGtmReservesPerCycle = atoi(val);
            printf("KNOB g_nGtmReservesPerCycle = %d\n", g_nGtmReservesPerCycle);
        }
        else if (!strcmp(key, "abreloc"))
        {
            extern bool g_bEnableABRelocation;
            g_bEnableABRelocation = atoi(val) != 0;
            printf("KNOB g_bEnableABRelocation = %d\n", (int)g_bEnableABRelocation);
        }
        else if (!strcmp(key, "farthest"))
        {
            extern bool g_bGtmReserveFarthest;
            g_bGtmReserveFarthest = atoi(val) != 0;
            printf("KNOB g_bGtmReserveFarthest = %d\n", (int)g_bGtmReserveFarthest);
        }
        else if (!strcmp(key, "allylog"))
            gAllyLog = atoi(val);
        else if (!strcmp(key, "objpathcost"))
            OBJ_GROUND_PATH_MAX_COST = (short)atoi(val),
            printf("KNOB ObjGroundPathMaxCost = %d\n", (int)OBJ_GROUND_PATH_MAX_COST);
        else if (!strcmp(key, "objpathsearch"))
            OBJ_GROUND_PATH_MAX_SEARCH = (short)atoi(val),
            printf("KNOB ObjGroundPathMaxSearch = %d\n", (int)OBJ_GROUND_PATH_MAX_SEARCH);
        else if (!strcmp(key, "splitshares"))
        {
            extern bool g_bSupplySplitShares;
            g_bSupplySplitShares = atoi(val) != 0;
            printf("KNOB g_bSupplySplitShares = %d\n", (int)g_bSupplySplitShares);
        }
        else if (!strcmp(key, "nopullback"))
        {
            extern bool g_bReserveNoPullback;
            g_bReserveNoPullback = atoi(val) != 0;
            printf("KNOB g_bReserveNoPullback = %d\n", (int)g_bReserveNoPullback);
        }
        else if (!strcmp(key, "scramble"))
        {
            extern bool g_bAlertScramble;
            g_bAlertScramble = atoi(val) != 0;
            printf("KNOB g_bAlertScramble = %d\n", (int)g_bAlertScramble);
        }
        else if (!strcmp(key, "truelosses"))
        {
            extern bool g_bInitTrueLosses;
            g_bInitTrueLosses = atoi(val) != 0;
            printf("KNOB g_bInitTrueLosses = %d\n", (int)g_bInitTrueLosses);
        }
        else if (!strcmp(key, "seamask"))
        {
            extern bool g_bNavalSeaMask;
            g_bNavalSeaMask = atoi(val) != 0;
            printf("KNOB g_bNavalSeaMask = %d\n", (int)g_bNavalSeaMask);
        }
        else if (!strcmp(key, "capmaxkm"))
        {
            extern int g_nGtmCaptureMaxKm;
            g_nGtmCaptureMaxKm = atoi(val);
            printf("KNOB g_nGtmCaptureMaxKm = %d\n", g_nGtmCaptureMaxKm);
        }
        else if (!strcmp(key, "capbest"))
        {
            extern bool g_bGtmCaptureBestScore;
            g_bGtmCaptureBestScore = atoi(val) != 0;
            printf("KNOB g_bGtmCaptureBestScore = %d\n", (int)g_bGtmCaptureBestScore);
        }
        else if (!strcmp(key, "capnearest"))
        {
            extern bool g_bGtmCaptureNearest;
            g_bGtmCaptureNearest = atoi(val) != 0;
            printf("KNOB g_bGtmCaptureNearest = %d\n", (int)g_bGtmCaptureNearest);
        }
        else if (!strcmp(key, "navmove"))
        {
            extern bool g_bNavalMoveFix;
            g_bNavalMoveFix = atoi(val) != 0;
            printf("KNOB g_bNavalMoveFix = %d\n", (int)g_bNavalMoveFix);
        }
        else if (!strcmp(key, "capinit"))
        {
            extern int g_nCaptureInitiative;
            g_nCaptureInitiative = atoi(val);
            printf("KNOB g_nCaptureInitiative = %d\n", g_nCaptureInitiative);
        }
        else if (!strcmp(key, "counterinit"))
        {
            extern int g_nCounterAttackInitiative;
            g_nCounterAttackInitiative = atoi(val);
            printf("KNOB g_nCounterAttackInitiative = %d\n", g_nCounterAttackInitiative);
        }
        else if (!strcmp(key, "rail"))
        {
            extern bool g_bRailTrains;
            g_bRailTrains = atoi(val) != 0;
            printf("KNOB g_bRailTrains = %d\n", (int)g_bRailTrains);
        }
        else if (!strcmp(key, "raillines")) // comma-separated route prefixes, '_' for a space
        {
            extern char g_strRailTrainLines[];
            strncpy_s(g_strRailTrainLines, 0x100, val, _TRUNCATE);

            for (char *c = g_strRailTrainLines; *c; c++)
                if (*c == '_')
                    *c = ' ';

            printf("KNOB g_strRailTrainLines = \"%s\"\n", g_strRailTrainLines);
        }
        else if (!strcmp(key, "troops"))
        {
            extern bool g_bRailTroops;
            g_bRailTroops = atoi(val) != 0;
            printf("KNOB g_bRailTroops = %d\n", (int)g_bRailTroops);
        }
        else if (!strcmp(key, "troopsave"))
        {
            extern int g_nRailTroopSavePct;
            g_nRailTroopSavePct = atoi(val);
            printf("KNOB g_nRailTroopSavePct = %d\n", g_nRailTroopSavePct);
        }
        else if (!strcmp(key, "trooptrains"))
        {
            extern int g_nRailTroopTrains;
            g_nRailTroopTrains = atoi(val);
            printf("KNOB g_nRailTroopTrains = %d\n", g_nRailTroopTrains);
        }
        else if (!strcmp(key, "troopstand"))
        {
            extern int g_nRailTroopStandoffKm;
            g_nRailTroopStandoffKm = atoi(val);
            printf("KNOB g_nRailTroopStandoffKm = %d\n", g_nRailTroopStandoffKm);
        }
        else if (!strcmp(key, "troopmin"))
        {
            extern int g_nRailTroopMinKm;
            g_nRailTroopMinKm = atoi(val);
            printf("KNOB g_nRailTroopMinKm = %d\n", g_nRailTroopMinKm);
        }
        else if (!strcmp(key, "wave"))
        {
            extern bool g_bRailWave;
            g_bRailWave = atoi(val) != 0;
            printf("KNOB g_bRailWave = %d\n", (int)g_bRailWave);
        }
        else if (!strcmp(key, "wavetrains"))
        {
            extern int g_nRailWaveTrains;
            g_nRailWaveTrains = atoi(val);
            printf("KNOB g_nRailWaveTrains = %d\n", g_nRailWaveTrains);
        }
        else if (!strcmp(key, "wavecountries")) // e.g. 5 or 5,4
        {
            extern char g_strRailWaveCountries[];
            strncpy_s(g_strRailWaveCountries, 0x100, val, _TRUNCATE);
            printf("KNOB g_strRailWaveCountries = %s\n", g_strRailWaveCountries);
        }
        else if (!strcmp(key, "railload"))
        {
            extern int g_nRailTrainLoad;
            g_nRailTrainLoad = atoi(val);
            printf("KNOB g_nRailTrainLoad = %d\n", g_nRailTrainLoad);
        }
        else if (!strcmp(key, "railcut"))
        {
            extern int g_nRailCutTransloadH, g_nRailCutTransloadPct;
            sscanf(val, "%d:%d", &g_nRailCutTransloadH, &g_nRailCutTransloadPct);
            printf("KNOB g_nRailCutTransloadH = %d, g_nRailCutTransloadPct = %d\n", g_nRailCutTransloadH, g_nRailCutTransloadPct);
        }
        else if (!strcmp(key, "railbridgeobjs"))
        {
            extern bool g_bRailBridgeObjs;
            g_bRailBridgeObjs = atoi(val) not_eq 0;
            printf("KNOB g_bRailBridgeObjs = %d\n", g_bRailBridgeObjs ? 1 : 0);
        }
        else if (!strcmp(key, "raildetrain"))
        {
            extern int g_nRailTrackDetrainMin;
            g_nRailTrackDetrainMin = atoi(val);
            printf("KNOB g_nRailTrackDetrainMin = %d\n", g_nRailTrackDetrainMin);
        }
        else if (!strcmp(key, "towncost"))
        {
            extern float g_fEnemyTownPathCost;
            g_fEnemyTownPathCost = (float)atof(val);
            printf("KNOB g_fEnemyTownPathCost = %.1f\n", g_fEnemyTownPathCost);
        }
        else if (!strcmp(key, "reshold"))
        {
            extern bool g_bReserveHold;
            g_bReserveHold = atoi(val) != 0;
            printf("KNOB g_bReserveHold = %d\n", (int)g_bReserveHold);
        }
        else if (!strcmp(key, "partialpath"))
        {
            extern bool g_bGridPathPartial;
            g_bGridPathPartial = atoi(val) != 0;
            printf("KNOB g_bGridPathPartial = %d\n", (int)g_bGridPathPartial);
        }
        else if (!strcmp(key, "gpathmax"))
            GROUND_PATH_MAX = (short)atoi(val), printf("KNOB GroundPathMax = %d\n", (int)GROUND_PATH_MAX);
        else if (!strcmp(key, "holdtest"))
            gHoldTest = atoi(val);
        else if (!strcmp(key, "holdat"))
            gHoldAt = atoi(val) < 1 ? 1 : atoi(val);
        else if (!strcmp(key, "holdchain"))
            gHoldChain = atoi(val);
        else if (!strcmp(key, "playerhold"))
            g_bPlayerGroundHold = atoi(val) != 0, printf("KNOB g_bPlayerGroundHold = %d\n", (int)g_bPlayerGroundHold);
        else if (!strcmp(key, "noend"))
            gNoEnd = atoi(val), printf("KNOB noend: run continues past the endgame\n");
        else if (!strcmp(key, "prcwave"))
        {
            sscanf(val, "%d:%d", &gPrcWaveMin, &gPrcWaveMax);
            printf("KNOB prcwave: China arrives %d-%d km behind the front\n", gPrcWaveMin, gPrcWaveMax);
            PrcRecord();
        }
        else if (!strcmp(key, "prcoff"))
            gPrcOffHours = atoi(val), printf("KNOB prcoff: DPRK offensive for %d h after the wave\n", gPrcOffHours);
        else if (!strcmp(key, "resfix"))
        {
            extern bool g_bGtmReserveFix;
            g_bGtmReserveFix = atoi(val) != 0;
            printf("KNOB g_bGtmReserveFix = %d\n", (int)g_bGtmReserveFix);
        }
        else if (!strcmp(key, "needfix"))
        {
            extern bool g_bSupplyNeedFix;
            g_bSupplyNeedFix = atoi(val) != 0;
            printf("KNOB g_bSupplyNeedFix = %d\n", (int)g_bSupplyNeedFix);
        }
        else if (!strcmp(key, "capfront"))
        {
            extern bool g_bGtmCaptureFront;
            g_bGtmCaptureFront = atoi(val) != 0;
            printf("KNOB g_bGtmCaptureFront = %d\n", (int)g_bGtmCaptureFront);
        }
        else if (!strcmp(key, "keepcap"))
        {
            extern bool g_bGtmKeepCapture;
            g_bGtmKeepCapture = atoi(val) != 0;
            printf("KNOB g_bGtmKeepCapture = %d\n", (int)g_bGtmKeepCapture);
        }
        else if (!strcmp(key, "covermap"))
        {
            // covermap=X0:Y0:X1:Y1 -- the campaign grid's ground cover as text, north at the top:
            // ~ water, , bog, . barren/plain, b brush, f forest, F heavy forest, U urban, = road,
            // and objectives on top: N nuclear/power plant, P port, C city/town, B bridge, o other
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            sscanf(val, "%d:%d:%d:%d", &x0, &y0, &x1, &y1);
            static const char cov[] = "~,..bfFU";
            std::map<int, char> objAt;
            VuListIterator oit(AllObjList);

            for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
            {
                GridIndex ox, oy;
                o->GetLocation(&ox, &oy);
                int t = o->GetType();
                char c = (t == TYPE_NUCLEAR || t == TYPE_POWERPLANT) ? 'N' : t == TYPE_PORT ? 'P'
                         : (t == TYPE_CITY || t == TYPE_TOWN) ? 'C' : t == TYPE_BRIDGE ? 'B' : 'o';
                objAt[ox * 4096 + oy] = c;
            }

            printf("COVERMAP x %d..%d (left to right), y %d..%d (top = north)\n", x0, x1, y1, y0);

            for (int y = y1; y >= y0; y--)
            {
                std::string row;

                for (int x = x0; x <= x1; x++)
                {
                    std::map<int, char>::iterator it = objAt.find(x * 4096 + y);
                    int c = (int)GetCover(x, y);
                    row += it != objAt.end() ? it->second : GetRoad(x, y) && c ? '=' : (c >= 0 && c < 8 ? cov[c] : '?');
                }

                printf("COVERMAP %4d %s\n", y, row.c_str());
            }
        }
        else if (!strcmp(key, "objinfo"))
        {
            // objinfo=ID[,ID...] -- name, type, owner, cell and how a tracked/wheeled unit sees each cell
            // around it (movement cost, roads allowed or not; > MAX_COST = impassable)
            for (const char *p = val; p && *p; p = strchr(p, ','), p = p ? p + 1 : NULL)
            {
                Objective o = (Objective)GetEntityByCampID(atoi(p));

                if (!o)
                {
                    printf("OBJINFO %d: not found\n", atoi(p));
                    continue;
                }

                _TCHAR name[80];
                o->GetName(name, 79, FALSE);
                GridIndex x, y;
                o->GetLocation(&x, &y);
                printf("OBJINFO #%d \"%s\" type %d team %d at (%d,%d) secondary %d primary %d parent #%d\n",
                       (int)o->GetCampID(), name, (int)o->GetType(), (int)o->GetTeam(), x, y, o->IsSecondary(),
                       o->IsPrimary(), o->GetObjectiveParent() ? (int)o->GetObjectiveParent()->GetCampID() : 0);

                for (int dy = 2; dy >= -2; dy--)
                {
                    char row[512];
                    int n = sprintf(row, "OBJINFO   y=%d:", y + dy);

                    for (int dx = -2; dx <= 2; dx++)
                    {
                        float c0 = GetMovementCost(x + dx, y + dy, Tracked, 0, Here);
                        float cr = GetMovementCost(x + dx, y + dy, Tracked, PATH_ROADOK, Here);
                        n += sprintf(row + n, " [%c%c cov%d %3.0f/%3.0f]", dx == 0 && dy == 0 ? '*' : ' ',
                                     GetRoad(x + dx, y + dy) ? 'R' : ' ', (int)GetCover(x + dx, y + dy),
                                     c0 > 999 ? 999.0f : c0, cr > 999 ? 999.0f : cr);
                    }

                    printf("%s\n", row);
                }
            }
        }
        else if (!strcmp(key, "waterfix"))
        {
            extern bool g_bWaterObjectiveFix;
            g_bWaterObjectiveFix = atoi(val) != 0;
            printf("KNOB g_bWaterObjectiveFix = %d\n", (int)g_bWaterObjectiveFix);
        }
        else if (!strcmp(key, "keepstall"))
        {
            extern int g_nGtmKeepCaptureStall;
            g_nGtmKeepCaptureStall = atoi(val);
            printf("KNOB g_nGtmKeepCaptureStall = %d h\n", g_nGtmKeepCaptureStall);
        }
        else if (!strcmp(key, "capunits"))
        {
            extern int g_nGtmCaptureUnits;
            g_nGtmCaptureUnits = atoi(val);
            printf("KNOB g_nGtmCaptureUnits = %d\n", g_nGtmCaptureUnits);
        }
        else if (!strcmp(key, "exactloss"))
        {
            extern bool g_bSupplyExactLoss;
            g_bSupplyExactLoss = atoi(val) != 0;
            printf("KNOB g_bSupplyExactLoss = %d\n", (int)g_bSupplyExactLoss);
        }
        else if (!strcmp(key, "pak"))
        {
            // pak=ID:VALUE[:TEAM] -- the player's PAK slider (Priorities screen) for objective ID's PAK:
            // sets player_priority, which overrides the AI's air_priority for that team's air planning
            // (OCA target choice and every mission request's PAK term; 0 cancels missions there).
            // TEAM defaults to 2 (ROK, the player's side). Repeat the knob for several PAKs.
            int id = 0, value = 100, team = 2;
            sscanf(val, "%d:%d:%d", &id, &value, &team);
            Objective o = (Objective)GetEntityByCampID(id);
            Objective po = o ? (o->IsPrimary() ? o : o->GetObjectivePrimary()) : NULL;
            POData pd = po ? GetPOData(po) : NULL;

            if (pd && team >= 0 && team < NUM_TEAMS)
            {
                pd->player_priority[team] = (short)value;
                printf("KNOB pak: team %d PAK %d (from objective %d) player priority %d (AI air %d ground %d)\n",
                       team, (int)po->GetCampID(), id, value, (int)pd->air_priority[team],
                       (int)pd->ground_priority[team]);
            }
            else
                printf("KNOB pak: objective %d has no PAK\n", id);
        }
        else if (!strcmp(key, "tri"))
        {
            // The trigger script is picked by the scenario name stored inside the .cam, not by the
            // save's file name, so a variant save keeps reading save0.tri unless we point it here.
            // CheckTriggers re-reads the file every pass, so switching after load takes effect.
            TheCampaign.SetScenario((char *)val);
            printf("KNOB tri: triggers from %s.tri\n", val);
            {
                char p[_MAX_PATH];
                sprintf(p, "%s/%s.tri", FalconCampUserSaveDirectory, val);

                if (GetFileAttributesA(p) == INVALID_FILE_ATTRIBUTES)
                    printf("KNOB tri: WARNING %s does not exist -- no trigger will fire\n", p);
            }
        }
        else if (!strcmp(key, "hcg"))
            HitChanceGround = (float)atof(val), printf("KNOB 2DHitChanceGround = %.2f\n", HitChanceGround);
        else if (!strcmp(key, "hca"))
            HitChanceAir = (float)atof(val), printf("KNOB 2DHitChanceAir = %.2f\n", HitChanceAir);
        else if (!strcmp(key, "savecam"))
        {
            strncpy(gSaveCam, val, sizeof(gSaveCam) - 1);
            printf("KNOB savecam %s (campaign saved at the end of the run)\n", gSaveCam);
        }
        else if (!strcmp(key, "stripair"))
        {
            int team = atoi(val);
            const char *colon = strchr(val, ':');
            int pct = colon ? atoi(colon + 1) : 0;
            int units = 0, removed = 0;
            VuListIterator uit(AllUnitList);
            Unit u = GetFirstUnit(&uit);

            while (u)
            {
                if (u->IsSquadron() and u->GetTeam() == team)
                {
                    int n = (u->GetTotalVehicles() * pct) / 100;

                    if (n > 0)
                    {
                        u->ChangeVehicles(-n);
                        removed += n;
                    }

                    units++;
                }

                u = GetNextUnit(&uit);
            }

            printf("KNOB stripair team %d by %d%%: %d squadrons, %d aircraft removed\n", team, pct, units,
                   removed);
        }
        else if (!strcmp(key, "init"))
        {
            int team = atoi(val);
            const char *colon = strchr(val, ':');
            int v = colon ? atoi(colon + 1) : 0;

            if (TeamInfo[team])
                TeamInfo[team]->SetInitiative((short)v);

            printf("KNOB initiative team %d = %d\n", team, v);
        }
        else if (strcmp(key, "usecfg") and strcmp(key, "cfgfile") and strcmp(key, "newgame") and
                 strcmp(key, "ratio") and strcmp(key, "exp") and strcmp(key, "theater") and strcmp(key, "simroot") and strcmp(key, "blow") and strcmp(key, "blowlim") and strcmp(key, "blowsel") and strcmp(key, "sxconvoyhit") and strcmp(key, "sxattackuse") and strcmp(key, "sxpocket") and strcmp(key, "sxmap") and strcmp(key, "sxmapreach") and strcmp(key, "sxmapship") and strcmp(key, "sxmapair") and strcmp(key, "sxposture") and strcmp(key, "sxconvoys") and strcmp(key, "sxscorch") and strcmp(key, "sxsrcmin") and strcmp(key, "objpri") and strcmp(key, "relsquad") and strcmp(key, "replfix") and strcmp(key, "noairlift") and strcmp(key, "airliftlog") and strcmp(key, "airliftneed") and strcmp(key, "airliftrunway") and strcmp(key, "stocks") and strcmp(key, "prodsup") and strcmp(key, "prodrepl") and strcmp(key, "starvemorale") and strcmp(key, "supplyfall") and strcmp(key, "strikeshock") and strcmp(key, "initsupply") and strcmp(key, "initw") and strcmp(key, "gactlog") and strcmp(key, "neutralnouse") and strcmp(key, "turnmode") and strcmp(key, "teambar") and strcmp(key, "neutralhold") and strcmp(key, "atmbudget") and strcmp(key, "det") and strcmp(key, "dethash") and strcmp(key, "sxown") and strcmp(key, "sxrear") and strcmp(key, "sxhops") and strcmp(key, "sxloss") and strcmp(key, "sxrail") and strcmp(key, "sxfront") and strcmp(key, "sxdelay") and strcmp(key, "sxwheeled") and strcmp(key, "sxnocity") and strcmp(key, "chinaown") and strcmp(key, "initindep") and strcmp(key, "defendon") and strcmp(key, "counterloss") and strcmp(key, "garblock") and strcmp(key, "blowat") and strcmp(key, "gndsupoff") and strcmp(key, "gndsupdef") and strcmp(key, "resup") and strcmp(key, "maxratio") and strcmp(key, "alliedteams") and strcmp(key, "alliedcapture") and strcmp(key, "alliedcounter") and strcmp(key, "noprod") and strcmp(key, "usemult") and strcmp(key, "storestart") and strcmp(key, "startsup") and strcmp(key, "storesproduce") and strcmp(key, "storecap") and strcmp(key, "storefill"))
            printf("KNOB unknown '%s'", key), printf("\n");

        *eq = '=';
    }

    fflush(stdout);
}

static int PickPlayerSquadron(void)
{
    int pick = -1;

    for (int i = 0; i < TheCampaign.NumAvailSquadrons; i++)
    {
        if (TheCampaign.CampaignSquadronData[i].country == COUN_SOUTH_KOREA)
        {
            pick = i;
            break;
        }
    }

    if (pick < 0)
    {
        for (int i = 0; i < TheCampaign.NumAvailSquadrons; i++)
        {
            if (TheCampaign.CampaignSquadronData[i].country == COUN_US)
            {
                pick = i;
                break;
            }
        }
    }

    if (pick < 0 && TheCampaign.NumAvailSquadrons > 0)
        pick = 0;

    if (pick < 0)
    {
        printf("ERR: no selectable squadron\n");
        return 0;
    }

    FalconLocalSession->SetCountry(
        TheCampaign.CampaignSquadronData[pick].country);
    gPlayerSquadronId = TheCampaign.CampaignSquadronData[pick].id;
    printf("player squadron idx=%d country=%d id=%d/%d\n", pick,
           TheCampaign.CampaignSquadronData[pick].country,
           (int)gPlayerSquadronId.num_, (int)gPlayerSquadronId.creator_);
    return 1;
}

#define STEP(msg)                                                              \
    do                                                                         \
    {                                                                          \
        printf("step: %s\n", msg);                                             \
        fflush(stdout);                                                        \
    } while (0)

// A crash used to end a run with nothing but a truncated log (the ~1-in-5 0xC0000005 in long
// runs). Write the fault and a symbolised stack into the log itself (stdout). Raw Win32 only:
// the process is already damaged.
static void CrashOut(const char *s)
{
    DWORD n = 0, w = 0;

    while (s && s[n])
        n++;

    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s, n, &w, NULL);
}

static LONG __stdcall CampsimCrashFilter(EXCEPTION_POINTERS *ep)
{
    static LONG inCrash = 0;

    if (InterlockedExchange(&inCrash, 1))
        return EXCEPTION_CONTINUE_SEARCH;

    // stdout is buffered: get the lines before the fault out ahead of the report. No lock -- the
    // fault may have hit inside a printf on another thread, and fflush would wait on it forever.
    _fflush_nolock(stdout);

    char line[600];
    EXCEPTION_RECORD *er = ep->ExceptionRecord;
    wsprintfA(line, "\nCRASH at campaign min %d (day %d): code 0x%08X at %p",
              (int)(TheCampaign.CurrentTime / CampaignMinutes), (int)TheCampaign.GetCampaignDay(),
              (unsigned)er->ExceptionCode, er->ExceptionAddress);
    CrashOut(line);

    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
    {
        wsprintfA(line, " (%s %p)", er->ExceptionInformation[0] ? "write" : "read",
                  (void *)er->ExceptionInformation[1]);
        CrashOut(line);
    }

    CrashOut("\nstack:\n");
    HANDLE proc = GetCurrentProcess(), thr = GetCurrentThread();
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf = {};
    sf.AddrPC.Offset = ctx.Rip;
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp;
    sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp;
    sf.AddrStack.Mode = AddrModeFlat;
    static char symBuf[sizeof(IMAGEHLP_SYMBOL64) + 256];

    for (int guard = 0; guard < 48; guard++)
    {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, thr, &sf, &ctx, NULL, SymFunctionTableAccess64,
                         SymGetModuleBase64, NULL) || !sf.AddrPC.Offset)
            break;

        IMAGEHLP_SYMBOL64 *sym = (IMAGEHLP_SYMBOL64 *)symBuf;
        sym->SizeOfStruct = sizeof(IMAGEHLP_SYMBOL64);
        sym->MaxNameLength = 255;
        DWORD64 d64 = 0;
        DWORD d32 = 0;
        IMAGEHLP_LINE64 ln = {sizeof(IMAGEHLP_LINE64)};
        const char *name = SymGetSymFromAddr64(proc, sf.AddrPC.Offset, &d64, sym) ? sym->Name : "?";

        if (SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &d32, &ln))
            wsprintfA(line, "  %p %s  %s:%lu\n", (void *)sf.AddrPC.Offset, name, ln.FileName, ln.LineNumber);
        else
            wsprintfA(line, "  %p %s\n", (void *)sf.AddrPC.Offset, name);

        CrashOut(line);
    }

    CrashOut("CRASH END\n");
    return EXCEPTION_CONTINUE_SEARCH;
}

// theater=<.tdf path relative to the game dir>: run another theater's campaign (Israel etc.). Mirrors the
// directory half of TheaterList::SetNewTheater (theaterdef.cpp): campaign, terrain, object and misc-texture
// dirs from the .tdf, the theater's zips (ziplist.lst names, in its zipsdir) attached over the Korea sim data.
static char gTdfZips[_MAX_PATH], gTdfSimRoot[_MAX_PATH];

static int ApplyTheater(int argc, char **argv, const char *slashdir)
{
    const char *tdf = NULL;

    for (int a = 7; a < argc; a++)
        if (!strncmp(argv[a], "theater=", 8))
            tdf = argv[a] + 8;

    if (!tdf)
        return 1;

    char path[_MAX_PATH], line[1024];
    sprintf(path, "%s/%s", slashdir, tdf);
    FILE *f = fopen(path, "r");

    if (!f)
    {
        printf("ERR: theater: cannot open %s\n", path);
        return 0;
    }

    while (fgets(line, sizeof line, f))
    {
        char key[64], val[_MAX_PATH];

        if (line[0] == '#' || sscanf(line, "%63s %259[^\r\n]", key, val) != 2)
            continue;

        for (char *p = val; *p; p++)
            if (*p == '\\')
                *p = '/';

        char *dst = !_stricmp(key, "campaigndir") ? FalconCampUserSaveDirectory
                  : !_stricmp(key, "terraindir")  ? FalconTerrainDataDir
                  : !_stricmp(key, "objectdir")   ? FalconObjectDataDir
                  : !_stricmp(key, "3ddatadir")   ? Falcon3DDataDir
                  : !_stricmp(key, "misctexdir")  ? FalconMiscTexDataDir
                  : !_stricmp(key, "zipsdir")     ? gTdfZips
                  : NULL;

        if (dst)
            sprintf(dst, "%s/%s", slashdir, val);
    }

    fclose(f);
    strcpy(FalconCampaignSaveDirectory, FalconCampUserSaveDirectory);
    printf("KNOB theater %s: campaign %s terrain %s objects %s zips %s\n", tdf, FalconCampUserSaveDirectory,
           FalconTerrainDataDir, FalconObjectDataDir, gTdfZips);
    return 1;
}

// det=1: on the main thread GetTickCount / timeGetTime return a counter that advances 1 ms per call, so every wall-clock budget left in
// the engine (a VU session resend every 2 s, the player-flight lookup every 5 s, ...) runs off the call sequence rather than the
// machine's load. Other threads keep the real clock. Patched in campsim.exe's import table, which every linked library shares.
static DWORD gDetMainTid = 0;
static volatile LONG gDetClock = 1000;
static DWORD(WINAPI *gRealTick)(void) = NULL;

static DWORD WINAPI DetTickCount(void)
{
    if (GetCurrentThreadId() == gDetMainTid)
        return (DWORD)InterlockedIncrement(&gDetClock);

    return gRealTick ? gRealTick() : 0;
}

static void DetPatchClock(void)
{
    HMODULE exe = GetModuleHandle(NULL);
    BYTE *base = (BYTE *)exe;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int patched = 0;

    gDetMainTid = GetCurrentThreadId();
    gRealTick = (DWORD(WINAPI *)(void))GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetTickCount");

    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); dir.VirtualAddress && d->Name; d++)
    {
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *funcs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);

        for (; names->u1.AddressOfData; names++, funcs++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;

            const char *fn = (const char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name;

            if (strcmp(fn, "GetTickCount") && strcmp(fn, "timeGetTime"))
                continue;

            DWORD old;
            VirtualProtect(&funcs->u1.Function, sizeof(funcs->u1.Function), PAGE_READWRITE, &old);
            funcs->u1.Function = (ULONG_PTR)DetTickCount;
            VirtualProtect(&funcs->u1.Function, sizeof(funcs->u1.Function), old, &old);
            patched++;
        }
    }

    printf("DET clock: %d import(s) patched\n", patched);
}

// det=1: every C++ allocation comes back zeroed. The heap hands out blocks in a randomised order (Windows' low-fragmentation heap), so
// a read of memory the engine never initialised saw different leftovers from run to run -- campsim: 2 of 8 solo runs of one seed parted at
// minute 21 by one extra North Korean flight. Set before anything is allocated in main (static constructors run with it off).
static bool gDetZeroNew = false;
// det=1 also moves C++ allocations to a private heap made with HEAP_NO_SERIALIZE (serialised here by our own lock), on which Windows
// never turns on the low-fragmentation heap -- whose randomised placement made addresses, and so anything ordered or decided by an
// address, differ between runs of one seed. Blocks keep a header saying which heap they came from (static constructors allocate first).
static HANDLE gDetHeap = NULL;
static CRITICAL_SECTION gDetHeapLock;

struct DetHdr
{
    size_t det;
    size_t pad;
};

void *operator new(size_t n)
{
    void *p;

    if (gDetHeap)
    {
        EnterCriticalSection(&gDetHeapLock);
        DetHdr *h = (DetHdr *)HeapAlloc(gDetHeap, HEAP_NO_SERIALIZE | HEAP_ZERO_MEMORY, n + sizeof(DetHdr));
        LeaveCriticalSection(&gDetHeapLock);

        if (!h)
            throw std::bad_alloc();

        h->det = 1;
        return h + 1;
    }

    DetHdr *h = (DetHdr *)malloc(n + sizeof(DetHdr));

    if (!h)
        throw std::bad_alloc();

    h->det = 0;
    p = h + 1;

    if (gDetZeroNew)
        memset(p, 0, n);

    return p;
}

void *operator new[](size_t n)
{
    return operator new(n);
}

static void DetFree(void *p)
{
    if (!p)
        return;

    DetHdr *h = (DetHdr *)p - 1;

    if (h->det)
    {
        EnterCriticalSection(&gDetHeapLock);
        HeapFree(gDetHeap, HEAP_NO_SERIALIZE, h);
        LeaveCriticalSection(&gDetHeapLock);
    }
    else
        free(h);
}

void operator delete(void *p) noexcept
{
    DetFree(p);
}

void operator delete[](void *p) noexcept
{
    DetFree(p);
}

void operator delete(void *p, size_t) noexcept
{
    DetFree(p);
}

void operator delete[](void *p, size_t) noexcept
{
    DetFree(p);
}

static void DetHeapStart(void)
{
    InitializeCriticalSection(&gDetHeapLock);
    gDetHeap = HeapCreate(HEAP_NO_SERIALIZE, 64 << 20, 0);
}

// DEPOTREPAIR: depots and army bases that change hands -- their status when taken, and how long until the new owner has them at 100%
// (RepairObjectives). Captured supply stores are where an advance resupplies from, so this is the engine's own "sxrear".
struct DepotTrack
{
    int owner, capH, capStatus, fullH, endStatus;
};
static std::map<int, DepotTrack> gDepot;
static std::vector<std::pair<int, DepotTrack>> gDepotDone; // (capturing team, record) of stores captured and then lost again or at end

static void DepotRepairTick(int hour)
{
    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        if (o->GetType() != TYPE_DEPOT && o->GetType() != TYPE_ARMYBASE)
            continue;

        const int id = o->GetCampID(), team = o->GetTeam(), st = o->GetObjectiveStatus();
        auto it = gDepot.find(id);

        if (it == gDepot.end())
        {
            DepotTrack d = {team, -1, st, -1, st};
            gDepot[id] = d;
            continue;
        }

        DepotTrack &d = it->second;

        if (d.owner != team)
        {
            if (d.capH >= 0)
                gDepotDone.push_back(std::make_pair(d.owner, d));
            d.owner = team, d.capH = hour, d.capStatus = st, d.fullH = st >= 100 ? hour : -1;
        }
        else if (d.capH >= 0 && d.fullH < 0 && st >= 100)
            d.fullH = hour;

        d.endStatus = st;
    }
}

static void DepotRepairReport(void)
{
    for (auto &kv : gDepot)
        if (kv.second.capH >= 0)
            gDepotDone.push_back(std::make_pair(kv.second.owner, kv.second));

    for (int t : {2, 6, 5})
    {
        std::vector<int> cap, hrs;
        int n = 0, never = 0, full0 = 0;

        for (auto &p : gDepotDone)
        {
            if (p.first != t)
                continue;

            n++;
            cap.push_back(p.second.capStatus);

            if (p.second.capStatus >= 100)
                full0++;
            else if (p.second.fullH >= 0)
                hrs.push_back(p.second.fullH - p.second.capH);
            else
                never++;
        }

        std::sort(cap.begin(), cap.end());
        std::sort(hrs.begin(), hrs.end());
        printf("DEPOTREPAIR team %d: %d depots / army bases taken; status when taken median %d%%; intact when taken %d; repaired to 100%% "
               "%d (median %d h, slowest %d h); still damaged when lost again or at the end %d\n",
               t, n, cap.empty() ? 0 : cap[cap.size() / 2], full0, (int)hrs.size(), hrs.empty() ? 0 : hrs[hrs.size() / 2],
               hrs.empty() ? 0 : hrs.back(), never);
    }
}

// dethash=M: for the first M campaign minutes print DETHASH lines (units / flights / objectives / ATM lists), so two runs of one seed can be
// diffed down to the minute and the component where they part
static int gDetHashMin = 0;

static unsigned long long DetMix(unsigned long long h, unsigned long long v)
{
    return (h ^ v) * 1099511628211ULL;
}

static void DetHash(int minute)
{
    unsigned long long hu = 1469598103934665603ULL, hf = hu, ho = hu;
    unsigned long long creators = 0;
    int nu = 0, nf = 0;
    VuListIterator uit(AllUnitList);

    for (Unit u = GetFirstUnit(&uit); u; u = GetNextUnit(&uit))
    {
        GridIndex x, y;
        u->GetLocation(&x, &y);
        unsigned long long &h = u->IsFlight() ? hf : hu;
        (u->IsFlight() ? nf : nu)++;
        h = DetMix(h, u->Id().num_);
        h = DetMix(h, (unsigned long long)x * 4096 + y);
        h = DetMix(h, u->GetUnitSupply());
        h = DetMix(h, u->GetTotalVehicles());
        h = DetMix(h, u->GetUnitOrders());
        h = DetMix(h, u->GetUnitObjectiveID().num_);
        creators = DetMix(creators, u->Id().creator_.value_);
    }

    VuListIterator oit(AllObjList);

    for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
    {
        ho = DetMix(ho, o->GetCampID());
        ho = DetMix(ho, o->GetTeam());
        ho = DetMix(ho, o->GetObjectiveStatus());
    }

    int req[NUM_TEAMS] = {0}, pk[NUM_TEAMS] = {0};

    for (int t = 0; t < NUM_TEAMS; t++)
        if (TeamInfo[t] && TeamInfo[t]->atm)
        {
            req[t] = TeamInfo[t]->atm->requestList ? CountList(TeamInfo[t]->atm->requestList) : -1;
            pk[t] = TeamInfo[t]->atm->packageList ? TeamInfo[t]->atm->packageList->Count() : -1;
        }

    printf("DETHASH m=%d units %d %016llx flights %d %016llx objs %016llx creators %016llx atm req %d/%d pkg %d/%d\n", minute, nu, hu, nf, hf, ho,
           creators, req[2], req[6], pk[2], pk[6]);

    // DETREQ (dethash= runs): team 2's pending air requests, to find which one differs between builds
    if (TeamInfo[2] && TeamInfo[2]->atm && TeamInfo[2]->atm->requestList)
        for (ListNode e = TeamInfo[2]->atm->requestList->GetFirstElement(); e; e = e->GetNext())
        {
            MissionRequestClass *m = (MissionRequestClass *)e->GetUserData();

            if (m)
                printf("DETREQ m=%d mis %d ctx %d pri %d tot %lu at %d,%d req %lu tgt %lu who %d vs %d flags %x tt %d act %d\n", minute, m->mission,
                       m->context, m->priority, (unsigned long)m->tot, m->tx, m->ty, (unsigned long)m->requesterID.num_,
                       (unsigned long)m->targetID.num_, m->who, m->vs, m->flags, m->tot_type, m->action_type);
        }
}

int main(int argc, char **argv)
{
    for (int a = 1; a < argc; a++)
        if (!strcmp(argv[a], "det=1"))
            DetPatchClock(), gDetZeroNew = true, DetHeapStart();
        else if (!strncmp(argv[a], "dethash=", 8))
            gDetHashMin = atoi(argv[a] + 8);

    InitializeCriticalSection(&gVuLock);
    // Buffered: unbuffered, every printf fragment was its own WriteFile -- 20% of the run's wall
    // time (the per-hour logs print in pieces). The hourly progress line, STEP, EVENT and the
    // watchdog fflush, so a live tail lags at most one campaign hour; the crash filter flushes too.
    setvbuf(stdout, NULL, _IOFBF, 1 << 16);

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS);
    SymInitialize(GetCurrentProcess(), NULL, TRUE);
    SetUnhandledExceptionFilter(CampsimCrashFilter);
    gOrderChangeHook = CapOrderHook;
    gMoveFailHook = MoveFailHook;
    gWPFailDiag = 1;
    const char *gamedir = (argc > 1) ? argv[1] : "C:/FreeFalcon6";
    const char *savefile = (argc > 2) ? argv[2] : "save0";
    int days = (argc > 3) ? atoi(argv[3]) : 0;
    unsigned int seed = (argc > 4) ? (unsigned int)strtoul(argv[4], NULL, 0)
                                   : (unsigned int)time(NULL);

    const char *timelinePath = (argc > 5) ? argv[5] : NULL;
    int timelineEvery = (argc > 6) ? atoi(argv[6]) : 60; // campaign minutes

    if (timelineEvery < 1)
        timelineEvery = 60;

    char slashdir[_MAX_PATH];
    strncpy(slashdir, gamedir, _MAX_PATH - 1);
    slashdir[_MAX_PATH - 1] = 0;

    for (char *p = slashdir; *p; p++)
        if (*p == '\\')
            *p = '/';

    strcpy(FalconDataDirectory, slashdir);
    sprintf(FalconTerrainDataDir, "%s/terrdata/korea", slashdir);
    sprintf(FalconObjectDataDir, "%s/terrdata/objects", slashdir);
    strcpy(Falcon3DDataDir, FalconObjectDataDir);
    sprintf(FalconMiscTexDataDir, "%s/terrdata/misctex", slashdir);
    sprintf(FalconPictureDirectory, "%s/Pictures", slashdir);
    sprintf(FalconCampUserSaveDirectory, "%s/campaign/SAVE", slashdir);
    strcpy(FalconCampaignSaveDirectory, FalconCampUserSaveDirectory);

    if (!ApplyTheater(argc, argv, slashdir))
        return 1;

    SetCurrentDirectory(slashdir);
    STEP("dirs");

    CampsimSetSeed(seed);

    InitDebug(DEBUGGER_TEXT_MODE);
    STEP("debug");

    ResInit(NULL);
    ResCreatePath(FalconDataDirectory, FALSE);
    ResAddPath(FalconCampUserSaveDirectory, FALSE);
    {
        char tmp[_MAX_PATH];
        sprintf(tmp, "%s/sim", FalconDataDirectory);
        ResAddPath(tmp, TRUE);
        // simroot=<dir>: a folder holding the theater's sim/ tree (its Simdata.zip unpacked) -- an attached
        // zip is not found by the relative "sim/radar/..." opens here, the unpacked Zips/sim folder is
        for (int a = 7; a < argc; a++)
            if (!strncmp(argv[a], "simroot=", 8))
                strcpy(gTdfSimRoot, argv[a] + 8);

        // det=1 must act before the campaign thread starts (see campaign.cpp g_bCampThreadNoDispatch)
        for (int a = 7; a < argc; a++)
            if (!strcmp(argv[a], "det=1"))
            {
                extern bool g_bCampThreadNoDispatch;
                g_bCampThreadNoDispatch = true;
            }

        sprintf(tmp, "%s/Zips", FalconDataDirectory);
        ResAddPath(gTdfSimRoot[0] ? gTdfSimRoot : tmp, FALSE);

        if (gTdfZips[0])
        {
            sprintf(tmp, "%s/ziplist.lst", FalconDataDirectory);
            FILE *zl = fopen(tmp, "r");
            int n = 0;

            if (zl && !gTdfSimRoot[0] && fscanf(zl, "%d", &n) == 1)
                for (int i = 0; i < n; i++)
                {
                    char name[256], zip[_MAX_PATH];

                    if (fscanf(zl, "%*c%255s", name) != 1)
                        break;

                    sprintf(zip, "%s/%s", gTdfZips, name);
                    printf("theater zip %s -> %d\n", zip, ResAttach(FalconDataDirectory, zip, TRUE));
                }

            if (zl)
                fclose(zl);
        }
    }
    STEP("res paths");

    // usecfg=1: load FFViper.cfg exactly as the game does (campaign-relevant keys such as
    // g_bRealisticAttrition, g_bFireOntheMove, g_bLargeStrike change the war).
    for (int a = 7; a < argc; a++)
    {
        if (!strncmp(argv[a], "cfgfile=", 8))
        {
            FILE *cf = fopen(argv[a] + 8, "r");

            if (cf)
            {
                ParseFalcon4Config(cf);
                fclose(cf);
                printf("KNOB cfgfile %s: RealisticAttrition=%d FireOntheMove=%d LargeStrike=%d\n", argv[a] + 8,
                       (int)g_bRealisticAttrition, (int)g_bFireOntheMove, (int)g_bLargeStrike);
            }
            else
                printf("KNOB cfgfile: cannot open %s\n", argv[a] + 8);
        }

        if (!strcmp(argv[a], "usecfg=1"))
        {
            ReadFalcon4Config();
            printf("KNOB usecfg: RealisticAttrition=%d FireOntheMove=%d LargeStrike=%d NoPlayerPlay=%d SimToGridFix=%d\n",
                   (int)g_bRealisticAttrition, (int)g_bFireOntheMove, (int)g_bLargeStrike, g_nNoPlayerPlay,
                   g_nSimToGridFix);
        }
    }


    CampsimSetupGlobals();
    STEP("globals (comms/weather)");

    // Campaign mission planning reads terrain heights through TheMap.GetMEA.
    // The game loads the terrain DB from FalconDisplay.Setup; campsim calls
    // the device-independent half directly.
    DeviceIndependentGraphicsSetup(FalconTerrainDataDir, Falcon3DDataDir,
                                   FalconMiscTexDataDir);
    STEP("terrain setup");

    ASD = new AS_DataClass();
    STEP("ASD");

    ReadCampAIInputs("Falcon4");
    STEP("AII");

    if (!LoadClassTable("Falcon4"))
    {
        printf("ERR: LoadClassTable failed\n");
        return 1;
    }

    STEP("class table");

    // Campaign weapon checks read the sim's radar dataset (radar.cpp).
    ReadAllRadarData();
    printf("radarDatFileTable=%p entries=%d\n", (void *)radarDatFileTable,
           NumRadarDatFileTable);
    fflush(stdout);
    STEP("radar data");

    InitVU();
    {
        // det=1: no background pump -- messages it handled during loading drew on its own rand() and raced the loading thread, so the
        // first hour of the war changed with the machine's load. The main thread drains the queue after loading instead.
        extern bool g_bCampThreadNoDispatch;

        if (!g_bCampThreadNoDispatch)
            CreateThread(NULL, 0, CampsimVuPump, NULL, 0, NULL);
    }
    STEP("VU");

    if (!LoadTactics("Falcon4"))
    {
        printf("ERR: LoadTactics failed\n");
        return 1;
    }

    STEP("tactics");

    {
        HWND win = CampsimCreateWindow();
        CampsimSetAppWindow(win);
        printf("campsim window=%p seed=%u\n", win, seed);
    }

    STEP("window");

    if (getenv("CAMPSIM_HANGDUMP"))
        CreateThread(NULL, 0, CampsimHangWatchdog, NULL, 0, NULL);

    ThreadManager::setup();
    CreateThread(NULL, 0, CampsimSimTickler, NULL, 0, NULL);
    STEP("thread manager");

    Camp_Init(1);
    STEP("camp init");

    if (!TheCampaign.LoadScenarioStats(game_Campaign, (char *)savefile))
    {
        printf("ERR: LoadScenarioStats failed\n");
        return 1;
    }

    STEP("scenario preload");

    if (!PickPlayerSquadron())
        return 1;

    STEP("player squadron");

    if (!TheCampaign.LoadCampaign(game_Campaign, (char *)savefile))
    {
        printf("ERR: LoadCampaign failed\n");
        return 1;
    }

    STEP("campaign loaded");

    // ammo pools as loaded (a save's "amo" record restores them; a new campaign starts full)
    {
        extern float gAmmoDef[][2];
        int n = 0, used[2] = {0, 0};
        double sum[2] = {0, 0};
        VuListIterator lit(AllUnitList);

        for (Unit u = GetFirstUnit(&lit); u; u = GetNextUnit(&lit))
        {
            const int id = u->GetCampID();

            if (!u->IsBattalion() || id < 0 || id >= MAX_CAMP_ENTITIES)
                continue;

            n++;

            for (int p = 0; p < 2; p++)
                used[p] += gAmmoDef[id][p] > 0.0F, sum[p] += gAmmoDef[id][p];
        }

        printf("AMMOLOAD battalions %d: missile pools used %d (mean used %.2f%%), shell pools used %d (mean used %.2f%%)\n",
               n, used[0], n ? sum[0] / n : 0.0, used[1], n ? sum[1] / n : 0.0);
    }

    // Terrain audit (CAMPSIM_MAPTERRAIN=1): how much of the map a tracked column can enter, how much of it
    // carries a road (the cost drops with PATH_ROADOK), and whether the objectives sit on either. Meant for
    // comparing a converted theatre against a hand-built one -- Korea, in this case -- when units will not
    // move: a campaign whose objectives are offshore or roadless has nowhere for them to go.
    if (getenv("CAMPSIM_MAPTERRAIN"))
    {
        long cells = 0, land = 0, roads = 0;
        int objs = 0, objRoad = 0, objWater = 0;

        for (GridIndex x = 0; x < 1024; x++)
        {
            for (GridIndex y = 0; y < 1024; y++)
            {
                cells++;
                const float plain = GetMovementCost(x, y, Tracked, 0, Here);

                if (plain > MAX_COST)
                    continue;

                land++;

                if (GetMovementCost(x, y, Tracked, PATH_ROADOK, Here) < plain)
                    roads++;
            }
        }

        {
            VuListIterator oit(AllObjList);

            for (Objective o = GetFirstObjective(&oit); o; o = GetNextObjective(&oit))
            {
                GridIndex ox, oy;
                o->GetLocation(&ox, &oy);
                objs++;
                const float plain = GetMovementCost(ox, oy, Tracked, 0, Here);

                if (plain > MAX_COST)
                    objWater++;
                else if (GetMovementCost(ox, oy, Tracked, PATH_ROADOK, Here) < plain)
                    objRoad++;
            }
        }

        // Also dump the grid as one byte per cell (0 = impassable, 1 = enterable, 2 = enterable with road)
        // so the map can be drawn and compared with a hand-built theatre: CAMPSIM_MAPTERRAIN=1,
        // CAMPSIM_MAPTERRAIN_OUT=<path>.
        // ASCII map (64 x 64, every 16th cell): '~' impassable, '.' enterable, '#' enterable with road.
        for (int ay = 0; ay < 64; ay++)
        {
            char row[80];

            for (int ax = 0; ax < 64; ax++)
            {
                const GridIndex gx = (GridIndex)(ax * 16 + 8), gy = (GridIndex)(ay * 16 + 8);
                const float plain = GetMovementCost(gx, gy, Tracked, 0, Here);

                row[ax] = (plain > MAX_COST) ? '~'
                          : ((GetMovementCost(gx, gy, Tracked, PATH_ROADOK, Here) < plain) ? '#' : '.');
            }

            row[64] = 0;
            printf("MAPROW %02d %s\n", ay, row);
        }

        char mappath[1024] = "";

        if (argc > 5 and argv[5] and argv[5][0])
            snprintf(mappath, sizeof(mappath), "%s.map.raw", argv[5]);

        if (mappath[0])
        {
            FILE *map = fopen(mappath, "wb");

            if (map)
            {
                for (GridIndex y = 0; y < 1024; y++)
                {
                    for (GridIndex x = 0; x < 1024; x++)
                    {
                        const float plain = GetMovementCost(x, y, Tracked, 0, Here);
                        uchar v = 0;

                        if (plain <= MAX_COST)
                            v = (GetMovementCost(x, y, Tracked, PATH_ROADOK, Here) < plain) ? 2 : 1;

                        fwrite(&v, 1, 1, map);
                    }
                }

                fclose(map);
            }
        }

        printf("MAPTERRAIN cells %ld, enterable %ld (%.1f%%), road cells %ld (%.1f%% of enterable) | "
               "objectives %d: on road %d (%.0f%%), on water %d (%.0f%%)\n",
               cells, land, 100.0 * (double)land / (double)cells, roads,
               100.0 * (double)roads / (double)(land ? land : 1),
               objs, objRoad, 100.0 * (double)objRoad / (double)(objs ? objs : 1),
               objWater, 100.0 * (double)objWater / (double)(objs ? objs : 1));
    }

    {
        extern bool g_bCampThreadNoDispatch;

        if (g_bCampThreadNoDispatch && gMainThread)
            for (int i = 0; i < 10; i++)
                gMainThread->Update(0);
    }

    StoresAudit("loaded");
    ApplyNewGame(argc, argv, savefile);
    StoresAudit("after new-game setup");
    ApplyKnobs(argc, argv);

    // The campaign thread is running; keep it parked while we tick by hand.
    TheCampaign.Suspend();
    InterlockedExchange(&gTicklerRun, 0);
    Sleep(50);

    // ...and then stop it for good. It used to stay parked in campaign_wait_for_sim(INFINITE),
    // since campsim has no sim thread to wake it; with the handshake waits capped at 250 ms
    // (threadmgr.cpp) it woke four times a second and dispatched VU messages concurrently with
    // this thread -- two threads in ATM::ProcessRequest corrupted the request list
    // (ListClass::Insert crash, a_none-mod-s61 day 2).
    ThreadManager::stop_campaign_thread();

    // From here the main thread drains the VU queue itself, between ticks. A
    // background pump ran message handlers that edit the ATM request list
    // while Task() was walking it (use-after-free in ListClass::Remove).
    InterlockedExchange(&gPumpRun, 0);
    EnterCriticalSection(&gVuLock);
    LeaveCriticalSection(&gVuLock);
    Sleep(50);

    {
        CampEntity ps = (CampEntity)FindUnit(gPlayerSquadronId);

        if (ps && ps->IsSquadron())
            FalconLocalSession->SetPlayerSquadron((Squadron)ps);
        else
            printf("WARN: player squadron not found in unit list\n");
    }

    DumpCampaign("loaded");
    DumpEngineers();

    if (days > 0)
    {
        CampaignTime startTime = TheCampaign.CurrentTime;
        CampaignTime target = startTime + (CampaignTime)days * CampaignDay;
        int first = 1;
        int iter = 0;
        DWORD startWall = GetTickCount();

        printf("campsim: save=%s seed=%u days=%d, target %.1f h from %.1f h\n",
               savefile, seed, days,
               (target - startTime) / (float)CampaignHours,
               startTime / (float)CampaignHours);
        fflush(stdout);

        if (timelinePath)
        {
            gTl = CreateFileA(timelinePath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            extern bool g_bFightLog;
            g_bFightLog = gTl != INVALID_HANDLE_VALUE; // viewer fights layer (fx)

            if (gTl == INVALID_HANDLE_VALUE)
                printf("WARN: cannot open timeline %s\n", timelinePath);
            else
            {
                TimelineMeta(savefile, seed, days);
                TimelineFrame(startTime);
            }
        }

        // det=1: whatever rand() calls the startup made (they depend on which thread handled which message), the war starts from the seed
        {
            extern bool g_bCampThreadNoDispatch;

            if (g_bCampThreadNoDispatch)
                CampsimSetSeed(seed);
        }

        ApplyStartFill();
        bool winNoted = false;

        // Mirrors HandleCampaignThread's per-iteration body (campaign.cpp:
        // 2606-2741) with a fixed 1-campaign-minute step.
        while (TheCampaign.CurrentTime < target && (!gEndGame || gNoEnd))
        {
            if (gEndGame && !winNoted)
            {
                winNoted = true;
                printf("ENDGAME h=%.1f endgame=%d (noend: the run goes on)\n", (TheCampaign.CurrentTime - startTime) / (float)CampaignHours,
                       (int)TheCampaign.EndgameResult);
            }

            if ((iter % 60) == 0)
                RunOutScan(iter / 60), FireCostScan(iter / 60), CapDefScan(iter / 60);
            if (iter < gDetHashMin)
                DetHash(iter);

            DWORD t0 = GetTickCount();
            if (gMainThread)
                gMainThread->Update(0);

            TheCampaign.vuThread->Update(0);
            DWORD t1 = GetTickCount();
            TheCampaign.CurrentTime += CampaignMinutes;
            TheCampaign.TimeOfDay = TheCampaign.CurrentTime % CampaignDay;
            // The game's timer thread keeps the sim clock equal to game time (timerthread.cpp
            // SetTime); campaign code reads it too, e.g. squadron rebasing waits for it to pass
            // 09:00:50 day 1 ("don't relocate before the campaign has begun").
            SimLibElapsedTime = TheCampaign.CurrentTime;
            // Same for vuxGameTime, the game clock the campaign thread follows: trains run on it
            // (railnet.cpp GameSeconds), and without this they stood still at the start time.
            vuxGameTime = TheCampaign.CurrentTime;
            ApplyAirTempo();
            ApplyBlow(iter / 60);
            ApplyObjPri();
            ApplyAiiKnobs();
            if (gRelSquad >= 0.0f)
                RelSquadBonus = gRelSquad;           // the AI data file is read at campaign load; keep the knob's value

            if (iter > 0 && (iter % 360) == 0)
                ReplSplitLog(iter / 60);

            if (iter == 1 || (iter % 360) == 0)
                ProdMixLog(iter / 60);

            if ((iter % 10) == 0)
                ApplyAbHeal();

            DoCampaignLoop(first);
            CheckEventLog(startTime);

            if (gCrashTest && iter == gCrashTest)
                *(volatile int *)(INT_PTR)gCrashTest = 0;

            if ((iter % 60) == 0 && iter <= 60 * 30)
                ReinfLog(iter / 60);
            DWORD t2 = GetTickCount();
            first = 0;
            TheCampaign.vuThread->Update(0);
            DWORD t3 = GetTickCount();
            UpdateRealUnits(CampaignMinutes);
            DWORD t4 = GetTickCount();
            CampsimPumpMessages();
            iter++;
            PrcTick(iter);

            // First few ticks show where the time goes; after that one line
            // per campaign hour is enough to watch it run.
            if (iter <= 5)
            {
                printf("tick %d: vu=%u loop=%u vu2=%u real=%u total=%u\n", iter,
                       t1 - t0, t2 - t1, t3 - t2, t4 - t3, t4 - t0);
                fflush(stdout);
            }

            if ((iter % 60) == 0)
                DepotRepairTick(iter / 60);

            if ((iter % 60) == 0 || gEndGame)
            {
                CampaignTime t = TheCampaign.CurrentTime;
                int live = 0;
                int counts[NUM_TEAMS][6];
                double frac = (double)(t - startTime) / (double)(target - startTime);
                double elapsed = (GetTickCount() - startWall) / 1000.0;
                double eta = (frac > 0.001) ? elapsed * (1.0 - frac) / frac : 0.0;
                memset(counts, 0, sizeof(counts));
                CountUnitList(AllUnitList, counts, &live);
                printf("[day %d %02d:%02d] %.1f/%.1f h (%3.0f%%) units=%d "
                       "endgame=%d wall=%.0fs eta=%.0fs\n",
                       TheCampaign.GetCampaignDay(),
                       (int)((t % CampaignDay) / CampaignHours),
                       (int)((t % CampaignHours) / CampaignMinutes),
                       (t - startTime) / (float)CampaignHours,
                       (target - startTime) / (float)CampaignHours,
                       100.0f * (float)frac, live, TheCampaign.EndgameResult,
                       elapsed, eta);
                fflush(stdout);
            }

            if ((iter % timelineEvery) == 0)
                TimelineFrame(startTime);

            if ((TheCampaign.CurrentTime % CampaignDay) < CampaignMinutes)
                DumpCampaign("checkpoint");

            if ((iter % 180) == 0)
                BridgeLog(iter / 60);

            if ((iter % 360) == 0)
                GtmLog(iter / 60), CapLog(iter / 60), MoveLog(iter / 60);

            if ((iter % 360) == 0)
                SupplySourceLog(iter / 60);

            if ((iter % 1440) == 0)
                for (int t : {2, 6})
                {
                    const int *p = gSupplyPath[t];
                    printf("SUPPATH h=%d team %d: trips %d (mean path %.1f links), no path %d, emptied on the road %d "
                           "(they started with %d supply+fuel)\n",
                           iter / 60, t, p[SUPPATH_TRIPS],
                           p[SUPPATH_TRIPS] ? (float)p[SUPPATH_HOPS] / p[SUPPATH_TRIPS] : 0.0f, p[SUPPATH_NO_PATH],
                           p[SUPPATH_EMPTIED], p[SUPPATH_EMPTIED_SENT]);
                }

            if (iter == 1 || (iter % 720) == 0)
                RebaseLog(iter / 60);

            if (gAllyLog && (iter == 1 || (iter % 180) == 0))
                AllyLog(iter / 60);

            if (gHoldTest && iter == gHoldAt * (gHoldAt > 1 ? 60 : 1))
                HoldTestStart();

            if (gHoldTest && (iter % 60) == 0 && iter > gHoldAt * (gHoldAt > 1 ? 60 : 1))
                HoldTestLog(iter / 60);

            if (gHoldTest && (iter % 360) == 0)
                printf("HOLDCAP h=%d held battalions ordered %d times, objectives taken %d\n", iter / 60, gHoldOrders, gHoldCaptures);

            if ((iter % 60) == 0 && vuLocalSessionEntity)
                printf("SESSREF h=%d ref=%d\n", iter / 60, vuLocalSessionEntity->RefCount());

            if ((iter % 60) == 0)
            {
                extern int gPrcFirstFireMin, gPrcFirstFireBlueMin, gPrcFireBlue, gPrcFirstFireBlueGndMin;
                printf("PRCFIRST h=%d first fire on another team min %d, on a Blue unit min %d, on a Blue battalion min %d, volleys at Blue %d\n", iter / 60, gPrcFirstFireMin,
                       gPrcFirstFireBlueMin, gPrcFirstFireBlueGndMin, gPrcFireBlue);
            }

            if ((iter % 360) == 0)
            {
                extern int gAirLossDepth[NUM_TEAMS][20][2], gSupplyFallbackMoves;
                printf("SUPPLYFALL h=%d starved battalions sent to a supply source: %d\n", iter / 60, gSupplyFallbackMoves);
                for (int tm : {1, 2})
                {
                    printf("AIRLOSSDEPTH h=%d team %d (aircraft lost to ground fire by shooter y band of 50; any/air-defence):", iter / 60, tm);
                    for (int b = 0; b < 20; b++)
                        if (gAirLossDepth[tm][b][0])
                            printf(" y%d:%d/%d", b * 50, gAirLossDepth[tm][b][0], gAirLossDepth[tm][b][1]);
                    printf("\n");
                }
            }

            if ((iter % 360) == 0)
            {
                extern int gLossAllied[NUM_TEAMS][4];
                printf("ALLYLOSS h=%d team 6 allied battalions (China, Russia) lost: <-air %d  <-artillery %d  <-ground %d  <-other %d | all team 6 battalions: <-air %d  <-artillery %d  <-ground %d\n",
                       iter / 60, gLossAllied[6][0], gLossAllied[6][1], gLossAllied[6][2], gLossAllied[6][3], gLossDiag[6][0], gLossDiag[6][1], gLossDiag[6][2]);
            }

            if ((iter % 360) == 0)
                for (int tm : {1, 2, 6})
                    printf("LOSS h=%d team %d: ground<-air %d  <-artillery %d  <-ground %d  <-naval %d | air<-air %d  "
                           "<-ground %d (of which <-ships %d) | ships<-air %d  <-surface %d\n",
                           iter / 60, tm, gLossDiag[tm][0], gLossDiag[tm][1], gLossDiag[tm][2], gLossDiag[tm][3],
                           gLossDiag[tm][4], gLossDiag[tm][5], gLossDiag[tm][8], gLossDiag[tm][6], gLossDiag[tm][7]);
        }

        CampsimPumpMessages();
        TimelineFrame(startTime);

        if (gTl != INVALID_HANDLE_VALUE)
        {
            TlPrintf("{\"final\":1,\"endgame\":%d,\"engine\":%d,\"minutes\":%d}\n",
                    (int)TheCampaign.EndgameResult, gEndGameResult,
                    (int)((TheCampaign.CurrentTime - startTime) / CampaignMinutes));
            TlFlush();
            CloseHandle(gTl);
            gTl = INVALID_HANDLE_VALUE;
        }

        CampsimDumpMoveDiag();
        DumpCampaign("final");

        // campsim AIRGNDLOSS: breakdown of aircraft lost to ground/naval fire
        {
            extern int gAudit2D[16];
            printf("AUDIT2D dead_slot=%d max_salvo_skip=%d salvo_ovf=%d nodet_emit=%d nodet_moving=%d gnd_hc100=%d harm_noemit=%d sammap_wrong=%d self_intercept=%d stale_tactic=%d obj_as_unit=%d bridge_rep_skip=%d ship_overshoot=%d\n",
                   gAudit2D[0], gAudit2D[1], gAudit2D[2], gAudit2D[3], gAudit2D[4], gAudit2D[5],
                   gAudit2D[6], gAudit2D[7], gAudit2D[8], gAudit2D[9], gAudit2D[10], gAudit2D[11], gAudit2D[12]);
            extern int gAirGndByMt[NUM_TEAMS][8], gAirGndByMis[NUM_TEAMS][64], gAirGndByRole[NUM_TEAMS][8];
            extern int gAirGndByWeap[NUM_TEAMS][2048][7], gAirGndByAc[NUM_TEAMS][4096];
            for (int tm : {2, 6})
            {
                int tot = 0;
                for (int r = 0; r < 8; r++) tot += gAirGndByRole[tm][r];
                if (!tot) continue;
                printf("AIRGNDLOSS team %d total %d | by_mt LowAir=%d Air=%d other=%d | by_shooter SAM=%d AAA=%d Attack=%d Defend/OtherBn=%d Art=%d Ship=%d Other=%d\n",
                       tm, tot, gAirGndByMt[tm][LowAir], gAirGndByMt[tm][Air],
                       tot - gAirGndByMt[tm][LowAir] - gAirGndByMt[tm][Air],
                       gAirGndByRole[tm][0], gAirGndByRole[tm][1], gAirGndByRole[tm][2],
                       gAirGndByRole[tm][3], gAirGndByRole[tm][4], gAirGndByRole[tm][5], gAirGndByRole[tm][6]);
                printf("AIRGNDLOSS_MIS team %d:", tm);
                for (int m = 0; m < 64; m++)
                    if (gAirGndByMis[tm][m]) printf(" m%d=%d", m, gAirGndByMis[tm][m]);
                printf("\n");
                // Top 15 aircraft types
                std::vector<std::pair<int, int>> acs;
                for (int a = 0; a < 4096; a++)
                    if (gAirGndByAc[tm][a]) acs.push_back({gAirGndByAc[tm][a], a});
                std::sort(acs.rbegin(), acs.rend());
                printf("AIRGNDLOSS_AC team %d:", tm);
                for (size_t i = 0; i < acs.size() && i < 15; i++)
                    printf(" %s=%d", GetVehicleClassData(acs[i].second)->Name, acs[i].first);
                printf("\n");
                // Top 15 weapons
                std::vector<std::pair<int, int>> ws;
                int hc1Tot = 0, overAltTot = 0;
                for (int w = 0; w < 2048; w++)
                    if (gAirGndByWeap[tm][w][0]) { ws.push_back({gAirGndByWeap[tm][w][0], w}); hc1Tot += gAirGndByWeap[tm][w][1]; overAltTot += gAirGndByWeap[tm][w][5]; }
                std::sort(ws.rbegin(), ws.rend());
                printf("AIRGNDLOSS_WEAP team %d (hc<=1 %d/%d, above_MaxAlt %d/%d):", tm, hc1Tot, tot, overAltTot, tot);
                for (size_t i = 0; i < ws.size() && i < 15; i++)
                {
                    int w = ws[i].second, k = ws[i].first;
                    printf(" %s=%d(overAlt=%d,alt=%.1fkft,maxA=%dkft,hc=%.0f,rng=%.1f)",
                           WeaponDataTable[w].Name, k, gAirGndByWeap[tm][w][5],
                           (double)gAirGndByWeap[tm][w][6] / (10.0 * k), (int)WeaponDataTable[w].MaxAlt,
                           (double)gAirGndByWeap[tm][w][3] / k, (double)gAirGndByWeap[tm][w][4] / k);
                }
                printf("\n");
            }
        }

        {
            extern bool g_bSupplyStocks;
            extern int gStoreMiss[8000][10], gStoreMissN;

            if (g_bSupplyStocks)
            {
                VuListIterator oit(AllObjList);

                for (Objective ob = GetFirstObjective(&oit); ob; ob = GetNextObjective(&oit))
                {
                    GridIndex ox, oy;
                    ob->GetLocation(&ox, &oy);
                    printf("SMAPOBJ %d %d %d %d %d %d %d\n", (int)ob->GetCampID(), (int)ob->GetType(), (int)ob->GetTeam(), (int)ox, (int)oy,
                           (int)ob->IsFrontline(), (int)ob->IsSecondline());
                }

                extern int gCaseBuf[12][300][6], gCaseCount[12], gCaseUnit[12][4], gCaseN;

                for (int k = 0; k < gCaseN; k++)
                {
                    printf("SMAPCASE %d %d %d %d %d\n", k, gCaseUnit[k][0], gCaseUnit[k][1], gCaseUnit[k][2], gCaseUnit[k][3]);

                    for (int j = 0; j < gCaseCount[k]; j++)
                        printf("SMAPNODE %d %d %d %d %d %d %d\n", k, gCaseBuf[k][j][0], gCaseBuf[k][j][1], gCaseBuf[k][j][2], gCaseBuf[k][j][3], gCaseBuf[k][j][4], gCaseBuf[k][j][5]);
                }

                for (int i = 0; i < gStoreMissN; i++)
                    printf("SMAPMISS %d %d %d %d %d %d %d %d %d %d\n", gStoreMiss[i][0], gStoreMiss[i][1], gStoreMiss[i][2], gStoreMiss[i][3], gStoreMiss[i][4], gStoreMiss[i][5], gStoreMiss[i][6], gStoreMiss[i][7], gStoreMiss[i][8], gStoreMiss[i][9]);
            }
        }

        // ALERT scrambles per squadron (atm.cpp gAlertScrambleSq), plus how many alert flights each has right now
        {
            extern int gAlertScrambleSq[8192];
            VuListIterator sit(AllAirList);

            for (Unit u = GetFirstUnit(&sit); u; u = GetNextUnit(&sit))
            {
                if (not u->IsSquadron())
                    continue;

                int alerts = 0;
                VuListIterator fit(AllAirList);

                for (Unit f = GetFirstUnit(&fit); f; f = GetNextUnit(&fit))
                    if (f->IsFlight() and f->GetUnitMission() == AMIS_ALERT and
                        ((Flight)f)->GetUnitSquadronID() == u->Id())
                        alerts++;

                int n = gAlertScrambleSq[u->Id().num_ % 8192];

                if (n or alerts)
                {
                    _TCHAR name[80];
                    u->GetName(name, 80, FALSE);
                    printf("SCRAMBLESQ team %d %-36s id %u scrambles %d, alert flights now %d%s\n", u->GetTeam(), name,
                           (unsigned)u->Id().num_, n, alerts,
                           u->Id() == FalconLocalSession->GetPlayerSquadronID() ? " (PLAYER SQUADRON)" : "");
                }
            }
        }

        if (gSaveCam[0])
        {
            {
                extern float gAmmoDef[][2];
                int n = 0, used[2] = {0, 0};
                double sum[2] = {0, 0};
                VuListIterator sit(AllUnitList);

                for (Unit u = GetFirstUnit(&sit); u; u = GetNextUnit(&sit))
                {
                    const int id = u->GetCampID();

                    if (!u->IsBattalion() || id < 0 || id >= MAX_CAMP_ENTITIES)
                        continue;

                    n++;

                    for (int p = 0; p < 2; p++)
                        used[p] += gAmmoDef[id][p] > 0.0F, sum[p] += gAmmoDef[id][p];
                }

                printf("AMMOSAVE battalions %d: missile pools used %d (mean used %.2f%%), shell pools used %d (mean used %.2f%%)\n",
                       n, used[0], n ? sum[0] / n : 0.0, used[1], n ? sum[1] / n : 0.0);
            }

            int ok = TheCampaign.SaveCampaign(game_Campaign, gSaveCam, 0);
            printf("SAVECAM %s -> %d\n", gSaveCam, ok);
            fflush(stdout);
        }

        DepotRepairReport();

        {
            extern bool g_bAsCheck;
            extern long long gAsCheckCalls, gAsCheckMismatch;

            if (g_bAsCheck)
                printf("ASCHECK %lld lookups, %lld disagreements\n", gAsCheckCalls, gAsCheckMismatch);

            extern int g_nNoA2GTeams, gNoA2GBlocked;

            if (g_nNoA2GTeams)
                printf("NOA2G %d air-to-ground mission requests blocked\n", gNoA2GBlocked);

            extern int g_nNoAirTeams, gNoAirBlocked;

            if (g_nNoAirTeams)
                printf("NOAIR %d air mission requests blocked\n", gNoAirBlocked);
        }

        printf("RESULT seed=%u endgame=%d engine=%d campaign_h=%.1f "
               "wall_s=%.0f\n",
               seed, TheCampaign.EndgameResult, gEndGameResult,
               (TheCampaign.CurrentTime - startTime) / (float)CampaignHours,
               (GetTickCount() - startWall) / 1000.0f);
        fflush(stdout);
        // a proximity row changed under a live grid iterator (0 = the flat rows walk exactly as
        // the old multimaps did); stderr, so timelines and stdout stay comparable
        fprintf(stderr, "vugrid resyncs=%lu lost=%lu\n", vuRBIteratorResyncs, vuRBIteratorLost);
    }

    printf("endgame=%d engine-result=%d\n", TheCampaign.EndgameResult,
           gEndGameResult);
    return 0;
}
