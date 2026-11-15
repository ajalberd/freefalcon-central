"""tempo.py SAVE TAG [TAG ...] [--team 2] [--seeds 1-12]

Is the side's offensive tempo limited by its initiative?  From the campsim log of each seed, per window (days 1-3, 3-7, 7-14), mean over seeds:

  * initiative (INIT lines, every 6 h) and its ground / air / loss terms, and the enemy's ground figure the ground term is computed from
  * the share of GTM calls spent in each posture (GTM "posture:" lines): OFFENSIVE / minor offensive / consolidate / defensive
  * capture orders held (CAPORD "CAPTURE held now N")
"""
import os
import re
import statistics as st
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RUNS = os.path.join(HERE, "runs")
INIT = re.compile(r"^INIT h=(\d+) team (\d+) vs (\d+): ground (\d+) vs (\d+), aircraft (\d+) vs (\d+), ground losses (\d+) vs (\d+) \| terms ground (\d+) air (\d+) losses (\d+) -> long run (\d+), initiative (\d+)")
GTM = re.compile(r"^GTM h=(\d+) team (\d+) posture: ([^|]*)\|")
CAP = re.compile(r"^CAPORD h=(\d+) team (\d+): .*CAPTURE held now (\d+)")
WINDOWS = ((0, 72), (72, 168), (168, 336))


def one(path, team):
    init, post, cap = [], [], []

    for line in open(path, errors="ignore"):
        m = INIT.match(line)

        if m and int(m[2]) == team:
            init.append((int(m[1]), int(m[14]), int(m[10]), int(m[11]), int(m[12]), int(m[5])))
            continue

        m = GTM.match(line)

        if m and int(m[2]) == team:
            d = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", m[3])}
            post.append((int(m[1]), d))
            continue

        m = CAP.match(line)

        if m and int(m[2]) == team:
            cap.append((int(m[1]), int(m[3])))

    return init, post, cap


def main():
    args = sys.argv[1:]
    team, seeds = 2, range(1, 13)

    if "--team" in args:
        i = args.index("--team")
        team = int(args[i + 1])
        del args[i:i + 2]

    if "--seeds" in args:
        i = args.index("--seeds")
        a, b = args[i + 1].split("-")
        seeds = range(int(a), int(b) + 1)
        del args[i:i + 2]

    save, tags = args[0], args[1:]
    print("team %d   per window days 0-3 / 3-7 / 7-14 (mean over seeds)" % team)

    for tag in tags:
        runs = [one(os.path.join(RUNS, "%s-%s-s%d.log" % (save, tag, s)), team) for s in seeds
                if os.path.exists(os.path.join(RUNS, "%s-%s-s%d.log" % (save, tag, s)))]

        if not runs:
            print(tag, "no runs")
            continue

        def win(sel, lo, hi):
            v = [sel(r, lo, hi) for r in runs]
            v = [x for x in v if x is not None]
            return st.mean(v) if v else float("nan")

        def init_mean(i):
            return lambda r, lo, hi: (st.mean(x[i] for x in r[0] if lo < x[0] <= hi) if any(lo < x[0] <= hi for x in r[0]) else None)

        def posture_share(keys):
            def f(r, lo, hi):
                tot = sum(sum(d.values()) for h, d in r[1] if lo < h <= hi)
                k = sum(sum(v for kk, v in d.items() if kk in keys) for h, d in r[1] if lo < h <= hi)
                return 100.0 * k / tot if tot else None
            return f

        def cap_mean(r, lo, hi):
            v = [n for h, n in r[2] if lo < h <= hi]
            return st.mean(v) if v else None

        row = lambda f: "  ".join("%5.0f" % win(f, lo, hi) for lo, hi in WINDOWS)
        print("== %s (%d seeds)" % (tag, len(runs)))
        print("   initiative          %s" % row(init_mean(1)))
        print("   ground term         %s   (atan of our vehicles / theirs)" % row(init_mean(2)))
        print("   air term            %s" % row(init_mean(3)))
        print("   loss term           %s" % row(init_mean(4)))
        print("   enemy ground figure %s   (vehicles, or vehicles x supply with initsupply)" % row(init_mean(5)))
        print("   OFFENSIVE %%         %s" % row(posture_share({"OFFENSIVE"})))
        print("   minor offensive %%   %s" % row(posture_share({"minor", "MINOR", "minoroffensive", "MINOROFFENSIVE"})))
        print("   consolidate %%       %s" % row(posture_share({"consolidate"})))
        print("   defensive %%         %s" % row(posture_share({"defensive", "DEFENSIVE"})))
        print("   capture orders held %s" % row(cap_mean))


if __name__ == "__main__":
    main()
