"""
PTC stage preview in Blender: Cycles path tracing (OptiX on an RTX card) of
what host.elf sends. Same input as viz/ptcviz: Art-Net universe 0 plus the
"PTC-Viz" patch packets (viz/vizproto.h), here on UDP 6455 (host.elf sends to
both by default; $PTC_BLENDER_PORT changes it). Same stage file:
viz/stage.txt, reloaded on save.

Live, with the viewport in Rendered mode:
    viz/blender/run.sh                 (or: blender --python viz/blender/ptc_live.py)
A still of the current look, without the UI:
    viz/blender/run.sh --render out.png [--samples 256] [--wait 2]

The scene: a stage floor (a bit glossy), house floor, back wall, haze filling
the room (a Principled Volume), truss bars, and per patched channel a body,
a glowing lens and a spot light set from its DMX every 1/30 s. Blender is
Z-up: ptcviz's (x, y, z) is Blender's (x, -z, y), so the audience looks
toward +Y. Tune haze and power in the sidebar (N) > PTC tab.
"""
import math
import os
import socket
import struct
import sys
import time

import bpy
from mathutils import Matrix, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import classroom  # noqa: E402

PORT = int(os.environ.get("PTC_BLENDER_PORT", "6455"))
HERE = os.path.dirname(os.path.abspath(__file__))
STAGE = os.path.join(HERE, "..", "stage.txt")
MAGIC = b"PTC-Viz\0"
HDR = 17
O_DIM, O_RED, O_GREEN, O_BLUE, O_WHITE, O_PAN, O_TILT, O_FOCUS = range(8)


def B(x, y, z):
    """ptcviz coordinates (y up, z downstage) to Blender (z up, -y downstage)"""
    return Vector((x, -z, y))


# ------------------------------------------------------------------ input


class Input:
    def __init__(self, port):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("0.0.0.0", port))
        self.sock.setblocking(False)
        self.dmx = bytearray(512)
        self.dmx_seq = 0  # bumped when the DMX changes
        self.dmx_ms = 0
        self.patch = []  # list of fixture dicts
        self.gen = None
        self._stage_gen, self._parts, self._seen = None, 0, {}
        print("[ptc] listening for Art-Net on UDP %d" % port)

    def poll(self):
        while True:
            try:
                p = self.sock.recv(2048)
            except (BlockingIOError, InterruptedError):
                return
            if len(p) >= 18 and p[:8] == b"Art-Net\0" and p[8] == 0 and p[9] == 0x50:
                if p[14] or p[15]:
                    continue
                n = min((p[16] << 8) | p[17], 512, len(p) - 18)
                if self.dmx[:n] != p[18:18 + n]:
                    self.dmx[:n] = p[18:18 + n]
                    self.dmx_seq += 1
                self.dmx_ms = time.monotonic()
            elif len(p) >= HDR and p[:8] == MAGIC:
                self._patch_part(p)

    def _patch_part(self, p):
        if p[8] != 1:
            return
        gen = struct.unpack_from("<I", p, 9)[0]
        part, parts, n = p[13], p[14], struct.unpack_from("<H", p, 15)[0]
        if not parts or part >= parts or gen == self.gen:
            return
        if gen != self._stage_gen or parts != self._parts:
            self._stage_gen, self._parts, self._seen = gen, parts, {}
        recs, at = [], HDR
        for _ in range(n):
            if at + 29 > len(p):
                return
            v = struct.unpack_from("<14H", p, at)
            at += 28
            nw = p[at]
            at += 1
            if at + 4 * nw > len(p):
                return
            wheel = [tuple(p[at + 4 * k:at + 4 * k + 4]) for k in range(nw)]
            at += 4 * nw
            recs.append(dict(chan=v[0], addr=v[1], count=v[2], off=list(v[3:11]),
                             pan_range=v[11], tilt_range=v[12], wheel_off=v[13], wheel=wheel))
        self._seen[part] = recs
        if len(self._seen) == self._parts:
            self.patch = [r for k in range(self._parts) for r in self._seen[k]]
            self.gen = gen
            print("[ptc] patch: %d fixtures" % len(self.patch))


# ------------------------------------------------------------------ stage file


class Stage:
    def __init__(self, path):
        self.path = path
        self.mtime = None
        self.w, self.d, self.h = 12.0, 8.0, 6.0
        self.venue = "stage"
        self.places = {}

    def changed(self):
        try:
            m = os.stat(self.path).st_mtime
        except OSError:
            m = None
        return m != self.mtime

    def load(self):
        self.places = {}
        self.venue = "stage"
        try:
            self.mtime = os.stat(self.path).st_mtime
            lines = open(self.path).read().splitlines()
        except OSError:
            self.mtime = None
            return
        for ln, line in enumerate(lines, 1):
            t = line.split("#")[0].split()
            if not t:
                continue
            try:
                if t[0] == "venue":
                    self.venue = t[1]
                    continue
                if t[0] == "stage":
                    self.w, self.d, self.h = map(float, t[1:4])
                    continue
                pl = dict(pos=(float(t[1]), float(t[2]), float(t[3])), floor=False, rot=0.0,
                          aim=None, beam=(6.0, 40.0))
                i = 4
                while i < len(t):
                    if t[i] == "floor":
                        pl["floor"] = True
                    elif t[i] == "hang":
                        pl["floor"] = False
                    elif t[i] == "rot":
                        pl["rot"] = float(t[i + 1])
                        i += 1
                    elif t[i] == "aim":
                        pl["aim"] = tuple(map(float, t[i + 1:i + 4]))
                        i += 3
                    elif t[i] == "beam":
                        lo = float(t[i + 1])
                        hi = lo
                        if i + 2 < len(t) and t[i + 2].replace(".", "", 1).isdigit():
                            hi = float(t[i + 2])
                            i += 1
                        pl["beam"] = (lo, hi)
                        i += 1
                    i += 1
                self.places[int(t[0])] = pl
            except (ValueError, IndexError):
                print("[ptc] %s:%d: can't read: %s" % (self.path, ln, line))
        print("[ptc] stage %s: %d placed" % (self.path, len(self.places)))


# ------------------------------------------------------------------ decoding


def decode(f, dmx, pl):
    """(color, level, direction in ptcviz coords, beam full angle in degrees, is mover)"""

    def slot(off):
        if not off:
            return None
        a = f["addr"] - 1 + off - 1
        return dmx[a] if 0 <= a < 512 else None

    off = f["off"]
    dim = slot(off[O_DIM])
    rgbw = [slot(off[k]) for k in (O_RED, O_GREEN, O_BLUE, O_WHITE)]
    wheel = slot(f["wheel_off"]) if f["wheel_off"] else None
    c = (1.0, 1.0, 1.0)
    if any(v is not None for v in rgbw):
        r, g, b, w = [(v or 0) / 255 for v in rgbw]
        c = (r + w, g + w, b + w)
    elif wheel is not None and f["wheel"]:
        best = None
        for e in f["wheel"]:
            if e[0] <= wheel and (best is None or e[0] > best[0]):
                best = e
        best = best or f["wheel"][0]
        c = (best[1] / 255, best[2] / 255, best[3] / 255)
    mx = max(c)
    if mx > 1:
        c = tuple(v / mx for v in c)
    level = dim / 255 if dim is not None else (1.0 if mx > 0 else 0.0)

    pan, tilt = slot(off[O_PAN]), slot(off[O_TILT])
    mover = pan is not None or tilt is not None
    x, y, z = pl["pos"]
    if mover:
        ph = (pan / 255 - 0.5) * (f["pan_range"] or 540) if pan is not None else 0.0
        th = (tilt / 255 - 0.5) * (f["tilt_range"] or 270) if tilt is not None else 0.0
        ph, th = math.radians(ph + pl["rot"]), math.radians(th)
        d = (math.sin(th) * math.sin(ph), math.cos(th), math.sin(th) * math.cos(ph))
        if not pl["floor"]:
            d = (-d[0], -d[1], d[2])
    else:
        ax, ay, az = pl["aim"] or (x, 0.0, z - 3)
        d = (ax - x, ay - y, az - z)
    lo, hi = pl["beam"]
    focus = slot(off[O_FOCUS])
    beam = lo + (hi - lo) * focus / 255 if focus is not None else (lo + hi) / 2
    return c, level, d, beam, mover


# ------------------------------------------------------------------ scene


def collection(name):
    col = bpy.data.collections.get(name)
    if not col:
        col = bpy.data.collections.new(name)
        bpy.context.scene.collection.children.link(col)
    return col


def clear(col):
    for o in list(col.objects):
        data = o.data
        bpy.data.objects.remove(o, do_unlink=True)
        if data is not None and data.users == 0:
            if isinstance(data, bpy.types.Mesh):
                bpy.data.meshes.remove(data)
            elif isinstance(data, bpy.types.Light):
                bpy.data.lights.remove(data)


def material(name, color=(0.5, 0.5, 0.5), rough=0.8, emission=False, volume=False):
    m = bpy.data.materials.get(name)
    if m:
        return m
    m = bpy.data.materials.new(name)
    try:
        m.use_nodes = True
    except AttributeError:
        pass
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    if volume:
        v = nt.nodes.new("ShaderNodeVolumePrincipled")
        v.inputs["Density"].default_value = 0.03
        v.inputs["Anisotropy"].default_value = 0.4
        v.inputs["Color"].default_value = (1, 1, 1, 1)
        nt.links.new(v.outputs[0], out.inputs["Volume"])
    elif emission:
        e = nt.nodes.new("ShaderNodeEmission")
        e.inputs["Color"].default_value = (*color, 1)
        e.inputs["Strength"].default_value = 0
        nt.links.new(e.outputs[0], out.inputs["Surface"])
    else:
        b = nt.nodes.new("ShaderNodeBsdfPrincipled")
        b.inputs["Base Color"].default_value = (*color, 1)
        b.inputs["Roughness"].default_value = rough
        nt.links.new(b.outputs[0], out.inputs["Surface"])
    return m


def box(name, col, size, mat):
    """a mesh box of full size (sx, sy, sz) centered on its origin"""
    sx, sy, sz = (s / 2 for s in size)
    v = [(x * sx, y * sy, z * sz) for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)]
    f = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    me = bpy.data.meshes.new(name)
    me.from_pydata(v, [], f)
    me.materials.append(mat)
    o = bpy.data.objects.new(name, me)
    col.objects.link(o)
    return o


def plane(name, col, corners, mat):
    me = bpy.data.meshes.new(name)
    me.from_pydata(corners, [], [(0, 1, 2, 3)])
    me.materials.append(mat)
    o = bpy.data.objects.new(name, me)
    col.objects.link(o)
    return o


VENUES = {"classroom": classroom}
view = None  # camera eye, target, lens (Blender coordinates)


def build_stage(st):
    global view
    col = collection("PTC Stage")
    clear(col)
    venue = VENUES.get(st.venue)
    if venue:
        eye, at, lens, hc, hs = venue.build(col, material)
        haze = box("haze", col, hs, material("ptc haze", volume=True))
        haze.location = hc
        view = (eye, at, lens)
        set_haze(bpy.context.scene.ptc_haze)
        venue.set_house(bpy.context.scene.ptc_house)
        return
    if st.venue != "stage":
        print("[ptc] unknown venue %s: the plain stage" % st.venue)
    view = None
    hw, hd = st.w / 2, st.d / 2
    floor = material("ptc floor", (0.09, 0.09, 0.1), rough=0.35)
    house = material("ptc house", (0.04, 0.04, 0.045), rough=0.9)
    wall = material("ptc wall", (0.35, 0.35, 0.37), rough=0.95)
    plane("stage floor", col, [B(-hw, 0, -hd), B(hw, 0, -hd), B(hw, 0, hd), B(-hw, 0, hd)], floor)
    plane("stage lip", col, [B(-hw, -1, hd), B(hw, -1, hd), B(hw, 0, hd), B(-hw, 0, hd)], house)
    plane("house floor", col, [B(-hw - 8, -1, hd), B(hw + 8, -1, hd), B(hw + 8, -1, hd + 14), B(-hw - 8, -1, hd + 14)], house)
    plane("back wall", col, [B(-hw - 8, 0, -hd), B(-hw - 8, 10, -hd), B(hw + 8, 10, -hd), B(hw + 8, 0, -hd)], wall)
    plane("wall left", col, [B(-hw - 8, -1, -hd), B(-hw - 8, -1, hd + 14), B(-hw - 8, 10, hd + 14), B(-hw - 8, 10, -hd)], house)
    plane("wall right", col, [B(hw + 8, -1, -hd), B(hw + 8, 10, -hd), B(hw + 8, 10, hd + 14), B(hw + 8, -1, hd + 14)], house)
    haze = box("haze", col, (st.w + 16, st.d + 14, 11), material("ptc haze", volume=True))
    haze.location = Vector((0, hd - (st.d + 14) / 2, 4.5))  # the whole room, back wall to the house
    set_haze(bpy.context.scene.ptc_haze)


def set_haze(v):
    m = bpy.data.materials.get("ptc haze")
    if m:
        for n in m.node_tree.nodes:
            if n.bl_idname == "ShaderNodeVolumePrincipled":
                n.inputs["Density"].default_value = v
    ob = bpy.data.objects.get("haze")
    if ob:
        ob.hide_render = ob.hide_viewport = v <= 0


def set_house(v):
    for venue in VENUES.values():
        venue.set_house(v)


class Rig:
    def __init__(self):
        self.fix = []  # per fixture: dict(f, pl, head, lens, light, mat, last)

    def build(self, patch, st):
        col = collection("PTC Rig")
        clear(col)
        for m in [m for m in bpy.data.materials if m.name.startswith("ptc lens ")]:
            bpy.data.materials.remove(m)
        body = material("ptc body", (0.03, 0.03, 0.035), rough=0.5)
        truss = material("ptc truss", (0.5, 0.5, 0.52), rough=0.4)
        self.fix = []
        auto = [f for f in patch if f["chan"] not in st.places]
        spacing = min(1.2, (st.w - 1) / (len(auto) - 1)) if len(auto) > 1 else 0
        ax = -spacing * (len(auto) - 1) / 2
        rows = {}
        for f in patch:
            pl = st.places.get(f["chan"])
            if not pl:
                pl = dict(pos=(ax, st.h, st.d / 4), floor=False, rot=0.0, aim=None, beam=(6.0, 40.0))
                ax += spacing
            x, y, z = pl["pos"]
            if not pl["floor"]:
                rows.setdefault((round(y, 2), round(z, 2)), []).append(x)
            axis = Vector((0, 0, 1)) if pl["floor"] else Vector((0, 0, -1))
            mount = B(x, y, z)
            base = box("%d base" % f["chan"], col, (0.4, 0.32, 0.12), body)
            base.location = mount + axis * 0.06
            head = box("%d head" % f["chan"], col, (0.24, 0.24, 0.32), body)
            lmat = material("ptc lens %d" % f["chan"], (1, 1, 1), emission=True)
            lens = box("%d lens" % f["chan"], col, (0.18, 0.18, 0.01), lmat)
            lens.visible_shadow = False
            ld = bpy.data.lights.new("%d spot" % f["chan"], "SPOT")
            ld.shadow_soft_size = 0.05
            ld.spot_blend = 0.15
            light = bpy.data.objects.new("%d spot" % f["chan"], ld)
            col.objects.link(light)
            self.fix.append(dict(f=f, pl=pl, mount=mount, axis=axis, head=head, lens=lens,
                                 light=light, mat=lmat, last=None))
        for (y, z), xs in rows.items():
            bar = box("truss %.1f %.1f" % (y, z), col, (max(xs) - min(xs) + 1.2, 0.3, 0.3), truss)
            bar.location = B((max(xs) + min(xs)) / 2, y + 0.15, z)

    def apply(self, dmx, power):
        for fx in self.fix:
            c, level, d, beam, mover = decode(fx["f"], dmx, fx["pl"])
            state = (c, level, d, beam, power)
            if state == fx["last"]:
                continue  # leave Cycles converging
            fx["last"] = state
            dirv = B(*d).normalized()
            rot = dirv.to_track_quat("-Z", "Y").to_matrix().to_4x4()
            head_c = fx["mount"] + fx["axis"] * (0.35 if mover else 0.2)
            fx["head"].matrix_world = Matrix.Translation(head_c) @ rot
            fx["lens"].matrix_world = Matrix.Translation(head_c + dirv * 0.165) @ rot
            fx["light"].matrix_world = Matrix.Translation(head_c + dirv * 0.2) @ rot
            half = math.radians(beam / 2)
            # the same lamp into a narrower beam is brighter on stage
            spread = min((1 - math.cos(math.radians(12.5))) / (1 - math.cos(half)), 8)
            ld = fx["light"].data
            ld.color = c
            ld.energy = power * level * spread
            ld.spot_size = math.radians(beam)
            fx["light"].hide_render = fx["light"].hide_viewport = level <= 0.002
            em = fx["mat"].node_tree.nodes.get("Emission")
            if em:
                em.inputs["Color"].default_value = (*c, 1)
                em.inputs["Strength"].default_value = 40 * level


# ------------------------------------------------------------------ setup


def setup_render(scene, samples):
    scene.render.engine = "CYCLES"
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("OPTIX", "CUDA"):
        try:
            prefs.compute_device_type = kind
            prefs.get_devices()
            gpus = [d for d in prefs.devices if d.type == kind]
            if gpus:
                for d in prefs.devices:
                    d.use = d.type == kind
                scene.cycles.device = "GPU"
                print("[ptc] rendering on", ", ".join(d.name for d in gpus), "(%s)" % kind)
                break
        except TypeError:
            continue
    cy = scene.cycles
    cy.samples = samples
    cy.preview_samples = 0  # keep refining while the look holds
    cy.use_denoising = True
    cy.use_preview_denoising = True
    for attr, val in (("denoiser", "OPTIX"), ("preview_denoiser", "OPTIX"),
                      ("max_bounces", 6), ("volume_bounces", 1)):
        try:
            setattr(cy, attr, val)
        except (AttributeError, TypeError):
            pass
    scene.render.resolution_x, scene.render.resolution_y = 1920, 1080
    scene.view_settings.view_transform = "AgX"
    scene.world = scene.world or bpy.data.worlds.new("World")
    w = scene.world
    try:
        w.use_nodes = True
    except AttributeError:
        pass
    bg = w.node_tree.nodes.get("Background")
    if bg:
        bg.inputs["Color"].default_value = (0.012, 0.012, 0.015, 1)


def setup_camera(scene, st):
    cam = bpy.data.objects.get("FOH camera")
    if not cam:
        cam = bpy.data.objects.new("FOH camera", bpy.data.cameras.new("FOH camera"))
        scene.collection.objects.link(cam)
    cam.data.lens = 28
    eye, at = B(0, 4.5, st.d / 2 + 13), B(0, 2.2, 0)
    if view:
        eye, at, cam.data.lens = view
    cam.matrix_world = Matrix.Translation(eye) @ (at - eye).to_track_quat("-Z", "Y").to_matrix().to_4x4()
    scene.camera = cam


def clean_default_scene():
    for name in ("Cube", "Light", "Camera"):
        o = bpy.data.objects.get(name)
        if o:
            bpy.data.objects.remove(o, do_unlink=True)


# ------------------------------------------------------------------ the loop


class Live:
    def __init__(self):
        self.inp = Input(PORT)
        self.stage = Stage(STAGE)
        self.rig = Rig()
        self.gen = None
        self.seq = -1
        self.power = None

    def step(self):
        scene = bpy.context.scene
        self.inp.poll()
        rebuilt = False
        if self.stage.changed():
            self.stage.load()
            build_stage(self.stage)
            setup_camera(scene, self.stage)
            self.gen = None  # place the rig again
        if self.inp.gen is not None and self.inp.gen != self.gen:
            self.rig.build(self.inp.patch, self.stage)
            self.gen = self.inp.gen
            rebuilt = True
        if rebuilt or self.inp.dmx_seq != self.seq or scene.ptc_power != self.power:
            self.seq, self.power = self.inp.dmx_seq, scene.ptc_power
            self.rig.apply(self.inp.dmx, scene.ptc_power)
        alive = time.monotonic() - self.inp.dmx_ms < 2.5
        scene.ptc_status = ("waiting for host.elf on UDP %d" % PORT if self.inp.gen is None else
                            "%d fixtures, %s" % (len(self.inp.patch), "DMX live" if alive else "no DMX"))


live = None


def tick():
    try:
        live.step()
    except Exception as e:  # keep the timer alive
        print("[ptc] error:", e)
    return 1 / 30


class PTC_PT_panel(bpy.types.Panel):
    bl_label = "PTC live"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "PTC"

    def draw(self, ctx):
        s = ctx.scene
        self.layout.label(text=s.ptc_status)
        self.layout.prop(s, "ptc_haze")
        self.layout.prop(s, "ptc_power")
        self.layout.prop(s, "ptc_house")


def register_props():
    bpy.types.Scene.ptc_haze = bpy.props.FloatProperty(
        name="Haze", default=0.03, min=0, max=0.5, step=0.1, precision=3,
        update=lambda self, ctx: set_haze(self.ptc_haze))
    bpy.types.Scene.ptc_power = bpy.props.FloatProperty(
        name="Power (W)", default=5000, min=0, max=100000)
    bpy.types.Scene.ptc_house = bpy.props.FloatProperty(
        name="House lights", default=0.1, min=0, max=1,
        update=lambda self, ctx: set_house(self.ptc_house))
    bpy.types.Scene.ptc_status = bpy.props.StringProperty(default="")
    bpy.utils.register_class(PTC_PT_panel)


def ui_setup():
    """Rendered viewport through the FOH camera, sidebar open on the PTC tab."""
    for win in bpy.context.window_manager.windows:
        for area in win.screen.areas:
            if area.type == "VIEW_3D":
                sp = area.spaces.active
                sp.shading.type = "RENDERED"
                sp.region_3d.view_perspective = "CAMERA"
                sp.show_region_ui = True
                sp.overlay.show_overlays = False
                for region in area.regions:
                    if region.type == "UI":
                        try:
                            region.active_panel_category = "PTC"
                        except (AttributeError, TypeError):
                            pass
                    elif region.type == "WINDOW":
                        with bpy.context.temp_override(window=win, area=area, region=region):
                            bpy.ops.view3d.view_center_camera()
    return None


def args():
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    out = dict(render=None, samples=256, wait=2.0)
    i = 0
    while i < len(a):
        if a[i] in ("--render", "--samples", "--wait") and i + 1 < len(a):
            out[a[i][2:]] = a[i + 1]
            i += 1
        i += 1
    return out


def main():
    global live
    opt = args()
    register_props()
    clean_default_scene()
    scene = bpy.context.scene
    setup_render(scene, int(opt["samples"]))
    live = Live()
    if bpy.app.background:
        end = time.monotonic() + float(opt["wait"])
        while time.monotonic() < end:
            live.step()
            time.sleep(0.03)
        live.step()
        print("[ptc]", scene.ptc_status)
        if opt["render"]:
            scene.render.filepath = os.path.abspath(opt["render"])
            bpy.ops.render.render(write_still=True)
            print("[ptc] wrote", scene.render.filepath)
        return
    live.step()
    bpy.app.timers.register(tick, first_interval=0.1, persistent=True)
    bpy.app.timers.register(ui_setup, first_interval=0.5)
    bpy.app.timers.register(ui_setup, first_interval=2.5)  # again, once the sidebar has drawn


main()
