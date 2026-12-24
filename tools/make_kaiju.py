#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build data/models/kaiju.*, a giant lizard for typhoonfly.

Usage: make_kaiju.py DIRECTORY. Units are meters, Y is up, it faces Z.
"""

import math
import random
import struct
import sys
import zlib
from pathlib import Path

SIDES = 28
SCALE = 10  # everything below is for a height of 97 m


def add(a, b): return tuple(x + y for x, y in zip(a, b))
def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def mul(a, s): return tuple(x * s for x in a)
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def norm(a): return mul(a, 1 / (math.sqrt(dot(a, a)) or 1))


class Obj:
    def __init__(self):
        self.lines = ["# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>",
                      "# SPDX-License-Identifier: GPL-3.0-or-later",
                      "# Made by tools/make_kaiju.py", "mtllib kaiju.mtl"]
        self.count = [0, 0, 0]

    def put(self, kind, values):
        if kind == "v": values = mul(values, SCALE)
        if kind == "vt": values = mul(values, 4)  # small scales make it look big
        self.lines.append(kind + " " + " ".join(f"{v:.3f}" for v in values))
        index = ("v", "vt", "vn").index(kind)
        self.count[index] += 1
        return self.count[index]

    def part(self, name): self.lines.append("o " + name)
    def material(self, name): self.lines.append("usemtl " + name)

    def grid(self, rows, uvs, center):
        """Smooth surface through rows of points, center(i) is inside of it"""
        ids = []
        for i, row in enumerate(rows):
            line = []
            for j, p in enumerate(row):
                before, after = rows[max(i - 1, 0)][j], rows[min(i + 1, len(rows) - 1)][j]
                last = len(row) - 1
                left, right = row[j - 1 if j else last - 1], row[j + 1 if j < last else 1]
                n = norm(cross(sub(after, before), sub(right, left)))
                if dot(n, sub(p, center(i))) < 0: n = mul(n, -1)
                line.append((self.put("v", p), self.put("vt", uvs[i][j]), self.put("vn", n), p))
            ids.append(line)
        for i in range(len(ids) - 1):
            for j in range(len(ids[i]) - 1):
                quad = [ids[i][j], ids[i][j + 1], ids[i + 1][j + 1], ids[i + 1][j]]
                n = cross(sub(quad[1][3], quad[0][3]), sub(quad[3][3], quad[0][3]))
                if dot(n, n) < 1e-9: n = cross(sub(quad[2][3], quad[1][3]), sub(quad[3][3], quad[1][3]))
                middle = mul(add(add(quad[0][3], quad[1][3]), add(quad[2][3], quad[3][3])), 0.25)
                if dot(n, sub(middle, mul(add(center(i), center(i + 1)), 0.5))) < 0: quad.reverse()
                self.lines.append("f " + " ".join(f"{a}/{b}/{c}" for a, b, c, _ in quad))

    def flat(self, triangles):
        for points in triangles:
            ids = [self.put("v", p) for p in points]
            self.lines.append("f " + " ".join(map(str, ids)))

    def cone(self, base, tip, radius):
        axis = norm(sub(tip, base))
        side = norm(cross(axis, (0, 0, 1) if abs(axis[2]) < 0.9 else (1, 0, 0)))
        other = cross(axis, side)
        ring = [add(base, add(mul(side, radius * math.cos(a)), mul(other, radius * math.sin(a))))
                for a in (2 * math.pi * k / 6 for k in range(6))]
        self.flat([(ring[k], ring[(k + 1) % 6], tip) for k in range(6)])


def smooth(points, steps):
    """Catmull-Rom spline through (center, side radius, other radius)"""
    flat = [(*c, a, b) for c, a, b in points]
    flat = [flat[0]] + flat + [flat[-1]]
    result = []
    for i in range(1, len(flat) - 2):
        for s in range(steps):
            t = s / steps
            result.append(tuple(0.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t
                                       + (3 * p1 - p0 - 3 * p2 + p3) * t ** 3)
                                for p0, p1, p2, p3 in zip(*flat[i - 1:i + 3])))
    result.append(flat[-2])
    return [(r[:3], max(r[3], 0.05), max(r[4], 0.05)) for r in result]


def tube(obj, points, steps=4, rough=0.05, seed=1):
    """Closed tube, returns the path with the direction of its back"""
    path = smooth(points, steps)
    rng = random.Random(seed)
    # Round ends
    first, last = path[0], path[-1]
    ahead, behind = norm(sub(path[1][0], first[0])), norm(sub(last[0], path[-2][0]))
    def cap(end, direction):
        reach = min(end[1], end[2]) * 0.6
        return [(add(end[0], mul(direction, reach * math.sin(a))), end[1] * math.cos(a) + 0.01, end[2] * math.cos(a) + 0.01)
                for a in (math.pi / 2 * k / 3 for k in (3, 2, 1))]
    path = cap(first, mul(ahead, -1)) + path + cap(last, behind)[::-1]

    rows, uvs, backs, length = [], [], [], 0
    for i, (center, a, b) in enumerate(path):
        tangent = norm(sub(path[min(i + 1, len(path) - 1)][0], path[max(i - 1, 0)][0]))
        side = norm(sub((1, 0, 0), mul(tangent, tangent[0])))
        back = cross(side, tangent)
        if i: length += math.dist(center, path[i - 1][0])
        ring = []
        for j in range(SIDES):
            angle = 2 * math.pi * j / SIDES
            r = 1 + rng.uniform(-rough, rough)
            ring.append(add(center, add(mul(side, a * r * math.sin(angle)), mul(back, b * r * math.cos(angle)))))
        rows.append(ring + ring[:1])
        around = max(1, round((a + b) * math.pi / 12))
        uvs.append([(around * j / SIDES, length / 12) for j in range(SIDES + 1)])
        backs.append((center, back, b, tangent))
    obj.grid(rows, uvs, lambda i: path[i][0])
    return backs[3:-3]


OUTLINE = [(-0.42, -0.15), (-0.62, 0.30), (-0.38, 0.36), (-0.52, 0.72), (-0.20, 0.70), (0.0, 1.15),
           (0.18, 0.74), (0.46, 0.80), (0.36, 0.42), (0.60, 0.30), (0.42, -0.15)]


def plate(obj, base, up, along, size, lean=0.0):
    """Jagged plate on the back"""
    side = norm(cross(up, along))
    up = norm(add(up, mul(side, lean)))
    outline = [add(base, add(mul(along, x * size), mul(up, y * size))) for x, y in OUTLINE]
    middle = add(base, mul(up, 0.35 * size))
    thick = mul(norm(cross(up, along)), 0.09 * size)
    for sign in (1, -1):
        center = add(middle, mul(thick, sign))
        triangles = []
        for k, p in enumerate(outline):
            q = outline[(k + 1) % len(outline)]
            n = cross(sub(q, p), sub(center, p))
            triangles.append((p, q, center) if dot(n, thick) * sign > 0 else (q, p, center))
        obj.flat(triangles)


def ball(obj, center, radius):
    rows = [[add(center, (radius * math.sin(a) * math.sin(b), radius * math.cos(a), radius * math.sin(a) * math.cos(b)))
             for b in (2 * math.pi * j / 10 for j in range(11))] for a in (math.pi * i / 6 for i in range(7))]
    obj.grid(rows, [[(0, 0)] * 11] * 7, lambda i: center)


def build():
    obj, joints = Obj(), []
    def part(name, parent, pivot):
        obj.part(name)
        joints.append(f"joint {name} {parent} " + " ".join(f"{v * SCALE:g}" for v in pivot))

    part("body", "-", (0, 38, -4))
    obj.material("hide")
    spine = tube(obj, [((0, 33, -9), 13, 12), ((0, 42, -4), 17, 16), ((0, 53, 1), 17.5, 16), ((0, 64, 3), 16, 13.5),
                       ((0, 73, 3), 13, 11), ((0, 80, 4), 8.5, 9), ((0, 87, 7), 6.5, 7.5)], seed=1)
    obj.material("belly")
    tube(obj, [((0, 38, 6), 9, 6), ((0, 48, 11), 11, 7), ((0, 60, 11), 10, 7), ((0, 71, 9), 7, 6), ((0, 80, 9), 4.5, 5)], seed=2)
    obj.material("plate")
    for k, size in zip(range(2, len(spine) - 1, 3), (9, 12, 15, 17, 14, 10, 7, 5)):
        center, back, radius, tangent = spine[k]
        if back[2] > 0: back = mul(back, -1)
        plate(obj, add(center, mul(back, radius)), back, tangent, size)
        for x in (-1, 1):
            foot = add(center, add(mul(back, radius * 0.88), (x * radius * 0.45, 0, 0)))
            plate(obj, foot, norm(add(back, (x * 0.35, 0, 0))), tangent, size * 0.5)

    part("head", "body", (0, 86, 7))
    obj.material("hide")
    tube(obj, [((0, 89, 4), 5.5, 5.5), ((0, 92, 9), 6.4, 5.6), ((0, 93, 14), 6, 4.8), ((0, 91.8, 20), 4.7, 3.2), ((0, 90.8, 25), 3.2, 2.1)], seed=3)
    for x in (-1, 1): tube(obj, [((x * 4, 96.2, 9), 1.4, 1), ((x * 4.6, 96.4, 14), 1.8, 1.1), ((x * 4, 94.8, 18), 1, 0.7)], seed=4)
    obj.material("eye")
    for x in (-1, 1): ball(obj, (x * 5, 94.6, 15.2), 1.15)
    obj.material("tooth")
    for x in (-1, 1):
        for z, w in ((13, 4.9), (15.5, 4.7), (18, 4.2), (20.5, 3.7), (23, 3.0), (25, 2.0)):
            obj.cone((x * w, 89.8, z), (x * w, 87.6, z + 0.3), 0.55)

    part("jaw", "head", (0, 88.5, 9))
    obj.material("hide")
    tube(obj, [((0, 87.6, 7), 5.2, 2.6), ((0, 87, 13), 4.9, 2), ((0, 86.8, 19), 3.8, 1.6), ((0, 86.9, 24), 2.4, 1.1)], seed=5)
    obj.material("mouth")
    tube(obj, [((0, 88.5, 9), 3.6, 0.9), ((0, 88.2, 15), 3.2, 0.8), ((0, 88, 21), 1.8, 0.5)], seed=6)
    obj.material("tooth")
    for x in (-1, 1):
        for z, w in ((14.2, 4.2), (17, 3.8), (19.5, 3.2), (22, 2.5)):
            obj.cone((x * w, 87.6, z), (x * w, 89.4, z + 0.2), 0.45)

    for name, x in (("leg_l", 1), ("leg_r", -1)):
        part(name, "-", (x * 12, 38, -3))
        obj.material("hide")
        tube(obj, [((x * 11, 40, -4), 9, 11), ((x * 13, 28, 1), 9.5, 11), ((x * 14, 17, 0), 7.2, 8), ((x * 14, 8, -3), 6.4, 7), ((x * 14, 4.2, -3), 6.8, 7)], seed=7)
        tube(obj, [((x * 14, 4, -7), 6, 3.8), ((x * 14, 3.8, 2), 7.6, 4), ((x * 14, 2.4, 10), 7, 2.4)], seed=8)
        obj.material("tooth")
        for dx in (-5, 0, 5): obj.cone((x * 14 + dx, 2.2, 10.5), (x * 14 + dx * 1.15, 0.4, 16), 1.6)

    for name, x in (("arm_l", 1), ("arm_r", -1)):
        part(name, "body", (x * 14, 70, 5))
        obj.material("hide")
        tube(obj, [((x * 12, 71, 4), 4.6, 5.4), ((x * 18, 63, 7), 4.4, 4.8), ((x * 19, 57, 12), 3.4, 3.6), ((x * 16.5, 55, 19), 2.8, 2.8), ((x * 15.5, 54, 23), 3, 2)], seed=9)
        obj.material("tooth")
        for dx in (-2, 0, 2): obj.cone((x * 15.5 + dx, 54, 24), (x * 15.5 + dx * 1.3, 51, 27.5), 0.8)

    tail = [((0, 36, -8), 13, 13), ((0, 27, -23), 11, 11), ((0, 18, -38), 9, 8.8), ((0, 11.5, -54), 7, 6.6),
            ((0, 7.5, -72), 5, 4.6), ((0, 5.5, -91), 3, 2.7), ((0, 5, -112), 0.8, 0.8)]
    for k in range(len(tail) - 1):
        part(f"tail{k + 1}", "-" if k == 0 else f"tail{k}", tail[k][0])
        obj.material("hide")
        half = tuple((a + b) / 2 for a, b in zip(tail[k][0], tail[k + 1][0]))
        path = tube(obj, [tail[k], (half, (tail[k][1] + tail[k + 1][1]) / 2, (tail[k][2] + tail[k + 1][2]) / 2), tail[k + 1]], seed=10 + k)
        obj.material("plate")
        for s in (1, 5):
            center, back, radius, tangent = path[s]
            if back[1] < 0: back = mul(back, -1)
            plate(obj, add(center, mul(back, radius)), back, tangent, max(8.5 - 1.4 * k - 0.1 * s, 1.5))
    return obj, joints


def hide_texture(size=128):
    """Scales: cells around random points, repeats in both directions"""
    rng = random.Random(5)
    points = [(rng.random(), rng.random(), rng.uniform(0.75, 1)) for _ in range(150)]
    rows = b""
    for y in range(size):
        rows += b"\0"
        for x in range(size):
            near = sorted((math.hypot((x / size - px + 0.5) % 1 - 0.5, (y / size - py + 0.5) % 1 - 0.5), shade) for px, py, shade in points)[:2]
            edge = min((near[1][0] - near[0][0]) * 45, 1)
            value = int(255 * near[0][1] * (0.35 + 0.65 * edge))
            rows += bytes((value, value, value))
    def chunk(kind, data): return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


MATERIALS = """# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
newmtl hide
Kd 0.80 0.88 0.74
map_Kd kaiju_hide.png
newmtl belly
Kd 1.00 0.93 0.72
map_Kd kaiju_hide.png
newmtl plate
Kd 0.95 0.92 0.82
newmtl tooth
Kd 0.90 0.86 0.74
newmtl mouth
Kd 0.55 0.12 0.12
newmtl eye
Ke 1.00 0.75 0.15
"""


def main():
    directory = Path(sys.argv[1])
    obj, joints = build()
    (directory / "kaiju.obj").write_text("\n".join(obj.lines) + "\n")
    (directory / "kaiju.mtl").write_text(MATERIALS)
    (directory / "kaiju.rig").write_text("# Points around which the parts turn: joint NAME PARENT X Y Z\n" + "\n".join(joints) + "\n")
    (directory / "kaiju_hide.png").write_bytes(hide_texture())


if __name__ == "__main__":
    main()
