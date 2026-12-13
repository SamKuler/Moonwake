"""Build a compact, pose-complete atlas for the first tape-machine paint."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image, PngImagePlugin


LAYERS = (
    'tape_deck_lower', 'tape_front_kit',
    'tape_plate_left_atlas', 'tape_plate_right_atlas',
    'tape_hub_left_atlas', 'tape_hub_right_atlas',
    'tape_pack_top_left', 'tape_pack_top_right',
    'tape_pack_side_left', 'tape_pack_side_right',
    'tape_rear_material_left', 'tape_rear_material_right', 'tape_panel',
)


def build(source, output):
    contract = json.loads((source / 'asset-contract.json').read_text())
    contract['assets'] = {key: copy.deepcopy(contract['assets'][key]) for key in LAYERS}
    output.mkdir(parents=True, exist_ok=True)
    for key, entry in contract['assets'].items():
        # Keep the fine key legends at one pixel per panel unit on the first paint.
        divisor = entry['layout']['scale'] if key == 'tape_panel' else 8
        if key == 'tape_panel':
            entry['layout']['scale'] = 1
        with Image.open(source / entry['file']) as image:
            colour_info = dict(image.info)
            original = image.convert('RGBA')
        width, height = entry.get('frameSize', entry['pixelSize'])
        count, columns = entry.get('frameCount', 1), entry.get('columns', 1)
        rows = (count + columns - 1) // columns
        small_width = (width + divisor - 1) // divisor
        small_height = (height + divisor - 1) // divisor
        sheet = Image.new('RGBA', (small_width * columns, small_height * rows))
        for index in range(count):
            x, y = index % columns * width, index // columns * height
            # Padding each frame preserves a uniform scale even for odd sizes.
            # Filtering the whole atlas would blend neighbouring animation poses.
            frame = Image.new('RGBA', (small_width * divisor, small_height * divisor))
            frame.paste(original.crop((x, y, x + width, y + height)), (0, 0))
            reduced = frame.resize((small_width, small_height), Image.Resampling.LANCZOS)
            sheet.paste(reduced, (index % columns * small_width, index // columns * small_height))
        entry['file'] = f'{key}_startup.png'
        entry['pixelSize'] = list(sheet.size)
        if 'frameSize' in entry:
            entry['frameSize'] = [small_width, small_height]
        for field in ('pivotPixels', 'visibleBounds'):
            if field in entry:
                entry[field] = [value / divisor for value in entry[field]]
        if 'frameVisibleBounds' in entry:
            entry['frameVisibleBounds'] = [[value / divisor for value in bounds]
                                           for bounds in entry['frameVisibleBounds']]
        if 'exportPPU' in entry:
            entry['exportPPU'] /= divisor
        metadata = PngImagePlugin.PngInfo()
        if 'srgb' in colour_info:
            metadata.add(b'sRGB', bytes([colour_info['srgb']]))
        if 'gamma' in colour_info:
            metadata.add(b'gAMA', struct.pack('>I', round(colour_info['gamma'] * 100000)))
        options = {'pnginfo': metadata, 'compress_level': 6}
        if 'icc_profile' in colour_info:
            options['icc_profile'] = colour_info['icc_profile']
        target = output / entry['file']
        sheet.save(target, **options)
        entry['sha256'] = hashlib.sha256(target.read_bytes()).hexdigest()
    (output / 'startup-contract.json').write_text(json.dumps(contract, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--source-dir', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    args = parser.parse_args()
    build(args.source_dir, args.output_dir)
