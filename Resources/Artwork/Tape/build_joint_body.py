"""Split the folded chassis on its flat face, after the shared corner and bevel."""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image


def build(root):
    path = root / 'atlas-contract.json'
    contract = json.loads(path.read_text())
    deck = contract['assets']['tape_deck_lower']
    split = contract.pop('panelStartRow')
    width, height = deck['frameSize']
    left, top, span, visible_height = deck['visibleBounds']
    bottom = top + visible_height
    overlap = round(0.075 * deck['exportPPU'])
    if not top < split - overlap < split < bottom:
        raise ValueError('The panel must begin within the rendered chassis')

    # The full-width texture preserves reflections across the entire front.
    # Its top rows sit behind the deck to cover subpixel rounding and filtering.
    source_rect = (left, split - overlap, left + span, bottom)
    with Image.open(root / deck['frames'][0]) as first:
        face = first.crop(source_rect)

    def save(name, image, policy):
        dest = root / (name + '.png')
        image.save(dest)
        return {'file': dest.name, 'kind': 'material-patch', 'scalePolicy': policy,
                'pixelSize': list(image.size), 'visibleBounds': [0, 0, *image.size],
                'pivotPixels': [image.width / 2, image.height / 2],
                'sha256': hashlib.sha256(dest.read_bytes()).hexdigest()}

    body = save('tape_console_body', face, 'fill')
    body['sourceCropPixels'] = [left, split - overlap, *face.size]
    body['joint'] = {'overlapPixels': overlap, 'overlapRatio': overlap / span}
    # The standalone tapeConsole surface still uses a compact nine-slice material.
    edge = round(.04 * deck['exportPPU'])
    patch_width = round(.8 * deck['exportPPU'])
    centre = (span - patch_width) // 2
    patch = Image.new('RGBA', (2 * edge + patch_width, bottom - split))
    patch.paste(face.crop((0, overlap, edge, face.height)), (0, 0))
    patch.paste(face.crop((centre, overlap, centre + patch_width, face.height)), (edge, 0))
    patch.paste(face.crop((span - edge, overlap, span, face.height)), (edge + patch_width, 0))
    panel = save('tape_console_panel', patch, 'nine-slice')
    panel['sourceInsetsPixels'] = {'left': edge, 'top': 0, 'right': edge, 'bottom': 16}
    panel['recommendedDestinationInsetsLogicalPixels'] = {'left': 4, 'top': 0, 'right': 4, 'bottom': 8}

    # Keep the original image origin and pivot for every moving layer.
    for relative in deck['frames']:
        frame = root / relative
        with Image.open(frame) as image:
            upper = image.crop((0, 0, width, split))
        upper.save(frame)
    for bounds in deck['frameVisibleBounds'] + [deck['visibleBounds']]:
        bounds[3] = split - bounds[1]
    deck['frameSize'][1] = split
    deck['pixelSize'][1] = split * deck['rows']
    deck['worldProjectionBounds'][1] += (height - split) / deck['exportPPU']
    path.write_text(json.dumps(contract, indent=2) + '\n')
    (root / 'body-assets.json').write_text(json.dumps({
        'tape_console_body': body, 'tape_console_panel': panel,
    }, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--input-dir', type=Path, required=True)
    build(parser.parse_args().input_dir)
