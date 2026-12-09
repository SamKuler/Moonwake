#!/usr/bin/env python3
"""Prepare the local object-audio DMG's provenance, notices and FFmpeg relink inputs."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

DYLIB = "libooa.0.2.0.dylib"
SONAME = "libooa.0.dylib"
EXE = Path("Moonwake_artefacts/Release/Moonwake.app/Contents/MacOS/Moonwake")
HERE = Path(__file__).resolve().parent


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def load(path):
    return json.loads(path.read_text())


def save(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n")


def checked(path, expected):
    require(digest(path) == expected, f"SHA-256 mismatch: {path}")
    return path


def copy(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)


def check_build_paths(files, roots):
    """Check the actual files shipped to the user, including compiler and linker records."""
    directories = {directory for root in roots for directory in (root.absolute(), root.resolve())}
    prefixes = [bytes(path) + b"/" for path in directories if path != path.parent]
    for path in files:
        if path.is_file():
            contents = path.read_bytes()
            require(not any(prefix in contents for prefix in prefixes),
                    f"Local build path embedded in {path.name}")


def cache(build):
    pattern = re.compile(r"^(\w+):\w+=(.*)$", re.MULTILINE)
    return dict(pattern.findall((build / "CMakeCache.txt").read_text()))


def sdk_archives(core, sdk):
    """Index optional SDK archives by their installed path and recorded digest."""
    archives = {}
    if "adm" in sdk:
        prefix = Path(core["OOA_ADM_PREFIX"])
        for group in ("adm", "expat"):
            path = prefix / "lib" / f"lib{group}.a"
            archives[path.resolve()] = ("inputs/adm/" + path.name, sdk[group]["linked_archive_sha256"])
    for group in ("iamf", "oar"):
        if group not in sdk:
            continue
        prefix = Path(core[f"OOA_{group.upper()}_PREFIX"])
        for name, sha in sdk[group]["artifacts_sha256"].items():
            path = Path(name)
            if path.parent == Path("lib") and path.suffix == ".a":
                archives[(prefix / path).resolve()] = (f"inputs/{group}/{path.name}", sha)
    return archives


def stage_link(build, target, label, kit, external, optional=None):
    """Retain the inputs used by the Release linker. Rebind the platform SDK at relink time."""
    cmake_target = "ooa_shared" if label == "core" else "Moonwake"
    link_file = build / "CMakeFiles" / (cmake_target + ".dir") / "link.txt"
    if link_file.exists():
        command = link_file.read_text()
    else:
        command = subprocess.check_output(["ninja", "-C", build, "-t", "commands", "-s", target], text=True)
    groups = [shlex.split(part) for part in command.strip().split(" && ")]
    links = [args for args in groups if "-o" in args and args[args.index("-o") + 1] == str(target)]
    require(len(links) == 1, f"Unable to locate a single linker invocation for {target}")
    args = links[0][1:]
    output = args.index("-o") + 1
    lto_flag = "-Wl,-object_path_lto,"
    host_lto = label == "host" and "-flto" in args
    if host_lto:
        require(any(arg.startswith(lto_flag) for arg in args),
                "Rebuild Moonwake Release to generate the native host object for relinking")
    result = []
    seen = set()
    for index, arg in enumerate(args):
        path = Path(arg)
        if index == output:
            result.append("output/" + (SONAME if label == "core" else "Moonwake"))
        elif arg == "@rpath/" + SONAME:
            result.append(arg)
        elif host_lto and arg.startswith(lto_flag):
            name = arg.removeprefix(lto_flag)
            require(re.fullmatch(r"Moonwake(?:-[\w]+)?\.lto\.o", name), f"Invalid host object: {name}")
            relative = Path("inputs/host") / name
            copy(build / name, kit / relative)
            # Keep the preceding -Xarch selector for a universal build.
            result.append("-Wl," + str(relative))
        elif host_lto and path.suffix == ".o" and not arg.startswith("-"):
            # All Moonwake translation units are merged into the native LTO object.
            continue
        elif arg.startswith("-"):
            require("/" not in arg or arg == "-Wl,-rpath,@executable_path/../Frameworks",
                    f"Unsupported path in link flag: {arg}")
            result.append(arg)
        elif (src := (build / path).resolve()) in external:
            relative = external[src]
            seen.add(src)
            if not relative.startswith("output/"):
                copy(src, kit / relative)
            result.append(relative)
        elif optional and src in optional:
            # An SDK can install more archives than the linker uses (e.g. Abseil).
            relative, sha = optional[src]
            copy(src, kit / relative)
            checked(kit / relative, sha)
            result.append(relative)
        elif arg.endswith(".tbd") and ".sdk/usr/lib/" in arg:
            result.append("@SDK@/usr/lib/" + arg.split(".sdk/usr/lib/", 1)[1])
        elif arg.endswith(".sdk") and index and args[index - 1] == "-isysroot":
            result.append("@SDK@")
        elif path.suffix in {".a", ".o"} and not path.is_absolute() and ".." not in path.parts:
            relative = Path("inputs", label, path)
            copy(build / path, kit / relative)
            result.append(str(relative))
        else:
            require("/" not in arg, f"Unmapped link input: {arg}")
            result.append(arg)
    require(seen == set(external), f"Build does not use the expected {label} archives")
    return result


def stage_ffmpeg_materials(prefix, hashes, kit):
    for name in ("eac3-observer.patch", "matroska-padding.patch", "ooa_eac3.h"):
        staged = kit / "third_party/ffmpeg" / name
        copy(prefix / "ooa-inputs" / name, staged)
        checked(staged, hashes[name])


def stage_juce(app, kit):
    source = app / "Contents/Resources/licenses/juce"
    destination = Path("third_party/juce")
    receipt_path = destination / "receipt.json"

    def copy_material(relative):
        path = source / relative
        require(path.resolve().is_relative_to(source.resolve()), f"JUCE material outside its directory: {relative}")
        copy(path, kit / destination / relative)

    require(source.resolve().is_relative_to(app.resolve()), "JUCE provenance outside app bundle")
    copy_material("receipt.json")
    receipt = load(kit / receipt_path)
    require(receipt["schemaVersion"] == 1, "Unsupported JUCE provenance version")
    upstream = receipt["upstream"]
    require(upstream["url"] == "https://github.com/juce-framework/JUCE.git"
            and re.fullmatch(r"[0-9a-f]{40}", upstream["commit"]), "Invalid JUCE upstream identity")
    require(isinstance(receipt["cacheKey"], str) and receipt["cacheKey"], "Missing JUCE cache key")

    preparer, patches, license_file = receipt["preparer"], receipt["patches"], receipt["license"]
    require(preparer["path"] == "PreparePatchedJuce.cmake" and license_file["path"] == "LICENSE.md",
            "Unexpected JUCE preparer or license path")
    require(patches and len({p["path"] for p in patches}) == len(patches), "Expected distinct JUCE patches")
    for patch in patches:
        path = Path(patch["path"])
        require(path.parent == Path("patches") and path.suffix == ".patch" and str(path) == patch["path"],
                f"Invalid JUCE patch path: {patch['path']}")
    for material in (preparer, *patches, license_file):
        relative = material["path"]
        copy_material(relative)
        checked(kit / destination / relative, material["sha256"])

    return {"receipt": str(receipt_path), "upstream": upstream, "patches": patches}


def prepare(a):
    destination = a.app.parent / "ObjectAudio-Relink"
    if destination.exists():
        raise FileExistsError(f"Relink kit already exists: {destination}")
    with tempfile.TemporaryDirectory(prefix=".moonwake-relink-", dir=a.app.parent) as staging:
        kit = Path(staging) / destination.name
        kit.mkdir()
        collect_inputs(a, kit)
        kit.rename(destination)


def collect_inputs(a, kit):
    juce = stage_juce(a.app, kit)
    host, core = cache(a.host_build), cache(a.core_build)
    src = Path(core["CMAKE_HOME_DIRECTORY"])
    ff = Path(host["MOONWAKE_FFMPEG_PREFIX"]).resolve()
    core_ff = Path(core["OOA_FFMPEG_PREFIX"]).resolve()
    ear = Path(core["OOA_LIBEAR_PREFIX"])
    kiss = Path(core["OOA_KISSFFT_PREFIX"])
    ffinfo = load(ff / "ooa-backend.json")
    require(ffinfo["file_io"] and ffinfo["FFMPEG_LICENSE"] == "LGPL version 2.1 or later"
            and ffinfo["release"] == "ffmpeg-9.0.2", "Unexpected FFmpeg profile")
    earinfo = load(ear / "ooa-libear.json")
    kissinfo = load(kiss / "ooa-kissfft.json")
    resources = a.app / "Contents/Resources/licenses/object-audio"
    sdk = load(resources / "manifest.json")
    ooa = a.app / "Contents/Frameworks" / SONAME
    checked(ooa, sdk["OpenObjectAudio"]["sha256"])
    checked(ooa, digest(a.core_build / DYLIB))
    dependencies = subprocess.check_output(["otool", "-L", ooa], text=True).splitlines()[1:]
    names = [line.split(" (compatibility")[0].strip() for line in dependencies]
    require(names[0] == "@rpath/" + SONAME and all(n.startswith(("/usr/lib/", "/System/Library/"))
            for n in names[1:]), "Unexpected OpenObjectAudio dynamic dependency")
    built = a.app / "Contents/MacOS/Moonwake"
    require("@rpath/" + SONAME in subprocess.check_output(["otool", "-L", built], text=True),
            "Moonwake executable lacks OOA load command")
    ffinputs = {}
    for lib in ("libavformat.a", "libavcodec.a", "libavutil.a"):
        archive = checked(ff / "lib" / lib, ffinfo["sha256"][lib])
        ffinputs[archive.resolve()] = "ffmpeg/lib/" + lib
    stage_ffmpeg_materials(ff, ffinfo["sha256"], kit)
    copy(checked(a.ffmpeg_archive, ffinfo["archive_sha256"]), kit / "ffmpeg-9.0.2.tar.xz")
    copy(src / "tools/build_ffmpeg_backend.py", kit / "tools/build_ffmpeg_backend.py")
    core_inputs = {}
    for lib in ("libavcodec.a", "libavutil.a"):
        archive = checked(core_ff / "lib" / lib, ffinfo["sha256"][lib])
        core_inputs[archive.resolve()] = "ffmpeg/lib/" + lib
    for prefix, info, group, archive in [(ear, earinfo, "libear", "lib/libear.a"),
                                          (kiss, kissinfo, "qmf-kissfft", "lib/libkissfft-double.a")]:
        path = checked(prefix / archive, info["sha256"][archive])
        core_inputs[path.resolve()] = "inputs/" + group + "/" + path.name
        require(sdk[group]["linked_archive_sha256"] == digest(path), f"SDK {group} differs from relink input")
    copy(checked(a.eigen_archive, earinfo["dependencies"]["eigen"]["archive_sha256"]), kit / "eigen-source.tar.gz")
    for name in ("polar-extent-coverage.patch", "omit-hoa.patch"):
        sha = sdk["libear"]["patches_sha256"][name]
        copy(checked(src / "third_party/libear" / name, sha), kit / "third_party/libear" / name)
    core_inputs[(src / "cmake/ooa.exports").resolve()] = "inputs/core/ooa.exports"
    commands = {"core": stage_link(a.core_build, DYLIB, "core", kit, core_inputs, sdk_archives(core, sdk))}
    host_inputs = dict(ffinputs)
    imported = Path(host["OpenObjectAudio_DIR"]).resolve().parents[1] / DYLIB
    checked(imported, digest(ooa))
    host_inputs[imported.resolve()] = "output/" + SONAME
    commands["host"] = stage_link(a.host_build, str(EXE), "host", kit, host_inputs)
    save(kit / "commands.json", commands)
    copy(HERE / "relink-object-audio.py", kit / "relink.py")
    copy(HERE.parent / "docs/object-audio-packaging.md", kit / "README.md")
    ff_public = {k: ffinfo[k] for k in ("release", "source", "archive_sha256", "FFMPEG_LICENSE", "sha256")}
    ff_public["configure"] = [flag for flag in ffinfo["configure"][1:] if not flag.startswith("--prefix=")]
    save(kit / "manifest.json", {"distribution": "local evaluation", "sdk": sdk,
                                "host": {"JUCE": juce}, "Moonwake_sha256": digest(built), "FFmpeg": ff_public,
                                "dynamic_dependencies": names[1:]})
    check_build_paths([built, ooa, *kit.rglob("*")],
                      [Path.home(), HERE.parent, a.host_build, a.core_build, src, ff, core_ff, ear, kiss])
    save(kit / "sha256.json", {str(p.relative_to(kit)): digest(p) for p in sorted(kit.rglob("*")) if p.is_file()})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("host-build", "core-build", "app", "ffmpeg-archive", "eigen-archive"):
        parser.add_argument("--" + flag, required=True, type=Path)
    try:
        prepare(parser.parse_args())
    except (ValueError, OSError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
