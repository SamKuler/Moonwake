"""Bake rotating tape-machine parts from a shared Blender scene."""
import argparse
import json
import math
from pathlib import Path
import sys
import time

import bpy
from mathutils import Vector

parser = argparse.ArgumentParser()
parser.add_argument('--scene', required=True)
parser.add_argument('--output-dir', required=True)
parser.add_argument('--step', type=float, default=1.5)
parser.add_argument('--ppu', type=int, default=200)
parser.add_argument('--metal', action='store_true')
args = parser.parse_args(sys.argv[sys.argv.index('--') + 1:])
out = Path(args.output_dir)
(out / 'frames').mkdir(parents=True, exist_ok=True)
bpy.ops.wm.open_mainfile(filepath=str(Path(args.scene).resolve()))
scene = bpy.context.scene
camera = scene.camera
theta = math.radians(18)
scene.cycles.samples = 40
scene.render.use_persistent_data = True
if args.metal:
    preferences = bpy.context.preferences.addons['cycles'].preferences
    preferences.compute_device_type = 'METAL'
    preferences.get_devices()
    for device in preferences.devices:
        device.use = device.type == 'METAL'
    scene.cycles.device = 'GPU'
scene.render.threads_mode = 'FIXED'
scene.render.threads = 6
scene.render.film_transparent = True
scene.render.image_settings.file_format = 'PNG'
scene.render.image_settings.color_mode = 'RGBA'
scene.render.image_settings.color_depth = '8'
baseline = {o: (o.hide_render, o.visible_camera) for o in scene.objects if o.type == 'MESH'}


def projected_bounds(objects):
    bpy.context.view_layer.update()
    deps = bpy.context.evaluated_depsgraph_get()
    points = [obj.matrix_world @ Vector(v)
              for original in objects for obj in [original.evaluated_get(deps)]
              for v in obj.bound_box]
    xs = [p.x for p in points]
    qs = [p.y * math.sin(theta) + p.z * math.cos(theta) for p in points]
    return [min(xs), min(qs), max(xs), max(qs)]


def frame(rect, anchor):
    x0, q0, x1, q1 = rect
    width = math.ceil((x1 - x0) * args.ppu - 1e-4) + 32
    height = math.ceil((q1 - q0) * args.ppu - 1e-4) + 32
    cx, cq = (x0 + x1) / 2, (q0 + q1) / 2
    target = Vector((cx, cq * math.sin(theta), cq * math.cos(theta)))
    scene.render.resolution_x, scene.render.resolution_y = width, height
    scene.render.resolution_percentage = 100
    camera.data.ortho_scale = max(width, height) / args.ppu
    camera.location = target + Vector((0, -20 * math.cos(theta), 20 * math.sin(theta)))
    camera.rotation_euler = (target - camera.location).to_track_quat('-Z', 'Y').to_euler()
    aq = anchor[1] * math.sin(theta) + anchor[2] * math.cos(theta)
    return {'frameSize': [width, height], 'worldAnchor': anchor,
            'pivotPixels': [width / 2 + args.ppu * (anchor[0] - cx), height / 2 - args.ppu * (aq - cq)],
            'exportPPU': args.ppu, 'worldProjectionBounds': rect}


def primary(objects):
    for obj, (hidden, _) in baseline.items():
        obj.hide_render = hidden
        obj.visible_camera = obj in objects
        obj.visible_diffuse = True
        obj.visible_glossy = True
        obj.visible_shadow = True
        obj.visible_transmission = True


parts = {}
for side in ('left', 'right'):
    source = [o for o in scene.objects if o.get('assetGroup') == 'reel_' + side]
    parts[side] = {
        'plate': [o for o in source if o.name.startswith('Upper precision circular reel plate')],
        'hub': [o for o in source if o.name.startswith(('Reel centre fastening ring', 'Satin hub grip',
                                                       'Hub polished lip', 'Hub horizontal spindle grip'))],
    }

contract = {'schema': 'MoonwakeTapeAtlasExport/1', 'assets': {}}
started = time.monotonic()
for side in ('left', 'right'):
    anchor = [-2.47 if side == 'left' else 2.47, 1.52, .85]
    plate = parts[side]['plate']
    hub = parts[side]['hub']
    handle = next(o for o in hub if o.name.startswith('Hub horizontal spindle grip'))
    for kind, period, columns in (('plate', 120, 8), ('hub', 180, 10)):
        group = parts[side][kind]
        rect = projected_bounds(group)
        entry = frame(rect, anchor)
        count = round(period / args.step)
        rows = math.ceil(count / columns)
        asset_id = 'tape_' + kind + '_' + side + '_atlas'
        entry.update({'file': asset_id + '.png', 'kind': 'phase-atlas', 'periodDegrees': period,
                      'stepDegrees': args.step, 'frameCount': count, 'columns': columns, 'rows': rows,
                      'phaseDirection': 1, 'pixelSize': [entry['frameSize'][0] * columns,
                                                       entry['frameSize'][1] * rows],
                      'frames': []})
        primary(group)
        for index in range(count):
            angle = math.radians(index * args.step)
            for obj in plate:
                obj.rotation_euler.z = angle
            handle.rotation_euler.z = angle
            path = out / 'frames' / (asset_id + '-%03d.png' % index)
            scene.render.filepath = str(path)
            bpy.ops.render.render(write_still=True)
            entry['frames'].append(str(path.relative_to(out)))
            if index % 20 == 0:
                print('ATLAS_PROGRESS', side, kind, index + 1, count, round(time.monotonic() - started, 1), flush=True)
        contract['assets'][asset_id] = entry
        (out / 'atlas-contract.json').write_text(json.dumps(contract, indent=2) + '\n')
        for obj in plate:
            obj.rotation_euler.z = 0
        handle.rotation_euler.z = 0
        print('ATLAS_FRAMES_READY', asset_id, flush=True)
print('ALL_ATLAS_FRAMES_READY', round(time.monotonic() - started, 1), flush=True)
