# SPDX-License-Identifier: Apache-2.0
"""Generate small container fixtures from Moonwake's authored JOC frames.

Container writers originate from OpenObjectAudio commit
45d541a92a7d5fc1159af975b4e0769b9ee8438f, tests/cli_tests.py.
See LICENSE-Apache-2.0.txt for their license.
"""
import base64
import json
from pathlib import Path
import re
import struct

def box(kind, content):
    return struct.pack(">I4s", 8 + len(content), kind.encode()) + content

def full(kind, content):
    return box(kind, bytes(4) + content)

def words(*items):
    return struct.pack(">" + "I" * len(items), *items)

def programme_groups(payload):
    """Split authored independent E-AC-3 frames at each substream-zero syncframe."""
    groups = []
    offset = 0
    while offset < len(payload):
        sync, header = struct.unpack_from(">HH", payload, offset)
        end = offset + 2 * ((header & 0x7ff) + 1)
        assert sync == 0x0b77 and end <= len(payload)
        if (header >> 11) & 7 == 0:
            groups.append([])
        groups[-1].append(payload[offset:end])
        offset = end
    return groups

def ec3_specific_box(samples):
    """Describe authored 48 kHz independent E-AC-3 streams without dependents."""
    groups = [group for sample in samples for group in programme_groups(sample)]
    peak_kbps = 0
    for group in groups:
        blocks = (1, 2, 3, 6)[(group[0][4] >> 4) & 3]
        peak_kbps = max(peak_kbps, sum(map(len, group)) * 8 * 48 // (blocks * 256))
    first_group = groups[0]
    substreams = bytearray()
    for frame in first_group:
        fscod = frame[4] >> 6
        bsid = frame[5] >> 3
        acmod_and_lfe = frame[4] & 0x0f
        substreams.extend((fscod << 6 | bsid << 1, acmod_and_lfe, 0))
    return box("dec3", struct.pack(">H", peak_kbps << 3 | (len(first_group) - 1)) + substreams)

def mp4_tracks(tracks, faststart=False, *, itun_smpb=None, aac_description=None):
    """Interleave one-sample chunks from tracks with independent edits and time bases."""
    ftyp = box("ftyp", b"isom" + words(0) + b"isomiso6")
    extent = max(track[2] for track in tracks)
    offsets = [[] for _ in tracks]
    payload = bytearray()
    for sample_index in range(max(len(track[0]) for track in tracks)):
        for track_index, (samples, _, _, _) in enumerate(tracks):
            if sample_index < len(samples):
                offsets[track_index].append(len(payload))
                payload.extend(samples[sample_index])

    matrix = words(65536, 0, 0, 0, 65536, 0, 0, 0, 1 << 30)
    mvhd = full("mvhd", words(0, 0, 48000, extent, 65536) + b"\x01\x00" + bytes(10)
                + matrix + bytes(24) + words(len(tracks) + 1))
    hdlr = full("hdlr", words(0) + b"soun" + bytes(12) + b"audio\0")
    entry = bytes(6) + b"\x00\x01" + bytes(8) + struct.pack(">HHII", 2, 16, 0, 48000 << 16)
    descriptions = [aac_description if i == 0 and aac_description else
                    full("stsd", words(1) + box("ec-3", entry + ec3_specific_box(samples)))
                    for i, (samples, _, _, _) in enumerate(tracks)]
    metadata = b""
    if itun_smpb is not None:
        custom = box("----", full("mean", b"com.apple.iTunes") + full("name", b"iTunSMPB")
                     + full("data", words(0) + itun_smpb))
        handler = full("hdlr", words(0) + b"mdirappl" + bytes(9))
        metadata = box("udta", full("meta", handler + box("ilst", custom)))

    def movie(first_chunk):
        track_boxes = []
        for index, (samples, skip, extent, clock) in enumerate(tracks):
            step = (1024 if index == 0 and aac_description else 1536) * clock // 48000
            tkhd = box("tkhd", words(7, 0, 0, index + 1, 0, extent) + bytes(12)
                       + b"\x01\x00\x00\x00" + matrix + bytes(8))
            edits = b"" if skip is None else box("edts", full("elst", words(1, extent, skip * clock // 48000, 65536)))
            mdhd = full("mdhd", words(0, 0, clock, len(samples) * step, 0))
            stts = full("stts", words(1, len(samples), step))
            stsc = full("stsc", words(1, 1, 1, 1))
            stsz = full("stsz", words(0, len(samples), *(len(sample) for sample in samples)))
            stco = full("stco", words(len(samples), *(first_chunk + offset for offset in offsets[index])))
            stbl = box("stbl", descriptions[index] + stts + stsc + stsz + stco)
            dref = full("dref", words(1) + box("url ", words(1)))
            minf = box("minf", full("smhd", words(0)) + box("dinf", dref) + stbl)
            track_boxes.append(box("trak", tkhd + edits + box("mdia", mdhd + hdlr + minf)))
        return box("moov", mvhd + b"".join(track_boxes) + metadata)

    if faststart:
        return ftyp + movie(len(ftyp) + len(movie(0)) + 8) + box("mdat", payload)
    return ftyp + box("mdat", payload) + movie(len(ftyp) + 8)

def ebml_vint(value, width=None):
    if width is None:
        width = next(n for n in range(1, 9) if value < (1 << (7 * n)) - 1)
    return ((1 << (7 * width)) | value).to_bytes(width, "big")

def ebml(tag, data):
    return bytes.fromhex(tag) + ebml_vint(len(data)) + data

def matroska(blocks, *, codec_delay_ns=None):
    return matroska_tracks([mkv_audio(codec_delay_ns=codec_delay_ns)], ((1, *block) for block in blocks))

def mkv_audio(codec=b"A_EAC3", *, title=None, language=None, default=True, codec_delay_ns=None):
    audio = ebml("e1", ebml("b5", struct.pack(">d", 48000)) + ebml("9f", b"\x01") + ebml("6264", b"\x10"))
    track = ebml("83", b"\x02") + ebml("86", codec) + ebml("88", bytes([default])) + audio
    if title is not None:
        track += ebml("536e", title.encode())
    if language is not None:
        track += ebml("22b59c", language.encode())
    if codec_delay_ns is not None:
        track += ebml("56aa", codec_delay_ns.to_bytes(4, "big"))
    return track

def mkv_block(track, ms, payload, lacing=None):
    if lacing is None:
        return bytes([0x80 | track]) + struct.pack(">hB", ms, 0) + payload

    flags = {"xiph": 0x02, "fixed": 0x04, "ebml": 0x06}[lacing]
    sizes = list(map(len, payload))
    header = bytes([len(payload) - 1])
    if lacing == "fixed":
        assert len(set(sizes)) == 1
    elif lacing == "xiph":
        for size in sizes[:-1]:
            header += b"\xff" * (size // 255) + bytes([size % 255])
    else:
        header += ebml_vint(sizes[0])
        for previous, current in zip(sizes[:-2], sizes[1:-1]):
            delta = current - previous
            width = next(n for n in range(1, 9) if abs(delta) < (1 << (7 * n - 1)))
            bias = (1 << (7 * width - 1)) - 1
            header += ebml_vint(delta + bias, width)
    return bytes([0x80 | track]) + struct.pack(">hB", ms, flags) + header + b"".join(payload)

def matroska_tracks(tracks, blocks):
    header = ebml("1a45dfa3", ebml("4282", b"matroska") + ebml("4287", bytes([4])) + ebml("4285", bytes([2])))
    info = ebml("1549a966", ebml("2ad7b1", bytes.fromhex("0f4240")) + ebml("4d80", b"OOA") + ebml("5741", b"OOA"))
    track_table = b"".join(ebml("ae", ebml("d7", bytes([index])) + ebml("73c5", bytes([index])) + track)
                           for index, track in enumerate(tracks, start=1))
    cluster = ebml("e7", bytes([125]))
    for track, ms, block, padding_ns, *lacing in blocks:
        mode, duration_ms = lacing or (None, None)
        data = mkv_block(track, ms, block, mode)
        if padding_ns or duration_ms is not None:
            group = ebml("a1", data)
            if duration_ms is not None:
                group += ebml("9b", duration_ms.to_bytes(2, "big"))
            if padding_ns is not None:
                group += ebml("75a2", padding_ns.to_bytes(8, "big", signed=True))
            cluster += ebml("a0", group)
        else:
            cluster += ebml("a3", data)
    return header + ebml("18538067", info + ebml("1654ae6b", track_table) + ebml("1f43b675", cluster))


def main():
    root = Path(__file__).resolve().parent
    frame_header = (root.parent / "ObjectAudioProgramme.h").read_text()
    frames = []
    for name in ("frameBase64", "nextFrameBase64"):
        literal = re.search(r"inline constexpr auto " + name + r"\s*=\s*(.*?);", frame_header, re.S).group(1)
        frames.append(base64.b64decode("".join(re.findall(r'"([^"]*)"', literal))))
    raw = b"".join(frames)
    (root / "two.ec3").write_bytes(raw)
    (root / "four.ec3").write_bytes(raw * 2)
    cases = []

    def write(name, data, ranges, *, raw="two.ec3", error=False):
        (root / name).write_bytes(data)
        cases.append({"file": name, "raw": raw, "ranges": ranges, "error": error})

    for mode in ("xiph", "fixed", "ebml"):
        for trim in (10000000, 40000000, -10000000, -40000000):
            samples = trim * 48000 // 1000000000
            ranges = [[0, 3072-samples]] if samples > 0 else [[-samples, 3072]]
            write(f"{mode}-{trim}.mka", matroska([(0, frames, trim, mode, 64)]), ranges)
        # Equal padding values on adjacent Blocks still apply once to each Block.
        write(f"{mode}-adjacent.mka", matroska([(0, frames, 10000000, mode, 64),
                (64, frames, 10000000, mode, 64)]), [[0,2592],[3072,5664]], raw="four.ec3")
        for trim in (64000000, -64000000):
            write(f"{mode}-whole-{trim}.mka", matroska([(0, frames, trim, mode, 64),
                    (64, frames, 0, mode, 64)]), [[3072,6144]], raw="four.ec3")
        for trim in (64021000, -64021000):
            write(f"{mode}-excess-{trim}.mka", matroska([(0, frames, trim, mode, 64)]), [], error=True)

    for label, delay, padding, ranges in (
        ("delay-overlap",5000000,-10000000,[[480,3072]]),
        ("delay-larger",20000000,-10000000,[[960,3072]]),
        ("delay-tail",5000000,10000000,[[240,2592]]),
        ("delay-tail-overlap",50000000,40000000,[]),
    ):
        # Append an untrimmed Block so an empty first Block still has playable content.
        write(label+".mka", matroska([(0,frames,padding,"fixed",64),(64,frames,0,"fixed",64)],
              codec_delay_ns=delay), ranges+[[3072,6144]], raw="four.ec3")
    write("delay-across-block.mka",matroska([(0,frames,-10000000,"fixed",64),
              (64,frames,-10000000,"fixed",64)],codec_delay_ns=96000000),[[4608,6144]],raw="four.ec3")
    for clock in (48000,90000):
        for extent in (2880,2400):
            write(f"edit-{clock}-{extent}.m4a",mp4_tracks([(frames,192,extent,clock)]),[[192,192+extent]])
    (root / "cases.json").write_text(json.dumps(cases,indent=2)+"\n")


if __name__ == "__main__":
    main()
