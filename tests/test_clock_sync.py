"""Regression checks for the ESPHome clock automation."""
import unittest
from pathlib import Path

import yaml


PACKAGES = Path(__file__).resolve().parents[1] / "config/nexxtender_packages"


def load_package(name):
    return yaml.load((PACKAGES / name).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)


class ClockSync(unittest.TestCase):
    def test_auto_sync_is_guarded_before_dispatch(self):
        config = load_package("generic_data.yaml")
        sync = next(s for s in config["script"] if s["id"] == "script_sync_time")
        self.assertEqual(sync["mode"], "single")
        offline, clock, idle, latch, send, wait = sync["then"]
        self.assertIn("!id(ble_client_connectivity).state", offline["if"]["condition"]["lambda"])
        self.assertEqual(offline["if"]["then"], [{"script.stop": "script_sync_time"}])
        self.assertIn("!id(esptime).utcnow().is_valid()", clock["while"]["condition"]["lambda"])
        self.assertIn("!id(ble_transaction).is_running()", idle["wait_until"]["condition"]["lambda"])
        self.assertIn("_time_sync_attempted) = true", latch["lambda"])
        self.assertEqual(send["script.execute"]["command"], "0x4001")
        self.assertEqual(wait["script.wait"], "ble_transaction")

        handlers = [s["on_notify"]["then"]["lambda"] for s in config["text_sensor"]
                    if isinstance(s.get("on_notify", {}).get("then"), dict)]
        reply = next(h for h in handlers if "case 0x5006:" in h)
        auto = reply.split("case 0x5006:", 1)[1].split("id(script_sync_time).execute()", 1)
        self.assertEqual(len(auto), 2)
        self.assertIn("!id(g_${generic_data_id_prefix}_time_sync_attempted)", auto[0])
        self.assertIn("!id(script_sync_time).is_running()", auto[0])

    def test_clock_get_after_payload_even_without_success(self):
        config = load_package("generic_data.yaml")
        scripts = {s["id"]: s["then"] for s in config["script"]}
        transaction = scripts["ble_transaction"][-1]["if"]["then"]
        wait = transaction[-2]["wait_until"]["condition"]["lambda"]
        self.assertIn("!id(script_write_time).is_running()", wait)
        self.assertIn("charger_clock_read().complete()", wait)
        self.assertIn("charger_clock_read().reset()", transaction[0]["lambda"])
        done = transaction[-1]["lambda"]
        self.assertEqual(done.count("id(script_read_time).execute()"), 1)
        self.assertIn("now.is_valid() && clock.agrees(now.timestamp)", done)
        get = scripts["script_read_time"][0]["script.execute"]
        self.assertEqual((get["command"], get["reply"]), ("0x4002", "0x4003"))
        data = next(t for t in config["text_sensor"] if t["id"] == "${device_name}_generic_data")
        self.assertIn("charger_clock_read().data(x)", data["on_value"]["then"][0]["lambda"])

    def test_disconnect_cancels_waiting_clock(self):
        actions = load_package("ble.yaml")["ble_client"][0]["on_disconnect"]["then"]
        self.assertIn({"script.stop": "script_sync_time"}, actions)
