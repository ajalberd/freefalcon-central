"""frontpos.py SAVE TAG [TAG ...] [--seeds 1-12] [--theater NAME]

Where does the front end up?  Rebuilds objective ownership over time from a campsim run's jsonl (the meta line lists every objective's
starting owner, each frame's "o" list is the changes since the last frame) and reports, per tag and over the seeds:

  * milestone cities (Korea Rolling Fire: Kaesong, Haeju, Sariwon, Pyongyang, Wonsan, Hamhung): how many seeds hold each one for Blue at
    day 3 / 5 / 7 / 10, and the median hour Blue first took it
  * depth: Blue-held cities (type 8) that began the war in DPRK hands, and the northernmost of them (grid y), mean over seeds
  * Blue-held DPRK-origin objectives of any type, as a share of the 1,138 the DPRK starts with
  * the end code (0 = timeout, 17 = Blue win) so a result can be set beside the old win flag

Blue = teams 1, 2, 3.  The scoring is position, not the win flag: "baseline stalls near Wonsan, a good player reaches Pyongyang".
"""
import json
import os
import statistics as st
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RUNS = os.path.join(HERE, "runs")
BLUE = {1, 2, 3}
MILESTONES = [(234, "Kaesong"), (246, "Haeju"), (253, "Sariwon"), (260, "Pyongyang"), (404, "Wonsan"), (399, "Hamhung")]
DAYS = (3, 5, 7, 10, 14)


def timeline(path):
    """(meta, [(minute, {id: owner}) snapshots at each frame])"""
    meta = None
    owner = {}
    snaps = []

    for line in open(path):
        o = json.loads(line)

        if "meta" in o:
            meta = o
            owner = {ob[0]: ob[4] for ob in o["objs"]}
            continue

        if "t" not in o:
            continue

        for oid, team, _status in o.get("o", []):
            owner[oid] = team

        snaps.append((o["t"], dict(owner)))

    return meta, snaps


def at_day(snaps, d):
    best = None

    for t, own in snaps:
        if t <= d * 1440:
            best = own
        else:
            break

    return best


def one(path):
    meta, snaps = timeline(path)
    objs = {ob[0]: ob for ob in meta["objs"]}
    dprk_cities = [i for i, ob in objs.items() if ob[3] == 8 and ob[4] == 6]
    dprk_all = [i for i, ob in objs.items() if ob[4] == 6]
    res = {"first": {}, "day": {}}

    for mid, _ in MILESTONES:
        res["first"][mid] = next((t / 60.0 for t, own in snaps if own.get(mid) in BLUE), None)

    for d in DAYS:
        own = at_day(snaps, d)
        held = [i for i in dprk_cities if own.get(i) in BLUE]
        res["day"][d] = {
            "ms": {mid: own.get(mid) in BLUE for mid, _ in MILESTONES},
            "cities": len(held),
            "north": max((objs[i][2] for i in held), default=0),
            "share": 100.0 * sum(1 for i in dprk_all if own.get(i) in BLUE) / len(dprk_all),
        }

    last = json.loads(open(path).readlines()[-1])
    res["end"] = last.get("endgame")
    return res


def main():
    args = sys.argv[1:]
    seeds = range(1, 13)
    theater = ""

    if "--seeds" in args:
        i = args.index("--seeds")
        a, b = args[i + 1].split("-")
        seeds = range(int(a), int(b) + 1)
        del args[i:i + 2]

    if "--theater" in args:
        i = args.index("--theater")
        theater = "-" + args[i + 1]
        del args[i:i + 2]

    save, tags = args[0], args[1:]

    for tag in tags:
        rows = []

        for s in seeds:
            p = os.path.join(RUNS, "%s%s-%s-s%d.jsonl" % (save, theater, tag, s))

            if os.path.exists(p):
                rows.append(one(p))

        if not rows:
            print(tag, "no runs")
            continue

        n = len(rows)
        print("== %s  (%d seeds)  end codes %s" % (tag, n, sorted((r["end"] for r in rows), key=lambda e: -1 if e is None else e)))  # None = still running
        print("   %-10s %s   | first taken, median h (seeds that took it)" % ("held by Blue", "  ".join("day%-2d" % d for d in DAYS)))

        for mid, name in MILESTONES:
            cells = "  ".join("%2d/%-2d" % (sum(r["day"][d]["ms"][mid] for r in rows), n) for d in DAYS)
            f = [r["first"][mid] for r in rows if r["first"][mid] is not None]
            med = "%5.0f h (%d)" % (st.median(f), len(f)) if f else "never"
            print("   %-10s %s   | %s" % (name, cells, med))

        print("   %-10s %s" % ("cities held", "  ".join("%5.0f" % st.mean(r["day"][d]["cities"] for r in rows) for d in DAYS)))
        print("   %-10s %s   (grid y, DPRK-origin cities Blue holds; Seoul ~416, Kaesong 464, Pyongyang 583, Wonsan 594)" % (
            "northmost", "  ".join("%5.0f" % st.mean(r["day"][d]["north"] for r in rows) for d in DAYS)))
        print("   %-10s %s   (%% of the DPRK's starting objectives)" % (
            "share", "  ".join("%4.0f%%" % st.mean(r["day"][d]["share"] for r in rows) for d in DAYS)))


if __name__ == "__main__":
    main()
