"""Physical front controls for the 1000 by 200 logical-pixel tape console."""
import math


def build_console(context):
    bpy, scene, groups = (context[key] for key in ('bpy', 'scene', 'groups'))
    box, cyl, ring = (context[key] for key in ('box', 'cyl', 'ring'))
    face, cap, steel, dark, plastic, slotmat = (
        context[key] for key in ('face', 'cap', 'steel', 'dark', 'plastic', 'slotmat'))
    from mathutils import Matrix, Vector

    theta = math.radians(18)
    sine, cosine = math.sin(theta), math.cos(theta)
    front_y, top_z = -2.73, -.22
    top_q = front_y * sine + top_z * cosine

    obsolete = [obj for obj in scene.objects if obj.type == 'MESH' and (
        str(obj.get('assetGroup', '')).startswith(('key_', 'export_key_', 'console_', 'bezel_', 'knob'))
        or obj.name.startswith(('Front console rail', 'Dark console lower edge')))]
    removed_names = [obj.name for obj in obsolete]
    for obj in obsolete:
        bpy.data.objects.remove(obj, do_unlink=True)
    for name in list(groups):
        groups[name] = [obj for obj in scene.objects if obj.get('assetGroup') == name]

    def world_point(x, y):
        return [(x - 500) / 100, front_y, top_z - y / (100 * cosine)]

    def projected_bounds(objects):
        bpy.context.view_layer.update()
        deps = bpy.context.evaluated_depsgraph_get()
        points = [evaluated.matrix_world @ Vector(point)
                  for obj in objects for evaluated in [obj.evaluated_get(deps)]
                  for point in evaluated.bound_box]
        xs = [point.x for point in points]
        qs = [point.y * sine + point.z * cosine for point in points]
        return [min(xs), min(qs), max(xs), max(qs)]

    def align_projected(objects, rect):
        x, y, width, height = rect
        bounds = projected_bounds(objects)
        target_x = (x + width * .5 - 500) / 100
        target_q = top_q - (y + height * .5) / 100
        delta = Vector((target_x - (bounds[0] + bounds[2]) * .5, 0,
                        (target_q - (bounds[1] + bounds[3]) * .5) / cosine))
        for obj in objects:
            obj.location += delta
        bpy.context.view_layer.update()
        return delta

    # The panel top is the continuation of the front lip, with a small machined edge.
    panel_group = 'console_panel'
    panel_height = 2 / cosine
    panel_centre = world_point(500, 100)
    panel_centre[1] += .08
    box('Console continuous front face', panel_centre,
        (10, .16, panel_height), face, panel_group, .018)

    def bezel(name, rect):
        x, y, width, height = rect
        centre = world_point(x + width * .5, y + height * .5)
        w, h, edge, depth = width / 100, height / (100 * cosine), .035, .035
        box(name + ' dark rebate', (centre[0], front_y - depth * .5, centre[2]),
            (w, depth, h), slotmat, name, .018)
        for side in (-1, 1):
            box(name + ' side rim', (centre[0] + side * (w - edge) * .5, front_y - .038, centre[2]),
                (edge, .036, h), cap, name, .009)
            box(name + ' horizontal rim', (centre[0], front_y - .038, centre[2] + side * (h - edge) * .5),
                (w, .036, edge), cap, name, .009)
        delta = align_projected(groups[name], rect)
        return [centre[i] + delta[i] for i in range(3)]

    bezel_specs = {
        'console_vu_left': (178, 56.5, 148, 87),
        'console_vu_right': (338, 56.5, 148, 87),
        'console_counter': (512, 34, 352, 56),
        'console_key_bank': (512, 102, 352, 64),
    }
    bezel_anchors = {name: bezel(name, rect) for name, rect in bezel_specs.items()}

    # Each physical key exists once. Its cap travels into this same mounting well.
    key_specs = {
        'previous': ('main', (544, 111, 52, 46)),
        'play': ('play', (599, 111, 60, 46)),
        'next': ('main', (662, 111, 52, 46)),
        'shuffle': ('aux', (730, 115, 32, 38)),
        'repeat': ('aux', (765, 115, 32, 38)),
        'queue': ('aux', (800, 115, 32, 38)),
    }
    key_records = {}
    for key_name, (kind, rect) in key_specs.items():
        group = 'console_key_' + key_name
        base = box(key_name + ' metal key well', (0, 0, .08), (.76, .72, .15), cap, group, .035)
        box(key_name + ' dark key recess', (0, 0, .17), (.67, .63, .07), slotmat, group, .025)
        keycap = box(key_name + ' moving keycap', (0, 0, .31), (.57, .53, .20), plastic, group, .028)
        scale_x = rect[2] / 100 / .76
        scale_yz = rect[3] / 100 / (.72 * cosine + (.41 - .005) * sine)
        origin = world_point(rect[0] + rect[2] * .5, rect[1] + rect[3] * .5)
        # Seat the metal key well on the control-bank rim face.
        origin[1] -= .056
        transform = Matrix.Translation(origin) @ Matrix.Rotation(math.pi / 2, 4, 'X') @ Matrix.Diagonal((scale_x, scale_yz, scale_yz, 1))
        bpy.context.view_layer.update()
        for obj in groups[group]:
            obj.matrix_world = transform @ obj.matrix_world
        bounds = projected_bounds(groups[group])
        fit_yz = (rect[3] / 100) / (bounds[3] - bounds[1])
        fit = Matrix.Translation(origin) @ Matrix.Diagonal((1, fit_yz, fit_yz, 1)) @ Matrix.Translation(Vector(origin) * -1)
        for obj in groups[group]:
            obj.matrix_world = fit @ obj.matrix_world
        scale_yz *= fit_yz
        shift = align_projected(groups[group], rect)
        anchor = [origin[i] + shift[i] for i in range(3)]
        face_up = [anchor[0], anchor[1] - .41 * scale_yz, anchor[2]]
        travel = .08 * scale_yz
        key_records[key_name] = {
            'kind': kind, 'group': group, 'rectLogical': list(rect),
            'worldAnchor': anchor, 'capObject': keycap.name,
            'capUpLocationWorld': list(keycap.location),
            'capDownTranslationWorld': [0, travel, 0],
            'faceCenterUpWorld': face_up,
            'faceCenterDownWorld': [face_up[0], face_up[1] + travel, face_up[2]],
            'targetLogicalSize': list(rect[2:]),
        }

    # The knob occupies its actual inset image frame; the host supplies the live scale.
    knob_group = 'console_knob'
    ring('Console knob mounting bezel', (0, 0, .07), .55, .46, .10, cap, knob_group)
    cyl('Console knob dark body', (0, 0, .13), .455, .20, dark, knob_group, .025)
    cyl('Console knob satin face', (0, 0, .255), .42, .12, cap, knob_group, .045)
    ring('Console knob face bevel', (0, 0, .313), .377, .355, .013, steel, knob_group)
    knob_rect = (894, 64, 68, 68)
    knob_origin = world_point(928, 98)
    rotation = Matrix.Translation(knob_origin) @ Matrix.Rotation(math.pi / 2, 4, 'X')
    bpy.context.view_layer.update()
    for obj in groups[knob_group]:
        obj.matrix_world = rotation @ obj.matrix_world
    bounds = projected_bounds(groups[knob_group])
    knob_scale = min(.68 / (bounds[2] - bounds[0]), .68 / (bounds[3] - bounds[1]))
    transform = Matrix.Translation(knob_origin) @ Matrix.Diagonal((knob_scale, knob_scale, knob_scale, 1)) @ Matrix.Translation(Vector(knob_origin) * -1)
    for obj in groups[knob_group]:
        obj.matrix_world = transform @ obj.matrix_world
    shift = align_projected(groups[knob_group], knob_rect)
    knob_anchor = [knob_origin[i] + shift[i] for i in range(3)]

    assets = {
        'tape_console_panel': {'group': panel_group, 'worldAnchor': panel_centre,
            'extra': {'scalePolicy': 'nine-slice', 'logicalReferenceSize': [1000, 200],
                      'recommendedDestinationInsetsLogicalPixels': {'left': 3, 'top': 1, 'right': 3, 'bottom': 3}}},
        'tape_control_bezel': {'group': 'console_vu_left', 'worldAnchor': bezel_anchors['console_vu_left'],
            'extra': {'scalePolicy': 'nine-slice', 'logicalReferenceSize': [148, 87],
                      'recommendedDestinationInsetsLogicalPixels': {'left': 4, 'top': 4, 'right': 4, 'bottom': 4},
                      'innerFaceColorSRGB': '#111416'}},
        'tape_knob_front': {'group': knob_group, 'worldAnchor': knob_anchor,
            'extra': {'scalePolicy': 'uniform',
                      'faceCenterWorld': [knob_anchor[0], knob_anchor[1] - .315 * knob_scale, knob_anchor[2]],
                      'pointerPolicy': 'runtime pointer over a fixed metallic face',
                      'frontFaceRadiusWorld': .375 * knob_scale}},
    }
    for key_name in ('previous', 'play', 'shuffle'):
        record = key_records[key_name]
        for state in ('up', 'down'):
            assets['tape_key_front_' + record['kind'] + '_' + state] = {
                'group': record['group'], 'worldAnchor': record['worldAnchor'],
                'state': state, 'keyRecord': record,
                'extra': {'scalePolicy': 'uniform', 'sharedCanvasStates': ['up', 'down'],
                          'targetLogicalSize': record['targetLogicalSize'],
                          'faceCenterWorld': record['faceCenterUpWorld' if state == 'up' else 'faceCenterDownWorld']}}

    console_objects = [obj for name, objects in groups.items() if name.startswith('console_') for obj in objects]
    for obj in console_objects:
        obj.hide_render = False
        obj.visible_camera = True
        obj.visible_diffuse = obj.visible_glossy = obj.visible_shadow = obj.visible_transmission = True
    return {'assets': assets, 'groups': {name: objects for name, objects in groups.items() if name.startswith('console_')},
            'keyStates': key_records, 'removedNames': removed_names,
            'logicalReferenceSize': [1000, 200], 'worldUnitsPerLogicalPixel': .01,
            'panelFrontY': front_y, 'panelTopZ': top_z, 'panelTopProjectionQ': top_q}
