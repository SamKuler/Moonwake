"""Rebuild the local presentation fixtures with FFmpeg (generated with 9.0.2).

ordinary.m4a contains a synthetic mono 729 Hz sine. scene.m4a retains that AAC
track and adds the authored five-channel programme from ObjectAudioProgramme.h.
The playback tests read these small assets directly.
"""
import base64
from pathlib import Path
import re
import subprocess
import tempfile


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", *args], check=True)


if __name__ == "__main__":
    output = Path(__file__).resolve().parent
    header = (output.parent / "ObjectAudioProgramme.h").read_text()
    literal = header.split("frameBase64 =", 1)[1].split(";", 1)[0]
    frame = base64.b64decode("".join(re.findall(r'"([^"]+)"', literal)))
    ordinary = output / "ordinary.m4a"
    flags = ["-map_metadata", "-1", "-fflags", "+bitexact", "-movflags", "+faststart"]
    ffmpeg("-f", "lavfi", "-i", "sine=frequency=729:sample_rate=48000:duration=0.192",
           "-c:a", "aac", "-b:a", "48k", "-flags:a", "+bitexact", *flags, ordinary)
    with tempfile.TemporaryDirectory() as scratch:
        programme = Path(scratch) / "programme.ec3"
        programme.write_bytes(frame * 6)
        ffmpeg("-i", ordinary, "-f", "eac3", "-i", programme, "-map", "0:a:0", "-map", "1:a:0",
               "-c", "copy", "-f", "mp4", *flags, output / "scene.m4a")
