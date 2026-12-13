"""Pack one complete face plus independent switch and key travel regions."""

from hashlib import sha256
import json
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter


def pack_panel(source: Path, destination: Path):
    design = json.loads((source / "panel.json").read_text())
    scale, width = design["scale"], design["width"]
    overlap = design["overlap"]
    height = design["height"] + overlap
    # Trim on the stationary parts of each switch housing so adjacent keys
    # can be combined without applying a second key's travel or shadow.
    boundaries = [154, 234, 311, 390, 454, 512, 578]
    keys = ["previous", "play", "next", "shuffle", "repeat", "queue"]
    design["cuts"] = {
        key: [left, 121, right - left, 72] for key, left, right in zip(keys, boundaries, boundaries[1:])
    }
    design["leverCut"] = [917, 49, 76, 102]
    # Offsets map logical positions on the assembled face into the atlas.
    design["keys"] = [[0, overlap]]
    design["lever"] = [[0, overlap]]
    sheet = Image.new("RGBA", (width * scale, (height + 144) * scale))

    # Only the moving surfaces change. Cycles also changes the bounced light
    # on the chassis when all six actuators are depressed in the same pass.
    keys_mask = Image.new("L", (width * scale, height * scale))
    lever_mask = Image.new("L", keys_mask.size)

    def silhouette(mask, anchor, dx, dy, radius):
        x, y = design[anchor]
        bounds = (x - dx, y + overlap - dy, x + dx, y + overlap + dy)
        ImageDraw.Draw(mask).rounded_rectangle(
            tuple(round(v * scale) for v in bounds), radius=radius * scale, fill=255
        )

    for key in keys[:3]:
        silhouette(keys_mask, key, 35, 24, 2)
    for key in keys[3:]:
        silhouette(keys_mask, key, 19, 19, 19)
    silhouette(lever_mask, "reference", 19, 45, 17)
    keys_mask = keys_mask.filter(ImageFilter.GaussianBlur(0.6 * scale))
    lever_mask = lever_mask.filter(ImageFilter.GaussianBlur(2 * scale))

    def patch(frame, mask, rect, x, y):
        left, top, w, h = rect
        region = (left, top + overlap, left + w, top + h + overlap)
        box = tuple(value * scale for value in region)
        pixels = frame.crop(box)
        pixels.putalpha(mask.crop(box))
        sheet.paste(pixels, (x * scale, y * scale))
        return [x - left, y - top]

    for i in range(4):
        with Image.open(source / f"panel-{i + 1}.png") as image:
            if image.size != (width * scale, height * scale):
                raise ValueError(f"Camera crop and panel layout differ for {image.filename}")
            if i == 0:
                sheet.paste(image, (0, 0))
                continue
            strip = (boundaries[0], 121, boundaries[-1] - boundaries[0], 72)
            design["keys"].append(
                patch(image, keys_mask, strip, 424 if i == 2 else 0, height + (72 if i == 3 else 0))
            )
            if i < 3:
                design["lever"].append(
                    patch(image, lever_mask, design["leverCut"], 848 + 76 * (i - 1), height)
                )

    path = destination / "tape_panel.png"
    sheet.save(path)
    return {
        "file": path.name,
        "kind": "control-atlas",
        "pixelSize": list(sheet.size),
        "sha256": sha256(path.read_bytes()).hexdigest(),
        "layout": design,
    }
