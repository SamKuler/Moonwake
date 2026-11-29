"""Run with python3 Tests/ObjectAudioPackagingTests.py."""
import hashlib
import json
from pathlib import Path
import runpy
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch


PACKAGE = runpy.run_path(str(Path(__file__).resolve().parents[1] / "scripts/object-audio-package.py"))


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
            "patches": [material("patches/restart.patch", b"restart"), material("patches/graph.patch", b"graph")],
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
