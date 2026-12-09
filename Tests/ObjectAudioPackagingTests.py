"""Run with python3 Tests/ObjectAudioPackagingTests.py."""
import hashlib
import json
from pathlib import Path
import runpy
import shlex
import subprocess
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch


PACKAGE = runpy.run_path(str(Path(__file__).resolve().parents[1] / "scripts/object-audio-package.py"))


@unittest.skipUnless(sys.platform == "darwin", "Requires Mach-O tools")
class DeploymentTargetTests(unittest.TestCase):
    def test_host_relinks_with_replacement_library_without_shipping_absolute_bitcode_paths(self):
        with tempfile.TemporaryDirectory(prefix="Moonwake host ") as directory:
            root = Path(directory).resolve()
            target = "Player"
            kit = root / "relink"
            link = root / "CMakeFiles/Moonwake.dir/link.txt"
            link.parent.mkdir(parents=True)
            source = root / "main.c"
            source.write_text("extern int value(void); int main(void) { return value(); }")

            def compile_archive(folder, value):
                subprocess.run(["xcrun", "clang", "-x", "c", "-c", "-", "-o", "value.o"],
                               input=f"int value(void) {{ return {value}; }}", text=True, cwd=folder, check=True)
                subprocess.run(["xcrun", "ar", "rcs", "libvalue.a", "value.o"], cwd=folder, check=True)

            compile_archive(root, 7)
            subprocess.run(["xcrun", "clang", "-flto", "-c", source, "-o", "main.o"], cwd=root, check=True)
            args = ["clang", "-flto", "-Wl,-object_path_lto,Moonwake.lto.o", "main.o", "libvalue.a", "-o", target]
            subprocess.run(["xcrun", *args], cwd=root, check=True)
            self.assertEqual(subprocess.run([root / target]).returncode, 7)
            link.write_text(shlex.join(args))
            staged = PACKAGE["stage_link"](root, target, "host", kit, {})
            self.assertFalse(any(bytes(root) in f.read_bytes() for f in kit.rglob("*") if f.is_file()))
            PACKAGE["check_build_paths"](kit.rglob("*"), [root])
            with self.assertRaisesRegex(ValueError, "main.o"):
                PACKAGE["check_build_paths"]([root / "main.o"], [root])
            compile_archive(kit / "inputs/host", 19)
            (kit / "output").mkdir()
            subprocess.run(["xcrun", "clang++", *staged], cwd=kit, check=True)
            self.assertEqual(subprocess.run([kit / "output/Moonwake"]).returncode, 19)

    def test_minimum_version_of_each_link_input(self):
        with tempfile.TemporaryDirectory(prefix="Moonwake SDK ") as directory:
            root = Path(directory)
            module = Path(__file__).resolve().parents[1] / "cmake/CheckMacOSDeployment.cmake"
            check = root / "check.cmake"
            check.write_text(f'include("{module}")\nmoonwake_check_macos_deployment("${{library}}")\n')

            def accepts(library):
                result = subprocess.run(["cmake", "-DCMAKE_OSX_ARCHITECTURES=arm64",
                                         "-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0", f"-Dlibrary={root / library}",
                                         "-P", check], capture_output=True, text=True)
                return result.returncode == 0

            for name, version in (("older", "13.0"), ("same", "14.0"), ("newer", "14.1")):
                subprocess.run(["xcrun", "clang", "-target", f"arm64-apple-macos{version}", "-x", "c",
                                "-c", "-", "-o", name + ".o"], input=f"int {name} = 1;", text=True,
                               cwd=root, check=True)
            subprocess.run(["xcrun", "ar", "rcs", "sdk.a", "older.o", "same.o"], cwd=root, check=True)
            self.assertTrue(accepts("sdk.a"))
            subprocess.run(["xcrun", "ar", "rcs", "sdk.a", "newer.o"], cwd=root, check=True)
            self.assertFalse(accepts("sdk.a"))
            for name, version, supported in (("same", "14.0", True), ("newer", "14.1", False)):
                subprocess.run(["xcrun", "clang", "-target", f"arm64-apple-macos{version}", "-dynamiclib",
                                name + ".o", "-o", "sdk.dylib"], cwd=root, check=True)
                self.assertEqual(accepts("sdk.dylib"), supported)


class SdkRelinkTests(unittest.TestCase):
    def test_only_linked_and_verified_sdk_archives_enter_the_kit(self):
        with tempfile.TemporaryDirectory(prefix="Moonwake relink ") as directory:
            root = Path(directory)
            link = root / "CMakeFiles/ooa_shared.dir/link.txt"
            link.parent.mkdir(parents=True)
            lib = root / "oar/lib"
            lib.mkdir(parents=True)
            archive = lib / "liboar.a"
            archive.write_bytes(b"verified archive")
            hashes = {"lib/liboar.a": hashlib.sha256(archive.read_bytes()).hexdigest(),
                      "lib/unused.a": hashlib.sha256(b"unused").hexdigest()}
            optional = PACKAGE["sdk_archives"]({"OOA_OAR_PREFIX": root / "oar"},
                                               {"oar": {"artifacts_sha256": hashes}})
            target = PACKAGE["DYLIB"]
            link.write_text(f'clang++ "{archive}" -o {target}')
            args = (root, target, "core", root / "kit", {}, optional)
            command = PACKAGE["stage_link"](*args)
            self.assertEqual((root / "kit" / command[0]).read_bytes(), archive.read_bytes())
            self.assertEqual(len(list((root / "kit").rglob("*.a"))), 1)
            archive.write_bytes(b"changed archive")
            with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
                PACKAGE["stage_link"](*args)
            link.write_text(f'clang++ "{root / "unlisted.a"}" -o {target}')
            with self.assertRaisesRegex(ValueError, "Unmapped link input"):
                PACKAGE["stage_link"](*args)


class JuceMaterialsTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="Moonwake package ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.app = self.root / "Moonwake.app"
        self.source = self.app / "Contents/Resources/licenses/juce"

        def material(path, data):
            file = self.source / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(data)
            return {"path": path, "sha256": hashlib.sha256(data).hexdigest()}

        self.receipt = {
            "schemaVersion": 1,
            "cacheKey": "fixture",
            "upstream": {"url": "https://github.com/juce-framework/JUCE.git", "commit": "a" * 40},
            "preparer": material("PreparePatchedJuce.cmake", b"recipe"),
            "patches": [material("patches/restart.patch", b"restart"), material("patches/graph.patch", b"graph"),
                        material("patches/output.patch", b"playback")],
            "license": material("LICENSE.md", b"license"),
        }
        self.write_receipt()

    def write_receipt(self):
        (self.source / "receipt.json").write_text(json.dumps(self.receipt))

    def test_order_and_material_bytes_after_relocation(self):
        kit = self.root / "kit"
        staged = PACKAGE["stage_juce"](self.app, kit)
        moved = kit.rename(self.root / "relocated kit")
        record = moved / staged["receipt"]
        self.assertEqual(staged["upstream"], self.receipt["upstream"])
        self.assertEqual(staged["patches"], self.receipt["patches"])
        self.assertEqual(record.read_bytes(), (self.source / "receipt.json").read_bytes())
        for item in (self.receipt["preparer"], *self.receipt["patches"], self.receipt["license"]):
            self.assertEqual(hashlib.sha256((record.parent / item["path"]).read_bytes()).hexdigest(), item["sha256"])

    def assert_rejected(self, exception, diagnostic):
        with self.assertRaisesRegex(exception, diagnostic):
            PACKAGE["prepare"](SimpleNamespace(app=self.app))
        self.assertEqual(set(self.root.iterdir()), {self.app})

    def test_missing_patch_leaves_no_partial_kit(self):
        (self.source / self.receipt["patches"][1]["path"]).unlink()
        self.assert_rejected(FileNotFoundError, "graph.patch")

    def test_duplicate_patch_leaves_no_partial_kit(self):
        self.receipt["patches"].append(self.receipt["patches"][0])
        self.write_receipt()
        self.assert_rejected(ValueError, "distinct JUCE patches")

    def test_changed_recipe_leaves_no_partial_kit(self):
        (self.source / self.receipt["preparer"]["path"]).write_bytes(b"different recipe")
        self.assert_rejected(ValueError, "SHA-256 mismatch: .*PreparePatchedJuce.cmake")

    def test_patch_cannot_read_outside_the_receipt_directory(self):
        self.receipt["patches"][0]["path"] = "../elsewhere.patch"
        self.write_receipt()
        self.assert_rejected(ValueError, "Invalid JUCE patch path")


class FFmpegMaterialsTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="Moonwake FFmpeg ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.prefix = self.root / "ffmpeg"
        inputs = self.prefix / "ooa-inputs"
        inputs.mkdir(parents=True)
        self.materials = {"eac3-observer.patch": b"observer patch", "ooa_eac3.h": b"observer interface",
                          "matroska-padding.patch": b"block padding patch"}
        hashes = {}
        for name, data in self.materials.items():
            (inputs / name).write_bytes(data)
            hashes[name] = hashlib.sha256(data).hexdigest()
        (self.prefix / "ooa-backend.json").write_text(json.dumps({"sha256": hashes}))

    def package_materials(self):
        # Isolate the FFmpeg inputs while exercising the real kit publication transaction.
        def collect(args, kit):
            receipt = json.loads((self.prefix / "ooa-backend.json").read_text())
            PACKAGE["stage_ffmpeg_materials"](self.prefix, receipt["sha256"], kit)

        prepare = PACKAGE["prepare"]
        with patch.dict(prepare.__globals__, {"collect_inputs": collect}):
            prepare(SimpleNamespace(app=self.root / "Moonwake.app"))

    def test_file_io_materials_match_the_receipt(self):
        self.package_materials()
        destination = self.root / "ObjectAudio-Relink/third_party/ffmpeg"
        self.assertEqual({p.name: p.read_bytes() for p in destination.iterdir()}, self.materials)

    def test_missing_demux_patch_aborts_publication(self):
        (self.prefix / "ooa-inputs/matroska-padding.patch").unlink()
        with self.assertRaisesRegex(FileNotFoundError, "matroska-padding.patch"):
            self.package_materials()
        self.assertEqual(set(self.root.iterdir()), {self.prefix})

    def test_changed_demux_patch_aborts_publication(self):
        (self.prefix / "ooa-inputs/matroska-padding.patch").write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch: .*matroska-padding.patch"):
            self.package_materials()
        self.assertEqual(set(self.root.iterdir()), {self.prefix})


if __name__ == "__main__":
    unittest.main()
