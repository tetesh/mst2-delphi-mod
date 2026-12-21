"""Contract checks for fixed capability indicators in the generated menu."""

import importlib.util
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch


CATALOG = Path(__file__).resolve().parents[2] / "src/mod-menu/catalog"
SPEC = importlib.util.spec_from_file_location("generate_menu_catalog", CATALOG / "generate.py")
GENERATOR = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(GENERATOR)


class IndicatorCatalogTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.catalog = Path(directory.name) / "catalog"
        shutil.copytree(CATALOG, self.catalog)

    def test_requires_explanation(self):
        media = self.catalog / "30-media.yaml"
        data = GENERATOR.read(media)
        data["media"]["items"][0].pop()
        media.write_text(json.dumps(data), encoding="utf-8")
        with patch.object(GENERATOR, "HERE", self.catalog):
            with self.assertRaisesRegex(ValueError, "indicator needs a description"):
                GENERATOR.generate()

    def test_duplicate_indicator_destination_across_pages_is_rejected(self):
        android = self.catalog / "10-android-auto.yaml"
        data = GENERATOR.read(android)
        aa10 = data["aa10-maneuvers"]["items"]
        aa12 = data["aa12-maneuvers"]["items"]
        aa12[-1][2] = aa10[-1][2]
        android.write_text(json.dumps(data), encoding="utf-8")
        with patch.object(GENERATOR, "HERE", self.catalog):
            with self.assertRaisesRegex(ValueError, "duplicate destination"):
                GENERATOR.generate()
