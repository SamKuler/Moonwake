"""Shared optical axis and off-axis image crops for Moonwake tape assets."""
import math

import bpy
from mathutils import Matrix, Vector


elevation = math.radians(28)
sine, cosine = math.sin(elevation), math.cos(elevation)
target = Vector((0, .5, -.45))
distance = 41.0
eye = target + Vector((0, -cosine, sine)) * distance
lip = Vector((0, -2.65, -.22))
panel_height = 2.0
# Measure screen distances in world units on the tilted control surface.
focal = distance + (lip.y - target.y) * cosine - (lip.z - target.z) * sine
panel = Matrix.Translation(lip) @ Matrix.Rotation(-elevation, 4, 'X') @ Matrix.Translation(-lip)


def project(x, y, z):
    dy, dz = y - target.y, z - target.z
    scale = focal / (distance + dy * cosine - dz * sine)
    return x * scale, (dy * sine + dz * cosine) * scale


def contract():
    return {'type': 'perspective', 'elevationDegrees': math.degrees(elevation),
            'sinElevation': sine, 'cosElevation': cosine, 'target': list(target),
            'distance': distance, 'focalWorld': focal, 'panelTop': list(lip),
            'pixelsPerWorldUnit': 200, 'previewPixelsPerWorldUnit': 160,
            'worldAxes': {'x': 'right', 'y': 'toward machine back', 'z': 'up'}}


def bounds(objects):
    bpy.context.view_layer.update()
    deps = bpy.context.evaluated_depsgraph_get()
    points = [project(*(obj.matrix_world @ Vector(corner)))
              for source in objects for obj in [source.evaluated_get(deps)] for corner in obj.bound_box]
    xs, qs = zip(*points)
    return [min(xs), min(qs), max(xs), max(qs)]


def setup(scene, width, height, ppu, cx, cq):
    # Moving the camera to each sprite would change its perspective. Shift only the sensor.
    scene.render.resolution_x, scene.render.resolution_y = width, height
    scene.render.resolution_percentage = 100
    camera = scene.camera
    camera.location = eye
    camera.rotation_euler = (target - eye).to_track_quat('-Z', 'Y').to_euler()
    camera.data.type = 'PERSP'
    camera.data.sensor_fit = 'AUTO'
    camera.data.sensor_width = 36
    scale = ppu / max(width, height)
    camera.data.lens = 36 * focal * scale
    camera.data.shift_x, camera.data.shift_y = cx * scale, cq * scale


def frame(scene, rect, anchor, ppu, pad=16):
    x0, q0, x1, q1 = rect
    width = math.ceil((x1 - x0) * ppu) + 2 * pad
    height = math.ceil((q1 - q0) * ppu) + 2 * pad
    cx, cq = (x0 + x1) / 2, (q0 + q1) / 2
    setup(scene, width, height, ppu, cx, cq)
    x, q = project(*anchor)
    return {'frameSize': [width, height], 'worldAnchor': anchor,
            'pivotPixels': [width / 2 + ppu * (x - cx), height / 2 - ppu * (q - cq)],
            'exportPPU': ppu, 'worldProjectionBounds': rect}
