"""Bake the populated playback panel on the folded deck in the shared Cycles scene."""

import argparse
import json
import math
from pathlib import Path
import runpy
import sys

import bpy
from mathutils import Matrix, Vector

parser = argparse.ArgumentParser()
parser.add_argument("--output-dir", type=Path, required=True)
parser.add_argument("--metal", action="store_true")
parser.add_argument("--proof", action="store_true")
parser.add_argument("--beauty", action="store_true")
args = parser.parse_args(sys.argv[sys.argv.index("--") + 1 :])
out = args.output_dir.resolve()
out.mkdir(parents=True, exist_ok=True)
sys.dont_write_bytecode = True
sys.argv.append("--skip-preview")
deck = runpy.run_path(str(Path(__file__).with_name("build_scene.py")))
scene, projection = deck["scene"], deck["projection"]
for obj in list(scene.objects):
    if str(obj.get("assetGroup", "")).startswith("console_"):
        bpy.data.objects.remove(obj, do_unlink=True)

scene.cycles.samples = 12 if args.proof else 64
scene.render.use_persistent_data = True
scene.render.threads_mode = "FIXED"
scene.render.threads = 6
if args.metal:
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "METAL"
    prefs.get_devices()
    for device in prefs.devices:
        device.use = device.type == "METAL"
    if not any(device.use for device in prefs.devices):
        raise RuntimeError("No Metal render device")
    scene.cycles.device = "GPU"

# Local face coordinates are hundredths of a world unit, positive Y towards the bottom.
plane = Matrix.Translation(projection.lip) @ Matrix.Rotation(math.pi / 2 - projection.elevation, 4, "X")
datum = projection.project(*projection.lip)[1]
panel_height = round(projection.panel_height * 100)
width, overlap, scale = 1000, 8, 2 if args.proof else 3
layout = {"width": width, "height": panel_height, "overlap": overlap, "scale": scale}
housing = deck["housing"]
# Preserve the planar face normal across the n-gons left by the socket cuts.
housing.data.polygons[2].use_smooth = False
mat = deck["mat"]
chrome, steel, shade = deck["steel"], deck["cap"], deck["slotmat"]
black = mat("Graphite enamel", (0.031, 0.034, 0.038), 0.38, 0.33)
rim = mat("Chamfered gunmetal", (0.083, 0.089, 0.095), 0.82, 0.32)
resin = mat("Piano key resin", (0.053, 0.057, 0.062), 0.18, 0.36)
black_print = mat("Panel ink", (0.009, 0.011, 0.014), 0.06, 0.56)
red = mat("Overload ink", (0.46, 0.035, 0.012), 0.06, 0.44)
rubber = deck["rubber"]
dial = mat("Diamond turned aluminium", (0.49, 0.49, 0.46), 0.94, 0.32)
shader = dial.node_tree.nodes.get("Principled BSDF")
shader.inputs["Anisotropic"].default_value = 0.82
tangent = dial.node_tree.nodes.new("ShaderNodeTangent")
tangent.direction_type = "RADIAL"
dial.node_tree.links.new(tangent.outputs[0], shader.inputs["Tangent"])
paper = mat("Backlit vellum", (0.84, 0.54, 0.21), 0.0, 0.74)
shader = paper.node_tree.nodes.get("Principled BSDF")
shader.inputs["Emission Color"].default_value = (1, 0.57, 0.19, 1)
shader.inputs["Emission Strength"].default_value = 0.82
lens = mat("Anti-reflective optical glass", (0.985, 0.99, 1), 0, 0.085)
shader = lens.node_tree.nodes.get("Principled BSDF")
shader.inputs["Transmission Weight"].default_value = 1
shader.inputs["IOR"].default_value = 1.21
screen = mat("Smoked display backing", (0.006, 0.009, 0.012), 0.18, 0.28)
ink = mat("Ivory legend", (0.79, 0.80, 0.76), 0, 0.52)
font = bpy.data.fonts.load("/System/Library/Fonts/Supplemental/Arial Bold.ttf")
moving = {}
indicators = []
root = None


def local(x, y, z):
    return Vector(((x - 500) / 100, -y / 100, z / 100))


def project(x, y, z):
    u, v = projection.project(*(plane @ local(x, y, z)))
    return [round(u * 100 + 500, 3), round((datum - v) * 100, 3)]


def attach(obj, x, y, z, angle=0):
    obj.matrix_world = plane @ Matrix.Translation(local(x, y, z)) @ Matrix.Rotation(-angle, 4, "Z")
    if root is not None:
        obj.parent = root
        obj.matrix_parent_inverse = root.matrix_world.inverted()
    return obj


def block(name, x, y, z, w, h, t, material, bevel=0.5, angle=0):
    obj = deck["box"](name, (0, 0, 0), (w / 100, h / 100, t / 100), material, "panel", bevel / 100)
    return attach(obj, x, y, z, angle)


def disc(name, x, y, z, r, t, material, b=0.4, n=96):
    obj = deck["cyl"](name, (0, 0, 0), r / 100, t / 100, material, "panel", b / 100, n)
    return attach(obj, x, y, z)


def ring(name, x, y, z, r, inner, t, material):
    obj = deck["ring"](name, (0, 0, 0), r / 100, inner / 100, t / 100, material, "panel")
    return attach(obj, x, y, z)


def label(text, x, y, z, size, material=black_print, spacing=1.0):
    curve = bpy.data.curves.new(text, "FONT")
    curve.font = font
    curve.body = text
    curve.align_x = curve.align_y = "CENTER"
    curve.size = size / 100
    curve.space_character = spacing
    curve.extrude = 0.00025
    obj = bpy.data.objects.new("Print · " + text, curve)
    scene.collection.objects.link(obj)
    curve.materials.append(material)
    return attach(obj, x, y, z)


def bore(obj, target=housing):
    obj.hide_render = True
    obj.display_type = "WIRE"
    obj.hide_set(True)
    cut = target.modifiers.new("Recess · " + obj.name, "BOOLEAN")
    cut.operation = "DIFFERENCE"
    cut.object = obj


def frame(name, x, y, w, h, edge, depth, material):
    bore(block(name + " pocket", x, y, -5, w - 2, h - 2, 26, None, 1.2))
    # Offset front and back lips give the aperture an actual inner wall.
    bezel = block(name + " flange", x, y, 0, w, h, depth, material, 0)
    bore(block(name + " opening", x, y, 0, w - 2 * edge, h - 2 * edge, depth + 8, None, 1), bezel)
    bevel = bezel.modifiers.new("Polished lip", "BEVEL")
    bevel.width = 0.004
    bevel.segments = 3
    return bezel


def pivot(name, x, y, z):
    obj = bpy.data.objects.new(name, None)
    scene.collection.objects.link(obj)
    obj.matrix_world = plane @ Matrix.Translation(local(x, y, z))
    obj.empty_display_size = 0.08
    return obj


variants = []


def legend(name, x, y, z, coords, alternate=None, solid=False):
    # Enamel legends travel with each molded key. Toggle-dependent symbols share its face.
    if solid:
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata([local(x + dx, y + dy, z) for dx, dy in coords], [], [tuple(range(len(coords)))])
        mesh.update()
    else:
        mesh = bpy.data.curves.new(name, "CURVE")
        mesh.dimensions = "3D"
        mesh.bevel_depth = 0.010
        mesh.bevel_resolution = 2
        line = mesh.splines.new("POLY")
        line.points.add(len(coords) - 1)
        for pt, (dx, dy) in zip(line.points, coords):
            pt.co = (*local(x + dx, y + dy, z), 1)
    obj = bpy.data.objects.new(name, mesh)
    scene.collection.objects.link(obj)
    mesh.materials.append(ink)
    obj.matrix_world = plane
    obj.parent = root
    obj.matrix_parent_inverse = root.matrix_world.inverted()
    if alternate is not None:
        variants.append((obj, alternate))


def symbol(name, x, y, z):
    def stroke(coords, alt=None):
        legend(name + " legend", x, y, z, coords, alt)

    def triangle(points, alt=None):
        legend(name + " legend", x, y, z, points, alt, True)

    if name in ("previous", "next"):
        s = 1 if name == "next" else -1
        triangle([(-8 * s, -9), (-8 * s, 9), (6 * s, 0)])
        stroke([(8 * s, -9), (8 * s, 9)])
    elif name == "play":
        triangle([(-6, -11), (-6, 7), (9, -2)], False)
        for s in (-4, 4):
            legend(
                name + " pause",
                x,
                y - 2,
                z,
                [(s - 1.8, -8), (s + 1.8, -8), (s + 1.8, 8), (s - 1.8, 8)],
                True,
                True,
            )
    elif name == "shuffle":
        for s in (-1, 1):
            stroke([(-9, -5 * s), (-5, -5 * s), (-3, -4 * s), (4, 4 * s), (6, 5 * s), (9, 5 * s)])
            stroke([(5, 1 * s), (9, 5 * s), (5, 9 * s)])
    elif name == "repeat":
        for s in (-1, 1):
            stroke([(-8 * s, -2 * s), (-8 * s, -5 * s), (8 * s, -5 * s)])
            stroke([(4 * s, -9 * s), (8 * s, -5 * s), (4 * s, -1 * s)])
        stroke([(-2, -1), (0, -3), (0, 3)], True)
    else:
        for dy, w in [(-6, 3), (0, 3), (6, -2)]:
            stroke([(-8, dy), (w, dy)], False)
        triangle([(4, 2), (4, 10), (10, 6)], False)
        stroke(
            [(8 * math.sin(i / 40 * 4.8 + 0.74), -8 * math.cos(i / 40 * 4.8 + 0.74)) for i in range(41)], True
        )
        stroke([(0, -10), (0, 0)], True)


# A single smoked window accepts the album, two lines of metadata and the time ruler.
frame("Display", 363, 63, 408, 96, 4, 5, black)
block("OLED carrier", 363, 63, -4.8, 406, 94, 2, screen, 1)
block("Display window", 363, 63, -1, 401, 89, 1.3, lens, 0.56)
layout["screen"] = [167, 23, 392, 80]


def meter(x, side):
    y = 93
    frame("Meter " + side, x, y, 158, 112, 4.3, 6, rim)
    block("Meter light box", x, y, -10, 156, 110, 2, black, 1)
    block("Meter dial", x, y, -8, 154, 108, 1, paper, 0.2)
    block("Meter glass", x, y, 0.25, 150, 104, 1.8, lens, 0.45)
    zero, pp = -55, 72.212

    def mark(ratio, radius):
        a = math.radians(zero + pp * ratio)
        return x + radius * math.sin(a), y + 47 - radius * math.cos(a)

    bpy.ops.object.light_add(type="AREA")
    lamp = attach(bpy.context.object, x, y - 49, -2.2)
    lamp.name = "Meter wash " + side
    lamp.data.shape = "RECTANGLE"
    lamp.data.size = 1.27
    lamp.data.size_y = 0.024
    lamp.data.energy = 0.29
    lamp.data.color = (1, 0.50, 0.12)
    lamp.rotation_euler.x += math.radians(103)
    for start, end, m, thick in [(0, 1, black_print, 1.25), (1, 10**0.15, red, 3.3)]:
        path = bpy.data.curves.new("Scale", "CURVE")
        path.dimensions = "3D"
        path.bevel_depth = thick / 200
        path.bevel_resolution = 2
        points = path.splines.new("POLY")
        points.points.add(64)
        for i, p in enumerate(points.points):
            sx, sy = mark(start + (end - start) * i / 64, 66)
            p.co = (*local(sx, sy, -7.46), 1)
        obj = bpy.data.objects.new("VU arc", path)
        scene.collection.objects.link(obj)
        obj.matrix_world = plane
        path.materials.append(m)
    for db in [-20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3]:
        major = db in (-20, -10, -5, 0, 3)
        val = 10 ** (db / 20)
        color = red if db >= 0 else black_print
        mx, my = mark(val, 61.5 if major else 63)
        block(
            "Graduation", mx, my, -7.4, 1.1, 9 if major else 6, 0.15, color, 0, math.radians(zero + pp * val)
        )
        if major:
            label("+3" if db == 3 else str(db), *mark(val, 77), -7.42, 13, color)
    label("VU", x, y + 12, -7.42, 14, black_print, 1.11)
    disc("Meter needle pivot", x, y + 47, -5, 7, 3, black, 0.35)
    layout[side] = project(x, y + 47, -4)
    angle = math.radians(-14 if side == "L" else 7)
    indicators.append(
        block(
            "Live " + side + " needle",
            x + 38 * math.sin(angle),
            y + 47 - 38 * math.cos(angle),
            -4,
            1.5,
            76,
            0.38,
            black_print,
            0.15,
            angle,
        )
    )
    label(side, x, 163, 0.05, 10.5, black_print, 1.25)


meter(664, "L")
meter(830, "R")
label("MOONWAKE", 747, 18, 0.05, 13, black_print, 1.5)
for x in (620, 874):
    block("Wordmark rule", x, 18, 0.06, 73, 0.75, 0.08, black_print, 0)

# The knob and its radial milling share one shaft.
x, y = 81, 91
bore(disc("Shaft bore", x, y, -4, 13, 24, None, 0))
disc("Volume bushing", x, y, 2, 19, 6, chrome)
disc("Knob seat", x, y, 1, 45, 3, black, 0.7)
disc("Turned rim", x, y, 11, 41, 16, rim, 1.4, 160)
for i in range(96):
    a = math.tau * i / 96
    block("Grip flute", x + 41 * math.cos(a), y + 41 * math.sin(a), 12, 1.2, 1.35, 12, steel, 0.39, a)
disc("Chamfer", x, y, 19, 41, 3, chrome, 1.25, 160)
disc("Control face", x, y, 21, 39, 3.5, dial, 1, 160)
ring("Spun edge", x, y, 22.8, 37.9, 37.3, 0.25, steel)
layout["volume"] = project(x, y, 23)
indicators.append(block("Rotating volume index", x, y - 24, 23, 3.1, 19, 0.62, black_print, 0.22))
for i in range(-15, 16):
    a = math.radians(i * 8.8)
    major = i % 3 == 0
    r = 52 if major else 50
    block(
        "Volume division",
        x + math.sin(a) * r,
        y - math.cos(a) * r,
        0.08,
        1.65 if major else 1,
        8 if major else 4,
        0.1,
        black_print,
        0,
        a,
    )
    if i % 6 == 3:
        label(str((i + 15) // 3), x + 64 * math.sin(a), y - 64 * math.cos(a), 0.06, 10)
label("VOLUME", x, 164, 0.06, 12, spacing=1.25)

# Key plungers travel normal to the face. All six share keyframe positions.
for name, x in [("previous", 196), ("play", 273), ("next", 350)]:
    y = 150
    frame(name, x, y, 76, 55, 2.7, 3, black)
    block("Switch bed", x, y, -10, 72, 52, 2, shade, 0.5)
    root = pivot(name, x, y, 0)
    moving[name] = root
    block("Plunger", x, y, 0, 66, 44, 12, black, 1.5)
    block("Key shoulder", x, y, 6, 68, 47, 10, black, 2.3)
    block("Bevel", x, y, 10, 66.4, 45.4, 2.7, rim, 1.15)
    block("Key face", x, y, 11.1, 65, 44, 2.8, resin, 1.38)
    if name == "play":
        block("Run lamp channel", x, y + 15, 12.5, 19, 3.4, 0.45, shade, 0.2)
        block("Run lamp diffuser", x, y + 15, 12.8, 17, 2.2, 0.4, rim, 0.16)
    symbol(name, x, y, 12.66)
    layout[name] = project(x, y, 12.5)
    root = None

for name, x in [("shuffle", 425), ("repeat", 483), ("queue", 541)]:
    y = 150
    bore(disc("Switch bore", x, y, -2, 20.5, 22, None, 0))
    disc("Seat", x, y, -0.6, 22.9, 1.8, rubber, .42)
    ring("Button ferrule", x, y, 0.95, 22, 19.1, 2.4, steel)
    ring("Inner reveal", x, y, 1, 19.2, 18.2, 1.1, shade)
    disc("Switch socket", x, y, -8, 20, 3, shade)
    root = pivot(name, x, y, 0)
    moving[name] = root
    disc("Actuator", x, y, 1, 17, 14, rubber, 0.6)
    disc("Switch cap", x, y, 8, 18, 8, black, 1.9)
    disc("Enamel inset", x, y, 11.8, 16.4, 1.9, resin, 0.92)
    ring("Polished edge", x, y, 11.8, 16.8, 16.25, .54, rim)
    symbol(name, x, y, 12.9)
    layout[name] = project(x, y, 12.75)
    root = None
    disc("Indicator seat", x, 119, 0.05, 3.35, 0.9, black, 0.36)
    ring("Indicator bezel", x, 119, .46, 3.05, 2.35, .42, steel)
    disc("Indicator lens", x, 119, 0.65, 2.35, 1.1, rim, 0.45)

# Three detents on the reference switch, with a threaded collar and ball joint.
x, y = 963, 95
bore(disc("Lever bore", x, y, -4, 9, 24, None, 0))
ring("Washer", x, y, 1.25, 17, 8, 3, steel)
disc("Nut", x, y, 4, 13, 5, chrome, 0.7, 6)
disc("Socket", x, y, 7, 9, 5, shade, 0.6)
root = pivot("0 VU reference", x, y, 10)
lever = root
disc("Pivot ball", x, y, 10, 7, 10, steel, 3.8)
disc("Lever stem", x, y, 29, 3.8, 39, chrome, 0.6)
disc("Toggle grip", x, y, 50, 6, 15, black, 2.9)
disc("Handle tip", x, y, 57, 5, 3, steel, 1.2)
root = None
label("0 VU", x, 37, 0.08, 12, spacing=1.15)
label("dBFS", x, 161, 0.08, 10.5)
for k, db in enumerate(("-18", "-12", "-6")):
    label(db, 928, 67 + 28 * k, 0.08, 10)
    disc("Range indicator", 942, 67 + 28 * k, 0.1, 2.25, 0.8, black, 0.35)
    layout.setdefault("detents", []).append(project(942, 67 + 28 * k, 0.5))
layout["reference"] = project(x, y, 10)
for x in (19, 981):
    for y in (13, 182):
        disc("Countersink", x, y, 0.09, 4.8, 0.6, shade, 0.19)
        disc("Flush fastener", x, y, 0.6, 3.9, 1.25, steel, 0.46)
        block("Slot", x, y, 1.3, 6, 0.95, 0.2, shade, 0.06, math.radians(35))

for frame_number, offset, angle in [(1, 0, -36), (2, -8, 0), (3, 0, 36), (4, -8, 0)]:
    for obj, alt in variants:
        obj.hide_render = alt != (frame_number > 2)
        obj.keyframe_insert(data_path="hide_render", frame=frame_number)
        obj.hide_viewport = obj.hide_render
        obj.keyframe_insert(data_path="hide_viewport", frame=frame_number)
    for name, button in moving.items():
        if frame_number == 1:
            button["rest"] = list(button.location)
        button.location = Vector(button["rest"]) + plane.to_3x3() @ Vector((0, 0, offset / 100))
        button.keyframe_insert(data_path="location", frame=frame_number)
    lever.rotation_euler.x = math.pi / 2 - projection.elevation + math.radians(angle)
    lever.keyframe_insert(data_path="rotation_euler", frame=frame_number)
scene.frame_start = 1
scene.frame_end = 4
scene.frame_set(1)
scene.timeline_markers.new("Ready / -18", frame=1)
scene.timeline_markers.new("Pressed / -12", frame=2)
scene.timeline_markers.new("Alternate / -6", frame=3)
scene.timeline_markers.new("Alternate pressed / -12", frame=4)
projection.setup(scene, 2200, 1280, 200, 0, -0.47)
scene.render.filepath = "//tape-machine.png"
(out / "panel.json").write_text(json.dumps(layout, indent=2) + "\n")
bpy.ops.wm.save_as_mainfile(filepath=str(out / "panel.blend"))
if args.beauty:
    scene.render.filepath = str(out / "tape-machine.png")
    bpy.ops.render.render(write_still=True)
# The app redraws only these indicators from the live audio state.
for obj in indicators:
    obj.hide_render = True
projection.setup(
    scene,
    width * scale,
    (panel_height + overlap) * scale,
    100 * scale,
    0,
    datum - (panel_height - overlap) / 200,
)
for index in range(1, 2 if args.proof else 5):
    scene.frame_set(index)
    scene.render.filepath = str(out / f"panel-{index}.png")
    bpy.ops.render.render(write_still=True)
    print("PANEL", index, flush=True)
