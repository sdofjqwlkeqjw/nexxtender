"""Check the direct BLE commands used by the Home Assistant buttons."""
import unittest
from pathlib import Path

import yaml


class ChargeButtons(unittest.TestCase):
    def test_direct_writes(self):
        package = Path(__file__).resolve().parents[1] / "config/nexxtender_packages/generic_data.yaml"
        config = yaml.load(package.read_text(), Loader=yaml.BaseLoader)
        buttons = {button["name"]: button for button in config["button"]}
        for name, opcode in {
            "Start Charge Default": 1,
            "Start Charge Max": 2,
            "Start Charge Auto": 3,
            "Start Charge Eco": 4,
            "Stop Charging": 6,
        }.items():
            with self.subTest(name=name):
                action, = buttons["${prefix_button}" + name]["on_press"]
                write = action["ble_client.ble_write"]
                self.assertEqual(write["id"], "${device_name}_ble_client_id")
                self.assertEqual(write["service_uuid"], "${ble_uuid_receive_service}")
                self.assertEqual(write["characteristic_uuid"], "${ble_uuid_generic_command}")
                self.assertEqual(bytes(int(b, 0) for b in write["value"]), bytes([opcode, 0]))


if __name__ == "__main__":
    unittest.main()
