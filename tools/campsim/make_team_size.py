"""Add ground battalions to one team in a Korea campaign save (balance tests: a bigger army for a side).

    python make_team_size.py --team 6 --step 2 --src save0 --out save0r     # DPRK battalions x1.5
    python make_team_size.py --team 6 --step 1 --classes "Corps Arty,Towed Gun,HART Artillery,SP Guns,Towed Artillery" --out save0ra
                                                                            # DPRK artillery x2

Clones every <step>th battalion of <team> once per --copies, each clone placed exactly where its donor stands (same position and
destination), so the bigger army has the same shape as the old one: front units at the front, reserves in the rear. Same record-clone
technique as make_blue_size.py (VU id, camp id and name id repointed; parentId and lastObj zeroed; U_PARENT set because the brigade's
element list does not contain the clone).

The save is written to the game's campaign/SAVE beside the source; its Scenario field still names the source, so the source's .tri
triggers apply.
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "campaign-editor"))
from ffcamp import entities, workspace  # noqa: E402

GAME = r"C:\FreeFalcon6"
TDF = "terrdata/theaterdefinition/korea.tdf"
U_PARENT = 0x20


def build(team, copies, step, src, out, classes=None):
    ws = workspace.Session(GAME).workspace(TDF)
    cam = ws.units(src + ".cam")
    objs = ws.objectives(src + ".cam").objectives or []
    base = entities.base_offsets(cam.version)
    raw = cam.units_raw
    used_vu = {u["id"][0] for u in cam.units}
    used_camp = {u["campId"] for u in cam.units} | {o["campId"] for o in objs}
    used_name = {u.get("nameId") for u in cam.units if u["owner"] == team}

    def new_ids():
        vu = entities.FIRST_NON_VOLATILE_ID
        while vu in used_vu:
            vu += 1
        c = 1
        while c in used_camp:
            c += 1
        used_vu.add(vu)
        used_camp.add(c)
        return vu, c

    bns = sorted((u for u in cam.units if u["owner"] == team and u["kind"] == "battalion"), key=lambda u: (u["y"], u["x"]))
    pool = [u for u in bns if not classes or ws.db.class_name(u["classIndex"]) in classes]
    donors = pool[::max(1, step)]

    if not donors:
        raise SystemExit("no battalions of team %d in %s" % (team, src))

    added = []
    name = 3000

    for _ in range(copies):
        for u in donors:
            s0, s1 = u["_span"]
            at = u["_at"]
            rel = lambda p: p - s0
            rec = bytearray(raw[s0:s1])
            vu, c = new_ids()

            while name in used_name:
                name += 1

            used_name.add(name)
            struct.pack_into("<II", rec, 2, vu, u["id"][1])
            struct.pack_into("<h", rec, base["campId"], c)
            struct.pack_into("<h", rec, rel(at["nameId"]), name)
            struct.pack_into("<II", rec, rel(at["supply"]) - 16, 0, 0)   # parentId: no brigade
            struct.pack_into("<II", rec, rel(at["supply"]) - 8, 0, 0)    # lastObj: unassigned
            struct.pack_into("<I", rec, base["campId"] + 2 + 4 + 4, u["unitFlags"] | U_PARENT)
            added.append(bytes(rec))

    stream = bytes(raw) + b"".join(added)
    units2 = entities.walk_units(stream, cam.version, ws.db.class_rows())
    assert len(units2) == len(cam.units) + len(added), (len(units2), len(cam.units), len(added))
    cam.units_raw = stream
    cam.units = units2
    cam.members[cam._member_name("uni")] = entities.encode_units(stream, len(units2))
    out_path = os.path.join(ws.campaign_dir, out + ".cam")
    cam.path = out_path
    cam.save()
    print("%s: team %d battalions %d -> %d (%d clones from every %dth of %d%s); units %d -> %d" % (
        out, team, len(bns), len(bns) + len(added), len(added), step, len(pool),
        " (" + ", ".join(sorted(classes)) + ")" if classes else "", len(units2) - len(added), len(units2)))
    print(out_path)
    return out_path


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--team", type=int, default=6)
    ap.add_argument("--copies", type=int, default=1)
    ap.add_argument("--step", type=int, default=2)
    ap.add_argument("--src", default="save0")
    ap.add_argument("--out", default="save0r")
    ap.add_argument("--classes", default="", help="comma-separated unit class names (as the .UCD names them, e.g. 'Towed Gun,SP Guns') to clone; default all")
    a = ap.parse_args()
    build(a.team, a.copies, a.step, a.src, a.out, {c.strip() for c in a.classes.split(",") if c.strip()} or None)
