"""
The classroom venue (`venue classroom` in viz/stage.txt): the tiered Y2E2
lecture room the bench rig lives in, modeled from photos. All sizes are
estimates. The room is symmetric about x = 0.

Coordinates are ptcviz's (meters; x to the right seen from the seats, y up,
z from the front wall toward the back), converted to Blender's with B().

  front wall  z = -D/2: whiteboards over a tan wainscot, a projection screen
              in the middle, a glass door with an exit sign in each corner
  side walls  x = +-W/2: white, an orange acoustic panel near the front,
              two windows toward the back
  back wall   z = +D/2: a red acoustic panel
  floor       concrete at the front; curved rows (desks + chairs) rising
              RISE per row, centered on a point just in front of the front wall
  ceiling     tiles with LED panels (the house lights) and a projector
"""
import math

import bpy
from mathutils import Vector

W, D, H = 12.0, 11.0, 3.8
ZC = -4.5                                # center of the row arcs
ROWS = [3.6, 4.8, 6.0, 7.2, 8.4]         # radius where each row's tier starts
RISE = 0.2
STEP = math.radians(1.0)


def B(x, y, z):
    return Vector((x, -z, y))


def srgb(r, g, b):
    """0-255 sRGB to linear"""
    def f(c):
        c /= 255
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return (f(r), f(g), f(b))


class Mesh:
    """faces in ptcviz coordinates, emitted as one object"""

    def __init__(self):
        self.v, self.f = [], []

    def quad(self, *pts):
        n = len(self.v)
        self.v += [B(*p) for p in pts]
        self.f.append(tuple(range(n, n + len(pts))))

    def box(self, c, u, v, w, hu, hv, hw):
        """box at c with half sizes along the unit vectors u, v, w"""
        c, u, v, w = (Vector(t) for t in (c, u, v, w))
        n = len(self.v)
        for su in (-1, 1):
            for sv in (-1, 1):
                for sw in (-1, 1):
                    p = c + u * (su * hu) + v * (sv * hv) + w * (sw * hw)
                    self.v.append(B(p.x, p.y, p.z))
        for f in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            self.f.append(tuple(n + i for i in f))

    def abox(self, x0, y0, z0, x1, y1, z1):
        """axis-aligned box between two corners"""
        self.box(((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2), (1, 0, 0), (0, 1, 0), (0, 0, 1),
                 abs(x1 - x0) / 2, abs(y1 - y0) / 2, abs(z1 - z0) / 2)

    def emit(self, name, col, mat):
        me = bpy.data.meshes.new(name)
        me.from_pydata(self.v, [], self.f)
        me.materials.append(mat)
        o = bpy.data.objects.new(name, me)
        col.objects.link(o)
        return o


def r_max(a):
    """distance from the arc center to the walls at angle a (0 = toward the back)"""
    s, c = math.sin(a), math.cos(a)
    r = 1e9
    if abs(s) > 1e-6:
        r = min(r, (W / 2) / abs(s))
    if c > 1e-6:
        r = min(r, (D / 2 - ZC) / c)
    return r


def polar(r, a, y):
    return (r * math.sin(a), y, ZC + r * math.cos(a))


def tiers(carpet, riser):
    n = int(math.pi / STEP)
    for i, r0 in enumerate(ROWS):
        r1 = ROWS[i + 1] if i + 1 < len(ROWS) else 1e9
        h = i * RISE + 0.002
        for k in range(n):
            a0, a1 = -math.pi / 2 + k * STEP, -math.pi / 2 + (k + 1) * STEP
            m0, m1 = r_max(a0), r_max(a1)
            if r0 >= m0 and r0 >= m1:
                continue
            ri0, ri1 = min(r0, m0), min(r0, m1)
            ro0, ro1 = min(r1, m0), min(r1, m1)
            carpet.quad(polar(ri0, a0, h), polar(ri1, a1, h), polar(ro1, a1, h), polar(ro0, a0, h))
            if i:
                riser.quad(polar(ri0, a0, h - RISE), polar(ri1, a1, h - RISE), polar(ri1, a1, h), polar(ri0, a0, h))


def desks_and_chairs(wood, seat, metal):
    for i, r in enumerate(ROWS):
        h = i * RISE
        # desk: a curved counter with a modesty panel, clear of the side aisles
        ri, ro = r + 0.05, r + 0.52
        amax = math.asin(min(1.0, (W / 2 - 1.1) / ro))
        n = max(1, int(2 * amax / STEP))
        for k in range(n):
            a0, a1 = -amax + 2 * amax * k / n, -amax + 2 * amax * (k + 1) / n
            top, bot = h + 0.76, h + 0.72
            wood.quad(polar(ri, a0, top), polar(ri, a1, top), polar(ro, a1, top), polar(ro, a0, top))
            wood.quad(polar(ri, a0, bot), polar(ro, a0, bot), polar(ro, a1, bot), polar(ri, a1, bot))
            wood.quad(polar(ri, a0, h), polar(ri, a1, h), polar(ri, a1, top), polar(ri, a0, top))
            wood.quad(polar(ro, a0, bot), polar(ro, a1, bot), polar(ro, a1, top), polar(ro, a0, top))
        for a in (-amax, amax):
            wood.quad(polar(ri, a, h), polar(ri, a, top), polar(ro, a, top), polar(ro, a, bot))
        # chairs behind the desk, facing the front
        rc = r + 0.95
        amax = math.asin(min(1.0, (W / 2 - 1.2) / rc))
        count = int(2 * amax * rc / 0.68)
        for k in range(count + 1):
            a = -amax + (2 * amax * k / count if count else amax)
            out = Vector((math.sin(a), 0, math.cos(a)))  # toward the back
            side = Vector((math.cos(a), 0, -math.sin(a)))
            up = Vector((0, 1, 0))
            base = Vector(polar(rc, a, h))
            seat.box(base + up * 0.46, side, up, out, 0.23, 0.035, 0.22)
            seat.box(base + up * 0.76 + out * 0.22, side, up, out, 0.22, 0.22, 0.025)
            metal.box(base + up * 0.22, side, up, out, 0.025, 0.22, 0.025)
            metal.box(base + up * 0.01, side, up, out, 0.25, 0.01, 0.025)


def build(col, material):
    """the room; returns (camera eye, camera target, lens mm, haze center, haze size) in Blender coords"""
    hw, hd = W / 2, D / 2
    m = {
        "concrete": material("cr concrete", srgb(110, 108, 104), rough=0.45),
        "carpet": material("cr carpet", srgb(70, 70, 72), rough=1.0),
        "riser": material("cr riser", srgb(50, 50, 52), rough=1.0),
        "tan": material("cr tan wall", srgb(214, 178, 132), rough=0.9),
        "white": material("cr white wall", srgb(225, 224, 218), rough=0.9),
        "board": material("cr whiteboard", srgb(240, 240, 238), rough=0.12),
        "screen": material("cr screen", srgb(235, 235, 235), rough=1.0),
        "dark": material("cr bronze", srgb(48, 38, 32), rough=0.5),
        "glass": material("cr glass", srgb(20, 24, 28), rough=0.05),
        "orange": material("cr orange panel", srgb(170, 80, 45), rough=1.0),
        "red": material("cr red panel", srgb(150, 45, 35), rough=1.0),
        "wood": material("cr bamboo", srgb(222, 196, 150), rough=0.5),
        "seat": material("cr seat", srgb(160, 82, 45), rough=0.6),
        "metal": material("cr metal", srgb(150, 150, 155), rough=0.3),
        "ceiling": material("cr ceiling", srgb(235, 235, 232), rough=1.0),
        "panel": material("cr house light", srgb(255, 250, 240), emission=True),
        "exit": material("cr exit sign", srgb(255, 30, 20), emission=True),
    }
    ex = m["exit"].node_tree.nodes.get("Emission")
    if ex:
        ex.inputs["Strength"].default_value = 6
    parts = {k: Mesh() for k in m}

    # shell
    parts["concrete"].quad((-hw, 0, -hd), (hw, 0, -hd), (hw, 0, hd), (-hw, 0, hd))
    parts["ceiling"].quad((-hw, H, -hd), (-hw, H, hd), (hw, H, hd), (hw, H, -hd))
    parts["tan"].quad((-hw, 0, -hd), (-hw, H, -hd), (hw, H, -hd), (hw, 0, -hd))
    for s in (-1, 1):
        x = s * hw
        parts["white"].quad((x, 0, -hd), (x, H, -hd), (x, H, hd), (x, 0, hd))
    parts["white"].quad((-hw, 0, hd), (hw, 0, hd), (hw, H, hd), (-hw, H, hd))

    tiers(parts["carpet"], parts["riser"])
    desks_and_chairs(parts["wood"], parts["seat"], parts["metal"])

    # front wall: whiteboards, tray, screen, speakers
    fz = -hd + 0.02
    parts["board"].abox(-4.2, 0.85, fz, 4.2, 2.15, fz + 0.03)
    parts["metal"].abox(-4.2, 0.82, fz, 4.2, 0.86, fz + 0.09)
    parts["screen"].abox(-1.9, 1.75, -hd + 0.25, 1.9, 3.65, -hd + 0.26)
    parts["dark"].abox(-2.0, 3.65, -hd + 0.15, 2.0, 3.8, -hd + 0.35)
    parts["dark"].abox(-1.9, 1.72, -hd + 0.24, 1.9, 1.76, -hd + 0.27)
    for s in (-1, 1):
        parts["white"].abox(s * 2.6 - 0.15, 2.7, fz, s * 2.6 + 0.15, 3.1, fz + 0.25)
        # door corner: bronze frame, glass door and sidelight, exit sign
        x0, x1 = sorted((s * 4.45, s * 5.95))
        parts["dark"].abox(x0, 0, fz, x1, 3.0, fz + 0.06)
        dx0, dx1 = sorted((s * 4.6, s * 5.5))
        parts["glass"].abox(dx0, 0.05, fz + 0.06, dx1, 2.3, fz + 0.08)
        gx0, gx1 = sorted((s * 5.6, s * 5.85))
        parts["glass"].abox(gx0, 0.05, fz + 0.06, gx1, 2.85, fz + 0.08)
        parts["glass"].abox(dx0, 2.4, fz + 0.06, dx1, 2.85, fz + 0.08)
        ex0, ex1 = sorted((s * 4.85, s * 5.25))
        parts["exit"].abox(ex0, 3.1, fz, ex1, 3.3, fz + 0.08)
        # side walls: orange panel near the front, two windows toward the back
        wx = s * (hw - 0.02)
        x0, x1 = sorted((wx, wx - s * 0.05))
        parts["orange"].abox(x0, 1.0, -4.6, x1, 2.7, -2.4)
        for z0, z1 in ((0.6, 2.4), (3.2, 5.0)):
            parts["dark"].abox(x0, 1.25, z0 - 0.08, x1, 3.45, z1 + 0.08)
            gx0, gx1 = sorted((wx - s * 0.05, wx - s * 0.07))
            parts["glass"].abox(gx0, 1.33, z0, gx1, 3.37, z1)
            parts["dark"].abox(gx0 - 0.01, 2.6, z0, gx1 + 0.01, 2.66, z1)
            parts["dark"].abox(gx0 - 0.01, 1.33, (z0 + z1) / 2 - 0.03, gx1 + 0.01, 3.37, (z0 + z1) / 2 + 0.03)
    # back wall: red panel above the top row
    top = (len(ROWS) - 1) * RISE
    parts["red"].abox(-4.0, top + 0.5, hd - 0.05, 4.0, top + 2.1, hd - 0.02)
    # lectern, ceiling projector, house light panels
    parts["white"].abox(0.5, 0, -3.95, 2.0, 0.95, -3.35)
    parts["metal"].abox(-0.03, 3.45, 0.47, 0.03, H, 0.53)
    parts["white"].abox(-0.25, 3.28, 0.3, 0.25, 3.45, 0.7)
    for x in (-3.6, -1.2, 1.2, 3.6):
        for z in (-4.0, -1.5, 1.0, 3.5):
            parts["panel"].quad((x - 0.3, H - 0.01, z - 0.6), (x + 0.3, H - 0.01, z - 0.6),
                                (x + 0.3, H - 0.01, z + 0.6), (x - 0.3, H - 0.01, z + 0.6))

    for k, p in parts.items():
        if p.f:
            o = p.emit("classroom " + k, col, m[k])
            if k == "panel":
                o.visible_shadow = False
    glass = m["glass"].node_tree.nodes.get("Principled BSDF")
    if glass:
        for name in ("Transmission Weight", "Transmission"):
            if name in glass.inputs:
                glass.inputs[name].default_value = 0.9
                break

    eye, at = B(0, top + 1.5, hd - 0.6), B(0, 1.5, -hd)
    return eye, at, 16, B(0, H / 2, 0), (W, D, H)


def set_house(v):
    mat = bpy.data.materials.get("cr house light")
    if mat:
        e = mat.node_tree.nodes.get("Emission")
        if e:
            e.inputs["Strength"].default_value = 12 * v
