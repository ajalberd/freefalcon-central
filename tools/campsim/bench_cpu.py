"""bench_cpu.py -- time campsim on this machine so a CPU upgrade can be measured.

    python bench_cpu.py --label 7600x3d                      # run the benchmark, write bench/<label>.json
    python bench_cpu.py --compare bench/7600x3d.json bench/9850x3d.json

The workload is fixed so two machines run the same war:
  * a frozen campsim exe (--exe-dir, default C:/Users/Andrew/Downloads/ff-bench/exe; copy it once, never rebuild it)
  * det=1 (the ATM works to a build budget instead of 200 ms of wall clock -- without it a faster CPU plans more and plays a different war)
  * Korea Rolling Fire save0, 14 days, the install's cfg (usecfg=1) and the usual campsim switches
The input files are hashed and each seed's result is fingerprinted (end code, objective and vehicle counts), so --compare can say whether the two
machines really ran the same wars before it compares their times.

Phases: "single" = seeds 1-3 one at a time (per-run speed, mostly one core); "multi" = seeds 1-24 with --jobs J (throughput, default
J = logical processors). Seeds 1-24 also double as a 24-seed baseline of the default war.
"""
import argparse
import glob
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
KNOBS = ["usecfg=1", "noend=1", "replfix=1", "airliftneed=1", "airliftrunway=1", "det=1"]
SEED_LINE = re.compile(r"^seed (\d+)\s+([\d.]+) d\s+(\S+)\s+wall (\d+)s")
OBJ_LINE = re.compile(r"^\s+objectives\s+Blue (\d+)->(\d+)\s+DPRK (\d+)->(\d+)")
VEH_LINE = re.compile(r"^\s+ground veh\s+Blue (\d+)->(\d+).*DPRK (\d+)->(\d+)")


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()[:16]


def ps(cmd):
    try:
        return subprocess.run(["powershell", "-NoProfile", "-Command", cmd], capture_output=True, text=True, timeout=60).stdout.strip()
    except Exception as e:  # noqa: BLE001
        return "?" + str(e)


def system_info():
    return {
        "cpu": ps("(Get-CimInstance Win32_Processor).Name"),
        "cores": ps("(Get-CimInstance Win32_Processor).NumberOfCores"),
        "threads": ps("(Get-CimInstance Win32_Processor).NumberOfLogicalProcessors"),
        "ram_gb": ps("[math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory/1GB)"),
        "ram_mhz": ps("(Get-CimInstance Win32_PhysicalMemory | Select-Object -First 1).ConfiguredClockSpeed"),
        "os": platform.platform(),
        "power_plan": ps("powercfg /getactivescheme"),
        "python": sys.version.split()[0],
    }


def inputs(game, exe_dir):
    files = [os.path.join(exe_dir, "campsim.exe"), os.path.join(game, "FFViper.cfg"), os.path.join(game, "campaign", "save", "save0.cam")]
    files += sorted(glob.glob(os.path.join(game, "config", "mods", "*.cfg")))
    return {os.path.relpath(f, game) if f.startswith(game) else f: sha(f) for f in files if os.path.exists(f)}


def run_phase(name, label, seeds, jobs, days, game, exe_dir):
    tag = "bench-%s-%s" % (label, name)
    env = dict(os.environ, CAMPSIM_EXE_DIR=exe_dir)
    cmd = [sys.executable, os.path.join(HERE, "run_batch.py"), "--game", game, "--save", "save0", "--days", str(days),
           "--jobs", str(jobs), "--tag", tag, "--seeds"] + [str(s) for s in seeds] + ["--set"] + KNOBS
    print("[%s] %s: %d seeds, jobs %d, %d days" % (time.strftime("%H:%M:%S"), name, len(seeds), jobs, days), flush=True)
    t0 = time.time()
    out = subprocess.run(cmd, capture_output=True, text=True, env=env).stdout
    total = time.time() - t0
    open(os.path.join(HERE, "bench", tag + ".out"), "w").write(out)

    per, cur = {}, None

    for line in out.splitlines():
        m = SEED_LINE.match(line)

        if m:
            cur = int(m[1])
            per[cur] = {"days": float(m[2]), "end": m[3], "wall_s": int(m[4])}
            continue

        m = OBJ_LINE.match(line)

        if m and cur is not None:
            per[cur]["objectives"] = [int(m[2]), int(m[4])]
            continue

        m = VEH_LINE.match(line)

        if m and cur is not None:
            per[cur]["vehicles"] = [int(m[2]), int(m[4])]

    walls = [p["wall_s"] for p in per.values()]
    res = {"seeds": len(seeds), "jobs": jobs, "days": days, "total_s": round(total), "complete": sum(1 for p in per.values() if p["days"] >= days - 0.05),
           "seed_wall_mean_s": round(sum(walls) / len(walls), 1) if walls else None, "per_seed": per}
    print("[%s] %s done: %.0f s total, mean seed %.0f s, %d/%d complete" % (time.strftime("%H:%M:%S"), name, total, res["seed_wall_mean_s"] or 0,
                                                                            res["complete"], len(seeds)), flush=True)
    return res


def compare(a_path, b_path):
    a, b = json.load(open(a_path)), json.load(open(b_path))
    print("%s (%s)  vs  %s (%s)" % (a["label"], a["system"]["cpu"], b["label"], b["system"]["cpu"]))
    same_inputs = a["inputs"] == b["inputs"]
    print("inputs identical: %s" % same_inputs)

    if not same_inputs:
        for k in sorted(set(a["inputs"]) | set(b["inputs"])):
            if a["inputs"].get(k) != b["inputs"].get(k):
                print("   differs: %s" % k)

    for ph in a["phases"]:
        if ph not in b["phases"]:
            continue

        pa, pb = a["phases"][ph], b["phases"][ph]
        seeds = sorted(set(pa["per_seed"]) & set(pb["per_seed"]), key=int)
        same = sum(1 for s in seeds if {k: v for k, v in pa["per_seed"][s].items() if k != "wall_s"} ==
                   {k: v for k, v in pb["per_seed"][s].items() if k != "wall_s"})
        print("%-6s total %5d s -> %5d s  (%.2fx)   mean seed %6.1f s -> %6.1f s  (%.2fx)   jobs %d -> %d   same war in %d/%d seeds" % (
            ph, pa["total_s"], pb["total_s"], pa["total_s"] / max(1, pb["total_s"]), pa["seed_wall_mean_s"], pb["seed_wall_mean_s"],
            pa["seed_wall_mean_s"] / max(0.1, pb["seed_wall_mean_s"]), pa["jobs"], pb["jobs"], same, len(seeds)))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--label")
    p.add_argument("--game", default=r"C:/FreeFalcon6")
    p.add_argument("--exe-dir", default=r"C:/Users/Andrew/Downloads/ff-bench/exe")
    p.add_argument("--days", type=int, default=14)
    p.add_argument("--jobs", type=int, default=0, help="multi phase parallel runs (0 = logical processors)")
    p.add_argument("--phases", default="single,multi")
    p.add_argument("--compare", nargs=2)
    p.add_argument("--force", action="store_true", help="overwrite an existing bench/<label>.json")
    a = p.parse_args()

    if a.compare:
        compare(*a.compare)
        return

    os.makedirs(os.path.join(HERE, "bench"), exist_ok=True)

    if os.path.exists(os.path.join(HERE, "bench", "%s.json" % a.label)) and not a.force:
        sys.exit("bench/%s.json exists: pick another --label or pass --force to overwrite it" % a.label)

    sysinfo = system_info()
    jobs = a.jobs or int(sysinfo["threads"] or os.cpu_count())
    rep = {"label": a.label, "date": time.strftime("%Y-%m-%d %H:%M"), "system": sysinfo, "knobs": KNOBS, "inputs": inputs(a.game, a.exe_dir), "phases": {}}
    print(json.dumps(rep["system"], indent=1))

    if "single" in a.phases:
        rep["phases"]["single"] = run_phase("single", a.label, [1, 2, 3], 1, a.days, a.game, a.exe_dir)

    if "multi" in a.phases:
        rep["phases"]["multi"] = run_phase("multi", a.label, list(range(1, 25)), jobs, a.days, a.game, a.exe_dir)

    path = os.path.join(HERE, "bench", "%s.json" % a.label)
    json.dump(rep, open(path, "w"), indent=1)
    print("wrote", path)


if __name__ == "__main__":
    main()
