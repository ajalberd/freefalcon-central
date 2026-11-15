"""Remove every unit of some teams from a Korea campaign save (e.g. an "empty Red" ceiling test: how fast can Blue go?).

    python make_team_strip.py --teams 4,5,6 --src save0 --out save0z

Unit records are dropped whole (battalions, squadrons, task forces, and their flights/packages if the save holds any); objectives keep
their owners, so the stripped teams still own their ground and Blue has to take it. The save is written beside the source in the game's
campaign/SAVE; its Scenario field still names the source, so the source's .tri triggers apply.
"""
import argparse
import collections
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "campaign-editor"))
from ffcamp import entities, workspace  # noqa: E402

GAME = r"C:\FreeFalcon6"
TDF = "terrdata/theaterdefinition/korea.tdf"


def build(teams, src, out, kinds=None, stypes=None, every=1):
    ws = workspace.Session(GAME).workspace(TDF)
    cam = ws.units(src + ".cam")
    raw = cam.units_raw
    rows = ws.db.class_rows()

    def match(u):
        return (u["owner"] in teams and (not kinds or u["kind"] in kinds) and
                (not stypes or rows[u["classIndex"]]["classInfo_"][3] in stypes))

    # --every N: of the matching units (ordered south to north), drop every Nth one only (N=2 -> half, N=4 -> a quarter)
    cand = sorted((u for u in cam.units if match(u)), key=lambda u: (u["y"], u["x"]))
    drop = {id(u) for i, u in enumerate(cand) if i % max(1, every) == 0}
    keep = [u for u in sorted(cam.units, key=lambda u: u["_span"][0]) if id(u) not in drop]
    gone = collections.Counter((u["owner"], u["kind"]) for u in cand if id(u) in drop)
    stream = b"".join(bytes(raw[u["_span"][0]:u["_span"][1]]) for u in keep)
    units2 = entities.walk_units(stream, cam.version, ws.db.class_rows())
    assert len(units2) == len(keep), (len(units2), len(keep))
    cam.units_raw = stream
    cam.units = units2
    cam.members[cam._member_name("uni")] = entities.encode_units(stream, len(units2))
    out_path = os.path.join(ws.campaign_dir, out + ".cam")
    cam.path = out_path
    cam.save()
    print("%s: units %d -> %d; removed %s" % (out, len(keep) + sum(gone.values()), len(units2), dict(gone)))
    print(out_path)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--teams", default="4,5,6")
    ap.add_argument("--src", default="save0")
    ap.add_argument("--out", default="save0z")
    ap.add_argument("--kinds", default="", help="only these unit kinds (battalion, squadron, taskforce); default all")
    ap.add_argument("--stypes", default="", help="only these class sub-types (squadrons: 8 fighter, 9 fighter-bomber, 3 attack, 6 bomber)")
    ap.add_argument("--every", type=int, default=1, help="drop every Nth matching unit only")
    a = ap.parse_args()
    build({int(t) for t in a.teams.split(",")}, a.src, a.out, set(a.kinds.split(",")) if a.kinds else None, {int(x) for x in a.stypes.split(",")} if a.stypes else None, a.every)
