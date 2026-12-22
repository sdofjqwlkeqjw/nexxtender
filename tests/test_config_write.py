"""Check the GATT destinations used by the shared config transaction."""
import unittest
from pathlib import Path

import yaml


class ConfigWrite(unittest.TestCase):
    def test_only_payload_goes_to_data_characteristic(self):
        path = Path(__file__).resolve().parents[1] / "config/nexxtender_packages/generic_data.yaml"
        config = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        scripts = {s["id"]: s["then"] for s in config["script"]}
        writes = [a["ble_client.ble_write"] for a in scripts["apply_config_change"]
                  if "ble_client.ble_write" in a]
        command = "${ble_uuid_generic_command}"
        data = "${ble_uuid_generic_data}"
        self.assertEqual(config["substitutions"]["ble_uuid_generic_command"], "${ble_uuid_prefix}dd")
        self.assertEqual(config["substitutions"]["ble_uuid_generic_data"], "${ble_uuid_prefix}df")
        self.assertEqual([w["characteristic_uuid"] for w in writes], [command, command, data, command])
        self.assertIn("g.frame.begin()", writes[2]["value"])
        for write in writes:
            self.assertEqual(write["service_uuid"], "${ble_uuid_receive_service}")
