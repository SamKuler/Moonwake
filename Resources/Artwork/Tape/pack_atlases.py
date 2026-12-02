"""Pack Blender PNG frames without changing their encoded RGBA pixels."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image, PngImagePlugin

parser = argparse.ArgumentParser()
parser.add_argument('--input-dir', required=True)
args = parser.parse_args()
root = Path(args.input_dir)
contract = json.loads((root / 'atlas-contract.json').read_text())
for asset_id, entry in contract['assets'].items():
    width, height = entry['frameSize']
    sheet = Image.new('RGBA', tuple(entry['pixelSize']))
    colour_info = {}
    for index, relative in enumerate(entry['frames']):
        with Image.open(root / relative) as image:
            if image.size != (width, height):
                raise ValueError(f'{relative}: frame dimensions changed')
            if index == 0:
                colour_info = dict(image.info)
            sheet.paste(image.convert('RGBA'),
                        (index % entry['columns'] * width, index // entry['columns'] * height))
    metadata = PngImagePlugin.PngInfo()
    if 'srgb' in colour_info:
        metadata.add(b'sRGB', bytes([colour_info['srgb']]))
    if 'gamma' in colour_info:
        metadata.add(b'gAMA', struct.pack('>I', round(colour_info['gamma'] * 100000)))
    output = root / entry['file']
    options = {'pnginfo': metadata, 'compress_level': 6}
    if 'icc_profile' in colour_info:
        options['icc_profile'] = colour_info['icc_profile']
    sheet.save(output, **options)
    entry.pop('frames')
    entry['sha256'] = hashlib.sha256(output.read_bytes()).hexdigest()
    print('ATLAS_PACKED', asset_id, sheet.size, output.stat().st_size, flush=True)
    sheet.close()
(root / 'atlas-contract-packed.json').write_text(json.dumps(contract, indent=2) + '\n')
