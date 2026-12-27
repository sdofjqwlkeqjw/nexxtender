"""Regression checks for the PR comparison and workflow wiring."""
from pathlib import Path
import unittest

import yaml
from ci_firmware import entities, sizes


class FirmwareComparison(unittest.TestCase):
    def test_build_summary(self):
        log = ("\x1b[32mRAM:\x1b[0m [====] 69.7% (used 86772 bytes from 124580 bytes)\n"
               "Flash: [======] 79.8% (used 1463579 bytes from 1835008 bytes)\n")
        self.assertEqual(sizes(log), {"RAM": 86772, "Flash": 1463579})
        with self.assertRaises(ValueError):
            sizes(log.splitlines()[0])

    def test_public_entities(self):
        old = entities({"sensor": [{"name": "Power", "unit_of_measurement": "W"},
                                   {"name": "Private", "internal": "true"}]})
        new = entities({"sensor": [{"name": "Power", "unit_of_measurement": "kW"}]})
        self.assertEqual((old - new).total(), 1)
        self.assertIn(("sensor", "Power", "W"), old - new)
        self.assertEqual(old.total(), 1)

    def test_pr_matrix_covers_profiles(self):
        root = Path(__file__).resolve().parents[1]
        flow = yaml.load((root / ".github/workflows/preflight.yml").read_text(encoding="utf-8"),
                         Loader=yaml.BaseLoader)
        self.assertIn("synchronize", flow["on"]["pull_request"]["types"])
        self.assertEqual(flow["permissions"], {"contents": "read"})
        matrix = flow["jobs"]["firmware"]["strategy"]["matrix"]["profile"]
        self.assertEqual(set(matrix), {f.name.split(".github_build")[0]
                                       for f in (root / "config").glob("*.github_build.yaml")})
