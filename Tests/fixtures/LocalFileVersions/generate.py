"""Mux a new scene.m4a using the original mono AAC and authored JOC frames."""
import base64
from pathlib import Path
import re
import runpy
import struct


def aac_track(source):
    # ordinary.m4a contains a single chunk of 48 kHz AAC-LC, with one priming frame.
    start = source.index(b"stsd") - 4
    description = source[start:start + struct.unpack_from(">I", source, start)[0]]
    table = source.index(b"stsz")
    count = struct.unpack_from(">I", source, table + 12)[0]
    sizes = struct.unpack_from(f">{count}I", source, table + 16)
    chunk = struct.unpack_from(">I", source, source.index(b"stco") + 12)[0]
    samples = []
    for size in sizes:
        samples.append(source[chunk:chunk + size])
        chunk += size
    return samples, description


if __name__ == "__main__":
    output = Path(__file__).resolve().parent
    mp4_tracks = runpy.run_path(str(output.parent / "ContainerTiming/generate.py"))["mp4_tracks"]
    header = (output.parent / "ObjectAudioProgramme.h").read_text()
    literal = header.split("frameBase64 =", 1)[1].split(";", 1)[0]
    frame = base64.b64decode("".join(re.findall(r'"([^"]+)"', literal)))
    samples, description = aac_track((output / "ordinary.m4a").read_bytes())
    movie = mp4_tracks([(samples, 1024, 9216, 48000), ([frame] * 6, 0, 9216, 48000)],
                       faststart=True, aac_description=description)
    (output / "scene.m4a").write_bytes(movie)
