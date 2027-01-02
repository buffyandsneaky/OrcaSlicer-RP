"""Run with python -B tools/painting/test_package_windows.py."""
import json
import tempfile
import unittest
from pathlib import Path

from package_windows import cached_presets


class PresetCacheTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.cache = self.root / "Local.opc"
        self.cache.write_bytes(b"cache")
        (self.root / "blacklist.json").write_text("{}")
        self.manifest = self.root / "Local.json"
        self.data = dict(machine_model_list=[], process_list=[], filament_list=[],
                         machine_list=[{"sub_path": "machine/H2C.json"}])
        self.manifest.write_text(json.dumps(self.data))

    def test_preserve_runtime_and_unlisted_files(self):
        self.assertEqual(cached_presets(self.root), {Path("Local.json"), Path("Local/machine/H2C.json")})
        self.assertTrue(self.manifest.exists())

    def test_incomplete_cache_rejected(self):
        self.cache.write_bytes(b"")
        with self.assertRaises(ValueError):
            cached_presets(self.root)

    def test_unexpected_vendor_rejected(self):
        (self.root / "Extra.opc").write_bytes(b"old")
        with self.assertRaises(ValueError):
            cached_presets(self.root)

    def test_manifest_cannot_exclude_files_outside_vendor(self):
        self.data["machine_list"][0]["sub_path"] = "../blacklist.json"
        self.manifest.write_text(json.dumps(self.data))
        with self.assertRaises(ValueError):
            cached_presets(self.root)


if __name__ == "__main__":
    unittest.main()
