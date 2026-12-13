"""Check installed CJ L1 and both in-memory upload variants, without writing into the game."""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import tempfile

import numpy as np
import objsurvey as db
from pitray import cast, static_triangles


def check(blob, header, detail):
    fields = db.DXDBHEADER.unpack_from(blob)
    count, size, pool, node_count = fields[4:8]
    assert count == 63258 + (1696 if detail else 0)
    assert fields[3] == len(blob) == pool + size and size == 40 * count
    assert fields[17] + 120 * fields[16] == pool and count <= 65535
    header = dict(header, pVPool=pool, dwNodesNr=node_count, dwNVertices=count)
    nodes = list(db.walk_nodes(blob, header))
    assert nodes[-1].type == 9 and nodes[-1].offset + 12 == fields[17]
    assert len(nodes) == node_count + 1
    motion = set()
    for i, n in enumerate(nodes):
        if n.type == 4 and 90 <= n.body[2] <= 95 and n.body[1] == 1:
            assert n.offset + n.body[0] == nodes[i+2].offset
            assert nodes[i+1].type == 1 and nodes[i+2].type == 5
            matrix = np.reshape(n.body[11:27], (4, 4))
            assert np.allclose(matrix @ matrix.T, np.eye(4), atol=1e-5)
            motion.add(n.body[2])
        if n.type != 1:
            continue
        idx = np.frombuffer(blob, '<u2', n.body[1], n.offset+db.SURFACE_NODE_SIZE)
        assert idx.max() < count
        v = np.frombuffer(blob, '<f4', count*10, pool).reshape(count, 10)[idx]
        assert np.isfinite(v[:, :6]).all()
        if n.body[0] & 16:
            assert np.isfinite(v[:, 8:]).all() and np.abs(v[:, 8:]).max() <= 10000
        if idx.min() >= 63258:
            p = v[:, :3].reshape(-1, 3, 3)
            norm = np.cross(p[:, 1]-p[:, 0], p[:, 2]-p[:, 0])
            assert np.all((norm*v[:, 3:6].reshape(-1, 3, 3).mean(1)).sum(1) > 0)
    assert motion == (set(range(90, 96)) if detail else set())
    if detail:
        displays(blob, header)
    print(f"PASS  {count} vertices, {len(motion)} new transforms, valid indices, normals and UVs")


def displays(blob, header):
    source = (Path(__file__).resolve().parents[2] / 'src/graphics/renderer/display.cpp').read_text('latin1')
    function = source.split('void VirtualDisplay::FitCockpitGlass(')[1].split('void VirtualDisplay::SetRttCanvas')[0]
    corners = re.findall(r'can(?:UL|UR|LL|LR) = \{([^}]+)\}', function)
    assert len(corners) == 8
    tris = static_triangles(blob, header)
    for name, start in [('PFL', 0), ('DED', 4)]:
        points = np.array([[float(x.strip().rstrip('f')) for x in row.split(',')]
                           for row in corners[start:start+4]]) / 10.35
        assert np.allclose(points[1]+points[2]-points[0], points[3], atol=.0002)
        # The keypad can occlude the left edge of the DED when leaning.
        # Measure seating against the screen itself and count nearer objects separately.
        center = points.mean(0)
        origin, normal, _ = cast(tris, np.zeros(3), center)
        glass = tris[np.max(np.abs((tris-origin) @ normal), axis=1) < .00005]
        depths = []
        occluded = 0
        for eye in np.array([[0, 0, 0], [0, -.16, 0], [0, .16, 0]]):
            for p in [*points, points.mean(0)]:
                ray = p-eye
                hit = cast(glass, eye, ray)
                nearest = cast(tris, eye, ray)
                if nearest is not None and nearest[2] < np.linalg.norm(ray):
                    occluded += 1
                assert hit is not None
                depths.append((hit[2]-np.linalg.norm(ray))*304.8)
        print(f"{name}: {occluded} foreground hits, surface behind text {min(depths):.2f} to {max(depths):.2f} mm")
        assert min(depths) >= 0 and max(depths) < 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    parser.add_argument('--tool', type=Path, default=Path('build/cockpit_tool.exe'))
    args = parser.parse_args()
    base = str(args.game/'terrdata/objects/KoreaObj')
    lods, parents, _ = db.read_dxh(base)
    lod = lods[4105]
    assert parents[2402].n_dofs >= 96
    blob, header = db.read_model(base, lod), db.read_model_header(base, lod)
    print(lod.name, hashlib.sha256(blob).hexdigest())
    with tempfile.TemporaryDirectory() as work:
        src, out = Path(work)/'stock', Path(work)/'upload'
        src.write_bytes(blob)
        for detail in (0, 1):
            subprocess.run([args.tool, 'audit', src, str(detail), out], check=True)
            check(out.read_bytes(), header, detail)
        src.write_bytes(blob[:-1] + bytes([blob[-1]^1]))
        assert subprocess.run([args.tool, 'audit', src, '1', out]).returncode == 12
        subprocess.run([args.tool, 'atlas', Path(base)/'912.dds', out], check=True)
        raw = out.read_bytes()
        assert len(raw) == 8388736 and raw[84:88] == b'DXT1'
        assert struct.unpack_from('<II',raw,12) == (4096,4096)
        print('PASS  modified model rejected, 4096 x 4096 BC1 atlas generated')


if __name__ == '__main__':
    main()
