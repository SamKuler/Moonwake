"""Moonwake direct-drive turntable. Blender 5.3, dimensions in mm.

blender -b -t 6 --factory-startup --python-exit-code 1 -P turntable.py -- OUT [--draft] [--save] [--gpu] [views...]
Views: hero, left, rear, low, plan, pickup, bearing, needle, rail, controls. Omit view names to render all.
"""

from pathlib import Path
from math import pi, sin, cos, radians, atan2, sqrt, acos, hypot
import sys

import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index("--") + 1 :]
out = Path(args[0]).resolve()
out.mkdir(parents=True, exist_ok=True)
draft = "--draft" in args
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = "METRIC"
scene.unit_settings.scale_length = 0.001
scene.unit_settings.length_unit = "MILLIMETERS"
scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
if "--gpu" in args:
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "METAL"
    prefs.get_devices()
    for dev in prefs.devices:
        dev.use = dev.type == "METAL"
    if any(dev.use for dev in prefs.devices):
        scene.cycles.device = "GPU"
scene.cycles.samples = 9 if draft else 48
scene.cycles.max_bounces = 5
scene.cycles.use_denoising = True
scene.cycles.use_adaptive_sampling = True
scene.cycles.adaptive_threshold = 0.04 if draft else 0.015
scene.render.use_persistent_data = True
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGB"
scene.render.image_settings.color_depth = "8"
scene.render.use_stamp_filename = False  # Exclude the .blend path from PNG metadata.
scene.render.resolution_percentage = 50 if draft else 100
scene.view_settings.view_transform = "AgX"
scene.view_settings.look = "AgX - Medium High Contrast"
scene.world = bpy.data.worlds.new("Grey card")
scene.world.node_tree.nodes["Background"].inputs[0].default_value = (0.22, 0.24, 0.28, 1)
scene.world.node_tree.nodes["Background"].inputs[1].default_value = 0.38
bpy.context.preferences.filepaths.save_version = 0
TAU = 2 * pi
V = Vector


def group(name):
    global collection
    collection = bpy.data.collections.new(name)
    scene.collection.children.link(collection)


def material(name, rgb, metal=0, rough=0.42, *, glow=0, grain=None, anisotropy=0):
    mat = bpy.data.materials.new(name)
    mat.diffuse_color = (*rgb, 1)
    tree = mat.node_tree
    node, link = tree.nodes.new, tree.links.new
    bs = tree.nodes.get("Principled BSDF")
    bs.inputs["Base Color"].default_value = (*rgb, 1)
    bs.inputs["Metallic"].default_value = metal
    bs.inputs["Roughness"].default_value = rough
    if glow:
        bs.inputs["Emission Color"].default_value = (*rgb, 1)
        bs.inputs["Emission Strength"].default_value = glow
    if anisotropy:
        bs.inputs["Anisotropic"].default_value = anisotropy
        tangent = node("ShaderNodeTangent")
        tangent.direction_type = "RADIAL"
        tangent.axis = "Z"
        link(tangent.outputs[0], bs.inputs["Tangent"])
    if grain:
        tc = node("ShaderNodeTexCoord")
        stretch = node("ShaderNodeVectorMath")
        stretch.operation = "MULTIPLY"
        stretch.inputs[1].default_value = grain
        link(tc.outputs["Object"], stretch.inputs[0])
        noise = node("ShaderNodeTexNoise")
        noise.inputs["Scale"].default_value = 1.0
        noise.inputs["Detail"].default_value = 2.0
        link(stretch.outputs[0], noise.inputs["Vector"])
        bump = node("ShaderNodeBump")
        bump.inputs["Strength"].default_value = 0.18
        bump.inputs["Distance"].default_value = 0.065
        link(noise.outputs[0], bump.inputs["Height"])
        link(bump.outputs[0], bs.inputs["Normal"])
        rng = node("ShaderNodeMapRange")
        rng.inputs["To Min"].default_value = rough - 0.055
        rng.inputs["To Max"].default_value = rough + 0.055
        link(noise.outputs[0], rng.inputs[0])
        link(rng.outputs[0], bs.inputs["Roughness"])
    return mat


titanium = material("Brushed champagne titanium", (0.515, 0.472, 0.39), 0.76, 0.365, grain=(0.018, 3.6, 3.6))
silver = material("Satin alloy", (0.56, 0.571, 0.58), 0.86, 0.32, grain=(1.3, 1.3, 1.3))
alum = material("Bright aluminium", (0.69, 0.70, 0.71), 0.81, 0.245)
bright = material("Diamond cut", (0.77, 0.78, 0.78), 0.98, 0.17)
lathe = material("Turned bright aluminium", (0.71, 0.70, 0.69), 0.92, 0.255, anisotropy=0.5)
gun = material("Bead blast", (0.108, 0.119, 0.132), 0.68, 0.38, grain=(3, 3, 3))
slate = material("Graphite", (0.042, 0.047, 0.053), 0.52, 0.34, grain=(2, 2, 2))
carbon = material("Cast basalt", (0.021, 0.024, 0.029), 0.38, 0.39, grain=(3, 3, 3))
black = material("Black anodized", (0.012, 0.014, 0.019), 0.50, 0.29)
rubber = material("Nitrile", (0.008, 0.009, 0.011), 0, 0.65, grain=(2, 2, 2))
void = material("Cavity", (0.0015, 0.0016, 0.002), 0, 0.88)
ink = material("Anthracite ink", (0.009, 0.011, 0.012), 0.02, 0.56)
ivory = material("Ivory", (0.83, 0.81, 0.74), 0.06, 0.43)
frost = material("Satin printing", (0.51, 0.53, 0.55), 0.25, 0.37)
copper = material("Pale copper", (0.78, 0.32, 0.115), 0.86, 0.265)
gold = material("Contacts", (0.9, 0.54, 0.19), 0.85, 0.22)
ember = material("Vermilion lacquer", (0.77, 0.074, 0.015), 0.23, 0.28)
lit = material("Amber lens", (1, 0.108, 0.011), 0.16, 0.25, glow=4.6)
milk = material("Pilot white", (1, 0.74, 0.45), 0.12, 0.28, glow=1.65)
vinyl = material("Runout", (0.006, 0.0065, 0.008), 0.26, 0.235)
bench = material("Slate sweep", (0.056, 0.063, 0.071), 0, 0.66, grain=(0.7, 0.7, 0.7))


def obj(name, data=None, pos=(0, 0, 0), mat=None, parent=None):
    o = bpy.data.objects.new(name, data)
    collection.objects.link(o)
    o.parent = parent
    o.location = pos
    if mat is not None:
        o.data.materials.append(mat)
    return o


def assembly(name, pos, parent=None):
    o = obj(name, pos=pos, parent=parent)
    o.empty_display_type = "PLAIN_AXES"
    o.empty_display_size = 6
    return o


def mesh(name, verts, faces, mat, pos=(0, 0, 0), parent=None, bevel=0, smooth=False):
    data = bpy.data.meshes.new(name)
    data.from_pydata(verts, [], faces)
    data.update()
    o = obj(name, data, pos, mat, parent)
    if smooth or bevel:
        for face in data.polygons:
            face.use_smooth = True
    if bevel:
        m = o.modifiers.new("Edge break", "BEVEL")
        m.width = bevel
        m.segments = 4
        m.harden_normals = True
        o.modifiers.new("Machined faces", "WEIGHTED_NORMAL").keep_sharp = True
    return o


def slab(name, x, y, z, w, d, h, r, mat, edge=0.12, parent=None, yaw=0):
    # Continuous rounded outline with separate radii for the four corners.
    radii = (r,) * 4 if isinstance(r, (float, int)) else r
    v = []
    for level in [-h / 2, h / 2]:
        for j, (cx, cy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
            rad = min(radii[j], w * 0.499, d * 0.499)
            n = 64 if rad > 80 else 32 if rad > 25 else 16 if rad > 4 else 6 if rad > 0 else 0
            for i in range(n + 1):
                a = (j + i / max(n, 1)) * pi / 2
                v.append((cx * (w / 2 - rad) + cos(a) * rad, cy * (d / 2 - rad) + sin(a) * rad, level))
    k = len(v) // 2
    f = [tuple(reversed(range(k))), tuple(range(k, 2 * k))]
    f.extend((i, (i + 1) % k, (i + 1) % k + k, i + k) for i in range(k))
    o = mesh(name, v, f, mat, (x, y, z), parent, min(edge, h * 0.46))
    o.rotation_euler.z = yaw
    return o


def box(name, pos, dims, mat, b=0.12, parent=None, yaw=0):
    return slab(name, *pos, *dims, 0, mat, b, parent, yaw)


def revolve(name, x, y, profile, mat, parent=None, n=96, bevel=0):
    # The cross section follows the outer wall upwards and returns along the bore.
    v, f = [], []
    for radius, z in profile:
        v.extend((radius * cos(TAU * i / n), radius * sin(TAU * i / n), z) for i in range(n))
    for j in range(len(profile)):
        a, b = j * n, ((j + 1) % len(profile)) * n
        f.extend((a + i, a + (i + 1) % n, b + (i + 1) % n, b + i) for i in range(n))
    o = mesh(name, v, f, mat, (x, y, 0), parent, bevel)
    if not bevel:
        for j in range(len(profile)):
            if abs(profile[j][1] - profile[(j + 1) % len(profile)][1]) > 0.001:
                for i in range(j * n, (j + 1) * n):
                    o.data.polygons[i].use_smooth = True
    return o


def band(name, x, y, z, outer, inner, h, mat, parent=None, n=128, bevel=0):
    return revolve(
        name,
        x,
        y,
        [(outer, z - h / 2), (outer, z + h / 2), (inner, z + h / 2), (inner, z - h / 2)],
        mat,
        parent,
        n,
        bevel,
    )


def disc(name, x, y, z, r, h, mat, b=0.12, parent=None, n=96):
    v = [(r * cos(TAU * i / n), r * sin(TAU * i / n), zz) for zz in [-h / 2, h / 2] for i in range(n)]
    f = [tuple(reversed(range(n))), tuple(range(n, 2 * n))]
    f.extend((i, (i + 1) % n, (i + 1) % n + n, i + n) for i in range(n))
    o = mesh(name, v, f, mat, (x, y, z), parent, min(b, h * 0.46))
    if not b:
        for j in range(2, n + 2):
            o.data.polygons[j].use_smooth = True
    return o


def shaft(name, a, b, r, mat, parent=None, edge=0.12, n=64):
    a, b = V(a), V(b)
    o = disc(name, 0, 0, 0, r, (b - a).length, mat, edge, parent, n)
    o.location = (a + b) * 0.5
    o.rotation_euler = (b - a).to_track_quat("Z", "Y").to_euler()
    return o


def pipe(name, points, r, mat, parent=None, curved=False):
    path = bpy.data.curves.new(name, "CURVE")
    path.dimensions = "3D"
    path.bevel_depth = r
    path.bevel_resolution = 5
    path.resolution_u = 48
    path.use_fill_caps = True
    sp = path.splines.new("BEZIER" if curved else "POLY")
    if curved:
        sp.bezier_points.add(len(points) - 1)
        for p, (left, co, right) in zip(sp.bezier_points, points):
            p.co = co
            p.handle_left_type = p.handle_right_type = "FREE"
            p.handle_left = left
            p.handle_right = right
    else:
        sp.points.add(len(points) - 1)
        for p, co in zip(sp.points, points):
            p.co = (*co, 1)
    return obj(name, path, mat=mat, parent=parent)


def line(a, b, z, w, mat, parent=None):
    dx, dy = b[0] - a[0], b[1] - a[1]
    return box(
        "Inlay",
        ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, z),
        (hypot(dx, dy), w, 0.035),
        mat,
        0,
        parent,
        atan2(dy, dx),
    )


def ticks(x, y, z, rad, count, width, depth, h, mat, parent=None, start=0, sweep=TAU, major=0):
    v = []
    f = []
    for i in range(count):
        angle = start + i * sweep / count
        c, s = cos(angle), sin(angle)
        length = depth * (1.8 if major and i % major == 0 else 1)
        a = len(v)
        for zz in (z - h / 2, z + h / 2):
            for rr, side in [(rad - length, -1), (rad, -1), (rad, 1), (rad - length, 1)]:
                v.append((rr * c - side * width * 0.5 * s, rr * s + side * width * 0.5 * c, zz))
        f.append(tuple(a + j for j in (3, 2, 1, 0)))
        f.append(tuple(a + j for j in (4, 5, 6, 7)))
        for j in range(4):
            f.append((a + j, a + (j + 1) % 4, a + 4 + (j + 1) % 4, a + 4 + j))
    return mesh("Index", v, f, mat, (x, y, 0), parent)


def screw(x, y, z, r=2, mat=gun, parent=None):
    disc("Countersink", x, y, z, r * 1.24, 0.16, black, 0.05, parent, 40)
    disc("Fastener", x, y, z + 0.17, r, 0.43, mat, 0.13, parent, 40)
    disc("Hex socket", x, y, z + 0.392, r * 0.5, 0.07, void, 0, parent, 6)


fonts = {}


def lettering(body, x, y, z, size, mat, parent=None, *, bold=True, spacing=1, yaw=0, face=False):
    key = "Arial Bold" if bold else "Arial"
    if key not in fonts:
        f = Path("/System/Library/Fonts/Supplemental") / (key + ".ttf")
        fonts[key] = bpy.data.fonts.load(str(f)) if f.exists() else bpy.data.fonts.get("Bfont Regular")
    data = bpy.data.curves.new(body, "FONT")
    data.body = body
    data.align_x = "CENTER"
    data.align_y = "CENTER"
    if fonts[key]:
        data.font = fonts[key]
    data.size = size
    data.space_character = spacing
    data.resolution_u = 5
    o = obj(body, data, (x, y, z), mat, parent)
    o.rotation_euler = (pi / 2 if face else 0, 0, yaw)
    return o


def moon(x, y, z, r, mat, parent=None):
    # Crescent and two wave crests.
    outer = pi * 0.265
    a = [outer + (TAU - 2 * outer) * i / 60 for i in range(61)]
    xy = [(r * cos(t), r * sin(t)) for t in a]
    cx = 0.786 * r
    end = atan2(xy[0][1], xy[0][0] - cx)
    small = hypot(xy[0][1], xy[0][0] - cx)
    for i in range(1, 49):
        t = TAU - end - (TAU - 2 * end) * i / 49
        xy.append((cx + small * cos(t), small * sin(t)))
    mesh("Crescent", [(u, v, 0) for u, v in xy], [tuple(range(len(xy)))], mat, (x, y, z), parent)
    pts = [(x + r * (i / 22 - 1.55), y + r * (-1.08 + 0.11 * sin(i / 7)), z + 0.02) for i in range(69)]
    pipe("Wake", pts, r * 0.065, mat, parent)


group("01  /  Chassis")
X, Y = -47, 11
top = 70
# The rear-left foot sits under the curved shoulder of the motor.
for y, foot_x in ((-135, (-174, 169)), (125, (-120, 176))):
    for x in foot_x:
        foot = assembly("Isolator", (x, y, 0))
        for z, r, h, m, b in [
            (3, 30, 6, rubber, 0.8),
            (7, 32, 4, rubber, 0.55),
            (10, 33, 4, gun, 0.6),
            (12, 33, 0.9, bright, 0.16),
            (15, 32, 5, carbon, 0.4),
            (18, 31, 2, black, 0.35),
            (20, 29, 4, rubber, 0.24),
            (23, 31, 4, gun, 0.4),
            (25, 31, 0.7, silver, 0.12),
        ]:
            disc("Suspension", 0, 0, z, r, h, m, b, foot)
        ticks(0, 0, 15, 32.35, 92, 0.75, 0.76, 3.95, slate, foot)


# All layers follow the same four tangent centres, including the broad arc behind the platter.
def chassis_layer(name, inset, z, h, finish, edge):
    corners = tuple(r - inset for r in (59, 182, 53, 84))
    slab(name, 0, 0, z, 472 - 2 * inset, 386 - 2 * inset, h, corners, finish, edge)


chassis_layer("Bottom casting", 15, 29, 10, carbon, 2.2)
chassis_layer("Floating plinth", 5, 42, 21.5, slate, 2.35)
chassis_layer("Perimeter reveal", 10, 55, 6.4, void, 0.75)
chassis_layer("Copper gasket", 6, 54.1, 1.35, copper, 0.28)
chassis_layer("Inset rail", 3.5, 57.3, 1.8, black, 0.42)
chassis_layer("Bright arris", 0.6, 58.4, 1.2, bright, 0.35)
chassis_layer("Milled top plate", 0, 64.2, 11.6, titanium, 1.32)
lettering("M O O N W A K E", 0, -193.025, 64.35, 5.7, ink, spacing=1.2, face=True)
for x0 in (-151, 108):
    for i in range(11):
        box("Vent", (x0 + 4.25 * i, -188.04, 42), (1.72, 0.38, 8), black, 0.18)
# Recessed rear jack plate and ground binding post.
box("Terminal plate", (13, 188.15, 43.1), (131, 1.3, 17), black, 0.45)
for x, collar in [(-39, ivory), (-20, ember)]:
    shaft("Terminal", (x, 188.4, 43), (x, 195, 43), 5.5, collar)
    shaft("Contact", (x, 195, 43), (x, 199, 43), 4.25, gold)
    shaft("Insulator", (x, 199, 43), (x, 199.2, 43), 2.2, void)
shaft("Earth post", (0, 188.4, 43), (0, 196, 43), 2.6, gold)
shaft("Clamping nut", (0, 192.5, 43), (0, 197, 43), 5.6, gun, n=12)
shaft("Earth contact", (0, 197, 43), (0, 197.6, 43), 2.3, gold)
for x in (-47, 73):
    shaft("Plate screws", (x, 188.7, 43), (x, 189.6, 43), 1.75, gun)
    shaft("Socket", (x, 189.6, 43), (x, 189.68, 43), 0.85, void, n=6)
box("Inlet", (32, 189, 43), (24, 4, 13), rubber, 1)
for x in (27.7, 36.3):
    shaft("Inlet rim", (x, 191, 43), (x, 191.5, 43), 4.8, gun)
    shaft("Inlet well", (x, 191.5, 43), (x, 191.65, 43), 4.2, void)
    shaft("AC pin", (x, 191.65, 43), (x, 192.2, 43), 1.17, silver)
box("Power socket", (58, 189, 43), (16, 3, 12), black, 0.65)
switch = box("Mains rocker", (58, 191, 43), (12, 3.8, 8.5), gun, 0.73)
switch.rotation_euler.x = radians(11)
box("On", (-2.75, 1.94, 0), (0.48, 0.13, 2.86), ivory, 0.035, switch)
off = band("Off", 2.75, 1.94, 0, 1.58, 1.18, 0.16, ivory, switch)
off.rotation_euler.x = pi / 2

group("02  /  Platter")
disc("Motor surround", X, Y, 70.65, 169, 1.5, gun, 0.36, n=512)
band("Fine rim", X, Y, 71.48, 168.25, 167.6, 0.27, lathe, n=512)
disc("Motor gasket", X, Y, 72.5, 166.5, 2.4, black, 0.44, n=512)
rotor = assembly("Platter axis", (X, Y, 0))
for z, r, h, m, b in [
    (74.75, 164.3, 2.8, black, 0.65),
    (76.55, 165.85, 1.5, copper, 0.25),
    (77.86, 165, 1.36, carbon, 0.27),
    (79.05, 164.7, 1.1, lathe, 0.18),
]:
    disc("Flywheel", 0, 0, z, r, h, m, b, rotor, 512)


def fluted_drum(count):
    # A helical cut spans the drum. The two polished shoulders stay continuous.
    section = ((0, 0), (0.35, 0), (0.48, -0.73), (0.85, -0.73))
    levels = ((79.51, 164.3), (80.62, 164.3), (92.37, 161.1), (93.15, 160.88))
    verts, faces = [], []
    stride = count * len(section)
    for z, radius in levels:
        for i in range(count):
            for phase, depth in section:
                a = TAU * (i + phase) / count + (z - 80) * 0.00225
                verts.append(((radius + depth) * cos(a), (radius + depth) * sin(a), z))
    for row in range(len(levels) - 1):
        for i in range(stride):
            j = row * stride + i
            k = row * stride + (i + 1) % stride
            faces.append((j, k, k + stride, j + stride))
    faces.extend((tuple(reversed(range(stride))), tuple(range(len(verts) - stride, len(verts)))))
    shell = mesh("Helical platter knurl", verts, faces, gun, parent=rotor)
    shell.data.materials.append(slate)
    shell.data.materials.append(black)
    for face in shell.data.polygons[:-2]:
        face.material_index = (0, 1, 2, 1)[face.index % len(section)]


fluted_drum(240)
disc("Shoulder", 0, 0, 93.4, 161.25, 1.62, lathe, 0.25, rotor, 512)

for z, r, h, m, b in [
    (94.69, 160.52, 1.1, lathe, 0.28),
    (95.68, 159.3, 1.03, black, 0.22),
    (96.54, 157.7, 0.95, bright, 0.21),
    (97.6, 155.6, 1.55, rubber, 0.27),
]:
    disc("Machined lip", 0, 0, z, r, h, m, b, rotor, 512)
for r in (154, 151.7):
    band("Mat ridge", 0, 0, 98.37, r, r - 0.4, 0.14, carbon, rotor, 512)

group("03  /  Record")
disc("Edge bead", 0, 0, 99.39, 150, 2.05, vinyl, 0.53, rotor, 640)
# Radial tangent and microscopic roughness give the grooves a stationary light fan.
grooves = material("Modulated vinyl", (0.006, 0.007, 0.009), 0.58, 0.24, anisotropy=0.875)
nt = grooves.node_tree
t = nt.nodes.new("ShaderNodeTexCoord")
w = nt.nodes.new("ShaderNodeTexWave")
w.wave_type = "RINGS"
w.rings_direction = "Z"
w.inputs["Scale"].default_value = 0.39
w.inputs["Distortion"].default_value = 0
nt.links.new(t.outputs["Object"], w.inputs["Vector"])
rng = nt.nodes.new("ShaderNodeMapRange")
rng.inputs["To Min"].default_value = 0.18
rng.inputs["To Max"].default_value = 0.292
nt.links.new(w.outputs["Fac"], rng.inputs[0])
nt.links.new(rng.outputs[0], nt.nodes.get("Principled BSDF").inputs["Roughness"])
disc("Program", 0, 0, 100.423, 146.7, 0.042, grooves, 0, rotor, 640)
disc("Runout", 0, 0, 100.459, 61.4, 0.044, vinyl, 0, rotor, 384)
for r, wid in (
    (60.5, 0.28),
    (63, 0.21),
    (79.3, 0.55),
    (98.6, 0.68),
    (116.3, 0.55),
    (128.3, 0.47),
    (145.5, 0.3),
    (148.4, 0.31),
):
    band("Land", 0, 0, 100.46, r, r - wid, 0.052, vinyl, rotor, 640)
    if r > 70:
        band("Lead spiral", 0, 0, 100.46, r + 0.37, r + 0.25, 0.046, vinyl, rotor, 640)
band("Dead wax", 0, 0, 100.492, 55, 54.6, 0.052, black, rotor, 384)
group("Paper and spindle")
label = material("Fired orange uncoated paper", (0.75, 0.078, 0.018), 0.0, 0.58, grain=(4, 4, 4))
labelink = material("Carbon ink", (0.022, 0.014, 0.012), 0.01, 0.58)
labelgold = material("Apricot ink", (0.97, 0.38, 0.105), 0.0, 0.58)
disc("Paper label", 0, 0, 100.58, 50, 0.18, label, 0.055, rotor, 384)
for rad, width, m in [
    (48.4, 0.3, labelink),
    (46.8, 0.16, labelink),
    (14.3, 0.22, labelink),
    (13.3, 0.14, labelink),
]:
    band("Printed keyline", 0, 0, 100.68, rad, rad - width, 0.016, m, rotor, 384)
moon(0, 38, 100.72, 4.25, labelink, rotor)
lettering("MOONWAKE", 0, 28.7, 100.71, 7.1, labelink, rotor, spacing=1.25)
lettering("R E C O R D S", 0, 22.3, 100.71, 3.0, labelink, rotor, spacing=1.17)
lettering("A", -30.5, 1, 100.71, 12, labelink, rotor)
lettering("33 RPM", 30.2, 2.8, 100.71, 3.8, labelink, rotor)
lettering("STEREO", 30.2, -2.2, 100.71, 3.3, labelink, rotor)
lettering("LATE SET", 0, -22, 100.71, 6.55, ivory, rotor, spacing=1.15)
lettering("AMOS REED", 0, -29.4, 100.71, 4.3, labelink, rotor, spacing=1.12)
lettering("MW  —  01     /     SIDE  A", 0, -38, 100.71, 2.35, labelink, rotor)
for side in (-1, 1):
    for y in (-9, 9):
        line((side * 19, y), (side * 40, y), 100.715, 0.31, labelink, rotor)
band("Label seat", 0, 0, 100.77, 6.8, 3.7, 0.24, labelgold, rotor)
disc("Centre pin", X, Y, 104, 3.62, 9.3, bright, 0.6)
disc("Spindle cap", X, Y, 108.63, 3.06, 0.12, silver, 0.04)


group("04  /  Transport")

moon(103, -154, top + 0.19, 7.25, ink)
lettering("MOONWAKE", 141, -152.15, 70.1, 8.2, ink, spacing=1.10)
lettering("DIRECT DRIVE", 136.95, -160.1, 70.11, 4.06, gun, spacing=1.27)

# The status light stays on the fixed collar while the centre button travels.
px, py = -186, -144
disc("Transport socket", px, py, 70.45, 27.8, 1.1, gun, 0.42, n=192)
disc("Transport well", px, py, 71.21, 26.95, 1.24, black, 0.26, n=192)
band("Turned surround", px, py, 71.97, 26.81, 25.91, 0.82, lathe, n=192, bevel=0.16)
band("Lamp diffuser", px, py, 71.91, 24.94, 23.51, 0.52, slate, n=192, bevel=0.11)
angles = [radians(199 + 142 * i / 96) for i in range(97)]
indicator = pipe("Run indicator", [(px + 24.2 * cos(a), py + 24.2 * sin(a), 72.16) for a in angles], 0.63, lit)
run = assembly("Start · stop", (px, py, 71.83))
disc("Key skirt", 0, 0, 1.4, 21.9, 4, black, 0.38, run, 192)
disc("Key chamfer", 0, 0, 3.28, 21.74, 0.78, lathe, 0.25, run, 192)
disc("Dished key", 0, 0, 4.04, 21.47, 1.48, slate, 0.59, run, 192)
band("Key edge", 0, 0, 4.83, 20.9, 19.16, 0.54, gun, run, 192, 0.21)
mesh("Play", [(-7.55, -4.8, 4.81), (0.8, 0, 4.81), (-7.55, 4.8, 4.81)], [(0, 1, 2)], ivory, parent=run)
slab("Stop", 7.0, 0, 4.82, 6.6, 6.6, 0.066, 0.56, ivory, 0.01, run)
lettering("START   /   STOP", px, py - 33, 70.09, 4.14, ink, spacing=1.08)

# A single sliding selector has two mechanical detents.
sx, sy = -129, -165
slab("Speed sleeve", sx, sy, 70.31, 45.6, 14.2, 0.8, 7.1, gun, 0.25)
slab("Wear strip", sx, sy, 70.68, 44.4, 13, 0.34, 6.5, lathe, 0.14)
slab("Speed slot", sx, sy, 70.89, 42.7, 11.3, 0.43, 5.65, black, 0.17)
slab("Slide seal", sx, sy, 71.12, 39.2, 2.42, 0.14, 1.21, void, 0.055)
for dx, rpm in ((-13.8, "33"), (13.8, "45")):
    lettering(rpm, sx + dx, sy - 12.2, 70.09, 5.15, ink)
    line((sx + dx, sy - 7.7), (sx + dx, sy - 9.5), 70.1, 0.51, ink)
lettering("RPM", sx, sy - 12.2, 70.09, 3.7, gun, spacing=1.16)
speed = assembly("RPM selector", (sx - 13.8, sy, 71))
disc("Detent", 0, 0, 1.73, 6.6, 4, black, 0.51, speed)
ticks(0, 0, 1.93, 6.77, 36, 0.48, 0.39, 2.84, gun, speed)
disc("Selector bevel", 0, 0, 3.72, 6.36, 0.57, bright, 0.16, speed)
disc("Selector cap", 0, 0, 4.55, 6.08, 1.37, gun, 0.39, speed)
slab("Speed index", 0, 0, 5.26, 1.05, 8.7, 0.14, 0.51, lit, 0.05, speed)

# A shielded cueing light sits just outside the lead-in.
lx, ly = 43, -155
disc("Cue light mount", lx, ly, 70.54, 10, 1.45, gun, 0.41)
disc("Cue light seal", lx, ly, 71.8, 8.75, 1.92, black, 0.4)
lamp = assembly("Cue light", (lx, ly, 72))
lamp.rotation_euler.z = atan2(Y - ly, X - lx)
disc("Lamp barrel", 0, 0, 16, 6.05, 32, silver, 0.39, lamp)
disc("Lamp cap", 0, 0, 32.2, 6.26, 2.9, gun, 0.54, lamp)
disc("Lens crown", 0, 0, 33.57, 5.55, 0.6, bright, 0.2, lamp)
box("Lens window", (5.57, 0, 24.4), (1.04, 5.74, 9.6), black, 0.47, lamp)
box("Lamp", (6.13, 0, 24.4), (0.45, 3.55, 6.8), milk, 0.15, lamp)
disc("Lamp latch", lx + 18, ly - 6, 70.6, 5.2, 1.24, gun, 0.25)
disc("Lamp button", lx + 18, ly - 6, 71.84, 4.55, 2.7, silver, 0.35)
lettering("CUE LIGHT", lx + 9, ly - 17.5, 70.09, 3.35, ink, spacing=1.07)

group("05  /  Pitch")
fx, fy = 195, -47
# The scale is etched into the face, next to a flush stainless guide.
lettering("PITCH", fx, 43.5, 70.06, 5, ink, spacing=1.2)
lettering("±8 %", fx, 35.8, 70.06, 3.55, gun)
slab("Pitch rail", fx, fy, 70.17, 9.9, 153, 0.62, 4.93, gun, 0.23)
slab("Inner bevel", fx, fy, 70.55, 8.59, 151.7, 0.32, 4.28, lathe, 0.11)
slab("Dust guard", fx, fy, 70.77, 7.28, 150.4, 0.33, 3.63, rubber, 0.09)
slab("Wiper", fx, fy, 70.97, 1.25, 147, 0.15, 0.62, void, 0.05)
for i in range(-32, 33):
    yy = fy + i * 2.13
    major = i % 8 == 0
    mm = 8 if major else 5.3 if i % 4 == 0 else 3
    col = ember if not i else ink if major else gun
    line((fx + 7.0, yy), (fx + 7.0 + mm, yy), 70.06, 0.47 if major else 0.26, col)
    if major:
        lettering(f"{i // 4:+}" if i else "0", fx + 20.6, yy, 70.07, 4.25, ink)
disc("Quartz bezel", fx - 20.5, fy, 70.24, 2.1, 0.62, gun, 0.18)
disc("Quartz light", fx - 20.5, fy, 70.65, 1.28, 0.52, lit, 0.18)
fader = assembly("Pitch carriage", (fx, fy, 71.1))
box("Stem", (0, 0, 3), (3.6, 9, 6), gun, 0.22, fader)
slab("Cap base", 0, 0, 5.25, 27.8, 15.3, 4.35, 2.2, black, 0.46, fader)
# A concave finger saddle, with separate machined ridges on the shoulders.
profile = [
    (-7, 7),
    (7, 7),
    (7, 12),
    (6.1, 12.5),
    (3.6, 10.35),
    (1.6, 10),
    (-1.6, 10),
    (-3.6, 10.35),
    (-6.1, 12.5),
    (-7, 12),
]
k = len(profile)
mesh(
    "Pitch saddle",
    [(x, y, z) for x in (-13.5, 13.5) for y, z in profile],
    [tuple(reversed(range(k))), tuple(range(k, 2 * k))]
    + [(j, (j + 1) % k, (j + 1) % k + k, k + j) for j in range(k)],
    silver,
    parent=fader,
    bevel=0.34,
)
for sign in (-1, 1):
    box("Grip lip", (0, sign * 6.24, 12.52), (23.45, 1.08, 0.77), black, 0.27, fader)
    box("End cap", (sign * 13.6, 0, 8.08), (1.75, 14.2, 4.8), gun, 0.53, fader)
slab("Index recess", 0, 0, 10.21, 26.34, 2.25, 0.5, 1.12, black, 0.11, fader)
slab("Centre mark", 0, 0, 10.53, 25.12, 1.2, 0.25, 0.58, ember, 0.08, fader)
disc("Quartz gasket", fx, -142, 70.37, 10.3, 1.03, gun, 0.34)
disc("Latch well", fx, -142, 70.9, 9.68, 0.75, black, 0.26)
disc("Quartz key", fx, -142, 72.4, 8.44, 3.51, slate, 0.64)
lettering("LOCK", fx, -142, 74.19, 3.6, ivory, spacing=1.04)


group("06  /  Armboard")
length, overhang, offset = 230.0, 15.0, radians(22)
mount = length - overhang
ax, ay = X + sqrt(mount**2 - 107**2), Y + 107
height = 124.5
platter_z = 100.445
base = assembly("Armboard", (ax, ay, 0))
for z, r, h, mat, b in [
    (70.59, 45.4, 1.45, gun, 0.48),
    (71.7, 44.9, 0.95, bright, 0.2),
    (73.57, 44.0, 3.3, carbon, 0.75),
    (75.9, 42.1, 2, black, 0.21),
    (77.5, 40.95, 1.14, lathe, 0.23),
    (83.95, 40.5, 11.8, slate, 0.4),
    (90.32, 40.08, 1.16, bright, 0.26),
    (92.04, 39.8, 2.87, gun, 0.43),
    (94.12, 38.4, 1.56, black, 0.2),
    (95.5, 37, 1.95, silver, 0.37),
    (97.55, 36, 2.37, black, 0.41),
    (99.35, 31.8, 2.29, lathe, 0.33),
    (100.52, 26.95, 0.74, rubber, 0.23),
    (102, 25.2, 3.4, slate, 0.5),
    (105.5, 19.2, 6.6, gun, 0.82),
    (110.5, 17.7, 4.3, black, 0.3),
]:
    disc("Arm height assembly", 0, 0, z, r, h, mat, b, base, 180)
ticks(0, 0, 83.9, 40.89, 140, 0.86, 0.94, 9.5, carbon, base)
ticks(0, 0, 98.864, 35.5, 120, 0.29, 2.4, 0.088, frost, base, major=10)
band("Engraved dial", 0, 0, 100.55, 31.42, 27.5, 0.16, slate, base, 180)
for i in range(7):
    a = radians(190 + 15 * i)
    lettering(str(i), 29.34 * cos(a), 29.34 * sin(a), 100.65, 3.1, ivory, base, yaw=a + pi * 0.5)
box("Witness line", (0, -35.49, 98.98), (1.3, 5.05, 0.23), ember, 0.08, base)
for a in (pi / 2, pi, 0):
    screw(cos(a) * 29, sin(a) * 29, 100.61, 1.54, bright, base)
# The playback deck uses the small rotary control for output level.
bias = assembly("Level", (ax + 63, ay - 9, 0))
disc("Trim ring", 0, 0, 70.68, 15.8, 1.45, gun, 0.35, bias)
disc("Seal", 0, 0, 71.77, 14, 1.2, black, 0.29, bias)
disc("Bias collar", 0, 0, 75.53, 12.6, 7, silver, 0.44, bias)
disc("Bias dial", 0, 0, 82, 12.9, 9, slate, 0.48, bias)
ticks(0, 0, 82.39, 13.31, 53, 0.72, 0.87, 7.2, gun, bias)
disc("Dial face", 0, 0, 86.54, 11.5, 0.54, black, 0.15, bias)
ticks(0, 0, 86.89, 10.8, 31, 0.43, 1.65, 0.085, ivory, bias, start=radians(-45), sweep=radians(279), major=5)
lettering("LEVEL", 0, -21, 70.12, 4.12, ink, bias, spacing=1.13)
disc("Elevator collar", 39, -31, 70.94, 8.59, 2.1, black, 0.3, base)
disc("Damped elevator", 39, -31, 83, 7.4, 23, gun, 0.85, base)
disc("Cue pivot", 39, -31, 96, 6.7, 6, black, 0.41, base)
shaft("Lift", (39, -31, 97), (48, -39, 108), 1.61, bright, base)
shaft("Cue paddle", (47, -38, 107.6), (52, -48, 109), 3.4, slate, base, 0.94)
shaft("Cue end", (52, -48, 109), (52.3, -48.74, 109.06), 2.45, bright, base)
# Curved lift bar under the tube.
shaft("Lift ram", (-19, -36, 89), (-19, -36, 113.6), 3.66, gun, base)
pipe(
    "Arm elevator",
    [(-44 * sin(0.16 + 0.77 * i / 30), -44 * cos(0.16 + 0.77 * i / 30), 114.22) for i in range(31)],
    2.1,
    rubber,
    base,
)
rest = assembly("Arm clip", (ax - 2.1, ay - 76, 0))
disc("Pedestal", 0, 0, 71, 10, 2.37, gun, 0.56, rest)
disc("Stand", 0, 0, 84, 7.12, 25.6, black, 0.62, rest)
disc("Collar", 0, 0, 96.38, 7.3, 3, lathe, 0.29, rest)
disc("Post", 0, 0, 106, 4.05, 19.3, silver, 0.37, rest)
slab("Cradle", 0, 0, 116.3, 16, 7, 5.4, 2, carbon, 0.8, rest)
slab("Outer stop", 6.6, 0, 121.8, 3.0, 6.3, 11.3, 1.1, carbon, 0.58, rest)
shaft("Latch hinge", (7, 0, 126), (7, 0, 129.5), 1.95, silver, rest)
box("Retainer", (11.4, 0, 129), (10.5, 3.6, 2.45), black, 0.64, rest)

group("07  /  S arm")
swivel = assembly("Bearing yaw", (ax, ay, height))
swing = assembly("Cue pitch", (0, 0, 0), swivel)
# The horizontal bearings sit inside a split bridge. Only the inner trunnion lifts.
disc("Yaw drum", 0, 0, -14.1, 17.8, 8.86, gun, 0.64, swivel)
disc("Lower race", 0, 0, -9.6, 16.8, 1.88, silver, 0.41, swivel)
slab("Pivot cradle", 0, 0, -9.1, 42, 16, 5.2, 2.4, silver, 0.92, swivel)
for sign in (-1, 1):
    slab("Bearing upright", sign * 19.2, 0, 0.4, 5.1, 15.6, 24.6, 1.65, alum, 0.78, swivel)
    for a, b, r, mat in [
        (10.1, 16.7, 5.8, black),
        (15.2, 17.1, 7.14, lathe),
        (21.4, 23.2, 6.55, gun),
        (23.2, 24.75, 5.12, bright),
        (24.7, 25.29, 2.74, black),
    ]:
        shaft("Trunnion", (a * sign, 0, 0), (b * sign, 0, 0), r, mat, swivel, 0.18)
    shaft("Pivot screw", (sign * 25.29, 0, 0), (sign * 25.71, 0, 0), 1.9, silver, swivel, 0.09)
    box("Slot", (sign * 25.74, 0, 0), (0.08, 0.52, 3.2), black, 0.03, swivel)
slab("Gimbal bridge", 0, 0, 13.05, 43.4, 11.7, 4.4, 1.75, alum, 0.67, swivel)
slab("Bridge facet", 0, 0, 15.1, 37, 8, 0.69, 2.4, silver, 0.17, swivel)
disc("Bridge lock", 0, 0, 15.59, 5.95, 1.7, gun, 0.35, swivel)
band("Cap rim", 0, 0, 16.51, 5.16, 4.39, 0.72, bright, swivel)
screw(0, 0, 16.38, 3.92, lathe, swivel)
slab("Inner pivot", 0, 0, 0, 22.25, 29.1, 18.63, 5, slate, 2.2, swing)
for i in [-1, 1]:
    slab("Shoulder", 0, i * 10.9, 0.44, 20, 6.8, 17.35, 2, silver, 1.3, swing)
shaft("Tube collar", (0, -14, 0), (0, -27, -0.43), 6, gun, swing, 0.4)
shaft("Trim", (-0.08, -25, -0.28), (-0.08, -26, -0.32), 6.18, bright, swing, 0.12)
# Effective length is the horizontal bearing-to-stylus distance.
needle = V((0, -length, platter_z - height))
direction = V((-sin(offset), -cos(offset), 0))
head_z = -6.24
socket = V((0, -length, head_z)) - direction * 61.8
elbow = V((-2.10, -76, -2.94))
axis = elbow.normalized()
rear = -axis * 51
pipe(
    "Seamless drawn aluminium",
    [
        (rear - axis * 14, rear, rear + axis * 23),
        (elbow - axis * 19, elbow, elbow + axis * 43),
        (socket - direction * 51 + V((0, 0, 1.15)), socket, socket + direction * 9),
    ],
    4.18,
    alum,
    swing,
    True,
)
# Elastomer decoupling and calibrated counterweight with separate pressure ring.
weight = assembly("Counterweight axis", (0, 0, 0), swing)
weight.rotation_euler = (-axis).to_track_quat("Z", "Y").to_euler()
for a, b, r, mat in [
    (10, 21, 5.65, black),
    (21, 24, 7.65, silver),
    (24, 26, 10.5, gun),
    (26, 35, 14, black),
    (35, 36.4, 13.1, rubber),
    (36, 54, 15.8, lathe),
    (38, 39, 15.96, gun),
    (51.4, 52.1, 15.98, black),
    (54, 55.6, 14.6, bright),
    (55.5, 56.8, 10.7, gun),
    (56.8, 57.4, 5.6, black),
]:
    disc("Balance sleeve", 0, 0, (a + b) / 2, r, b - a, mat, 0.25, weight)
ticks(0, 0, 36.95, 15.97, 80, 0.55, 0.66, 1.8, gun, weight)
# Scale is printed on the circumference facing away from the tube.
for i in range(40):
    a = i * TAU / 40
    h = 3.26 if i % 5 == 0 else 1.72
    box("Downforce index", (14.015 * cos(a), 14.015 * sin(a), 26.83 + h / 2), (0.18, 0.46, h), ivory, 0, weight, a)
    if i % 5 == 0:
        o = lettering(str(i / 10), 14.09 * cos(a), 14.09 * sin(a), 32.44, 3.4, ivory, weight)
        o.rotation_euler = (pi / 2, 0, a + pi / 2)
head = assembly("Headshell", (0, -length, head_z), swing)
head.rotation_euler.z = -offset
for start, end, r, m in [
    (61.9, 34, 4.23, alum),
    (54.2, 38.9, 5.65, gun),
    (54, 52.97, 5.89, bright),
    (51.5, 40.5, 5.82, black),
    (40.65, 39.21, 5.89, bright),
    (38.88, 34.2, 4.78, lathe),
]:
    shaft("Bayonet", (0, start, 0), (0, end, 0), r, m, head, 0.14)
for i in range(28):
    a = i * TAU / 28
    shaft(
        "Coupling flute",
        (5.79 * cos(a), 41.3, 5.79 * sin(a)),
        (5.79 * cos(a), 50.56, 5.79 * sin(a)),
        0.275,
        gun,
        head,
        0.047,
        10,
    )
slab("Headshell shank", 0, 27.25, 0, 9.8, 18.9, 7.7, 2.54, black, 0.8, head)
slab("Magnesium shell", 0, 8.46, -0.14, 19.34, 29.66, 5.1, 2.89, slate, 0.67, head)
slab("Shell fork", 0, 22.4, -0.75, 14.76, 10.28, 4.49, 3.1, slate, 0.62, head)
for yy in (20.3, 26, 31.84):
    disc("Venting", 0, yy, 2.56 if yy < 23 else 3.87, 1.87, 0.13, void, 0.041, head, 36)
for sgn in (-1, 1):
    slab("Mounting slot", sgn * 6.08, 7, 2.435, 3.56, 17.62, 0.12, 1.77, void, 0.032, head)
    screw(sgn * 6.08, 4.79, 2.65, 2.04, silver, head)
    shaft("Bolt", (sgn * 6.08, 4.79, -2), (sgn * 6.08, 4.79, -6), 1.23, bright, head)
    disc("Nut", sgn * 6.08, 4.79, -4.92, 2.56, 1.57, gun, 0.17, head, 6)
pipe("Finger lift", [(7, 19, 1.28), (15.9, 19, 6.89), (17.82, 16, 7.28), (17.82, 2, 7.28)], 1.13, black, head)
slab("Finger grip", 17.82, 6.72, 7.28, 3.52, 12, 2.91, 1.45, gun, 0.54, head)
slab("Cartridge mount", 0, 6.1, -4.32, 14.93, 21, 3.47, 1.6, black, 0.45, head)
slab("Generator", 0, 6.9, -8.35, 12.12, 17.24, 6.61, 1.2, gun, 0.76, head)
for i, c in enumerate(((0.68, 0.056, 0.024), (0.04, 0.31, 0.14), (0.045, 0.17, 0.43), (0.71, 0.71, 0.60))):
    m = material("Lead " + str(i), c, 0.1, 0.44)
    x = -4.1 + i * 2.74
    shaft("Cartridge pin", (x, 14, -8), (x, 18, -8), 0.75, gold, head)
    pipe("Lead", [(x, 17, -8), (x * 1.28, 20, -8.48), (x * 1.22, 25, -6.3), (x * 0.8, 29, -2.6)], 0.44, m, head)
slab("Stylus grip", 0, 1, -12.29, 12.68, 10.56, 4.8, 1.31, ember, 0.64, head)
slab("Stylus insert", 0, 0.85, -14.5, 7.7, 8.31, 1.9, 0.8, black, 0.42, head)
shaft("Cantilever", (0, 4.43, -15.1), (0, 0.11, needle.z - head_z + 0.68), 0.36, gold, head, 0.04, 24)
shaft("Diamond", (0, 0.11, needle.z - head_z + 0.75), (0, 0, needle.z - head_z), 0.147, ivory, head, 0.035, 16)


def set_pose(progress):
    indicator.data.materials[0] = lit if progress >= 0 else slate
    if progress < 0:
        swivel.rotation_euler.z = 0
        swing.rotation_euler.x = -0.021
    else:
        radius = 144 - (144 - 64) * progress
        swivel.rotation_euler.z = acos((mount**2 + length**2 - radius**2) / (2 * mount * length)) - atan2(
            ax - X, ay - Y
        )
        swing.rotation_euler.x = 0


group("08  /  Studio")
slab("Studio sweep", 0, 0, -4, 9000, 9000, 8, 10, bench, 1)


def light(name, pos, aim, watts, w, h, color):
    data = bpy.data.lights.new(name, "AREA")
    data.shape = "RECTANGLE"
    data.energy = watts * 2500
    data.size = w
    data.size_y = h
    data.color = color
    o = obj(name, data, pos)
    o.rotation_euler = (V(aim) - o.location).to_track_quat("-Z", "Y").to_euler()
    return o


light("Key", (-410, -280, 562), (0, 0, 45), 665, 390, 410, (1, 0.931, 0.86))
light("Silver rim", (460, 117, 452), (64, 30, 85), 570, 114, 490, (0.77, 0.87, 1))
light("Strip", (-84, 425, 360), (0, 0, 58), 275, 350, 65, (1, 0.97, 0.90))
light("Bounce", (82, -520, 237), (0, -90, 63), 280, 540, 140, (0.84, 0.89, 1))
light("Plinth strip", (95, -648, 83), (0, -170, 45), 82, 420, 50, (0.96, 0.91, 0.86))
light("Overhead", (-45, 24, 730), (0, 0, 0), 122, 220, 230, (1, 1, 1))

light("Edge wash", (-530, 35, 265), (-74, -105, 78), 240, 82, 405, (1, 0.84, 0.68))


def camera(name, pos, target, lens):
    cam = bpy.data.cameras.new(name)
    cam.lens = lens
    cam.clip_start = 0.5
    cam.clip_end = 12000
    cam.display_size = 38
    o = obj(name, cam, pos)
    o.rotation_euler = (V(target) - o.location).to_track_quat("-Z", "Y").to_euler()
    return o


views = {
    "hero": (camera("Front three-quarter", (638, -989, 904), (0, -8, 44), 73), (2160, 1512), 0.40),
    "left": (camera("Raised left", (-754, -705, 1208), (0, -8, 55), 72), (2160, 1632), 0.16),
    "rear": (camera("Rear shoulder", (-842, 829, 707), (0, 9, 49), 65), (2160, 1512), -1),
    "needle": (camera("Groove contact", (19, -294, 148), (37, -68, 105), 76), (1920, 1200), 0.36),
    "rail": (camera("Pitch carriage", (335, -344, 305), (158, -68, 87), 65), (1860, 1344), -1),
    "plan": (camera("Plan", (0, 0, 1250), (0, 0, 0), 65), (1920, 1664), -1),
    "low": (camera("Lower left", (-345, -1190, 577), (0, -2, 55), 70), (2160, 1250), 0.09),
    "pickup": (camera("Stylus", (288, -391, 373), (97, -9, 100), 62), (1920, 1320), 0.38),
    "bearing": (camera("Pivot", (355, -112, 311), (151, 111, 107), 69), (1860, 1344), -1),
    "controls": (camera("Transport", (-346, -485, 290), (-132, -127, 70), 63), (1920, 1250), 0.5),
}
views["plan"][0].data.type = "ORTHO"
views["plan"][0].data.ortho_scale = 548


def show(name):
    cam, (w, h), progress = views[name]
    scene.camera = cam
    scene.render.resolution_x = w
    scene.render.resolution_y = h
    set_pose(progress)
    bpy.context.view_layer.update()
    scene.render.filepath = str(out / (name + ".png"))


show("hero")
if "--save" in args:
    # Keep the project portable and the saved viewport framed on the complete deck.
    scene.render.filepath = "//hero.png"
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == "VIEW_3D":
                v = area.spaces.active
                v.clip_end = 12000
                v.region_3d.view_location = (0, 0, 60)
                v.region_3d.view_distance = 720
                v.region_3d.view_perspective = "CAMERA"
                v.overlay.show_overlays = False
                v.shading.color_type = "MATERIAL"
    for ob in scene.objects:
        ob.select_set(ob.type == "FONT")
    bpy.context.view_layer.objects.active = next(o for o in scene.objects if o.type == "FONT")
    bpy.ops.object.convert(target="MESH")
    bpy.ops.object.select_all(action="DESELECT")
    filepath = out / "Moonwake.blend"
    bpy.data.orphans_purge(do_recursive=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(filepath), compress=True)
for name in views:
    if __name__ == "__main__" and (name in args or not any(v in args for v in views)):
        show(name)
        print("Rendering", name, flush=True)
        bpy.ops.render.render(write_still=True)
