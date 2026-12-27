"""Regression checks for ESPHome polling, filters and reconnect handling."""
from pathlib import Path
import unittest

import yaml


def package(name):
    root = Path(__file__).resolve().parents[1] / "config/nexxtender_packages"
    return yaml.load((root / (name + ".yaml")).read_text(encoding="utf-8"), Loader=yaml.BaseLoader)


class Telemetry(unittest.TestCase):
    def test_device_info_is_read_on_discovery(self):
        info = package("device_information")
        self.assertEqual(info["substitutions"]["device_information_update_interval"], "never")
        for sensor in info["text_sensor"]:
            self.assertEqual(sensor["notify"], "false")
            self.assertEqual(sensor["update_interval"], "${device_information_update_interval}")

    def test_live_sensors_are_fed_by_valid_notifications(self):
        for feed, last, size in [("car", "current", 16), ("grid", "consumed", 14)]:
            config = package("charging_" + feed + "_data")
            packet = config["text_sensor"][0]
            callback = packet["on_notify"]["then"]["lambda"]
            self.assertEqual(packet["update_interval"], "never")
            sensors = {sensor["id"].split("}_")[-1]: sensor for sensor in config["sensor"]}
            for name in ["l1", "l2", "l3", last]:
                with self.subTest(feed=feed, name=name):
                    sensor = sensors[name]
                    self.assertEqual(sensor["update_interval"], "never")
                    self.assertNotIn("lambda", sensor)
                    self.assertIn({"delta": "0.05"}, sensor["filters"])
                    if name != "consumed":
                        self.assertIn({"lambda": "return x / 10;"}, sensor["filters"])
                    write = "id(" + sensor["id"] + ").publish_state("
                    self.assertLess(callback.index(f"x.size() < {size}"), callback.index(write))

    def test_reads_wait_for_idle_ble(self):
        ble = package("ble")
        tick = ble["interval"][0]["then"][0]["lambda"]
        guard = tick.index("!enabled || !online || pending || r.aborting")
        for read in ["_charging_advanced_data).update()", "_charging_basic_data).update()", "charger_ble_rssi).update()"]:
            self.assertLess(guard, tick.index(read))
            self.assertLess(tick.index("!client->connected()"), tick.index(read))
        advanced = package("charging_advanced_data")["text_sensor"][-1]
        self.assertEqual(advanced["update_interval"], "never")
        self.assertIn("_grid_power).publish_state(grid_watts)",
                      advanced["on_value"]["then"]["lambda"])

    def test_energy_sources_use_every_advanced_sample(self):
        config = package("charging_advanced_data")
        callback = config["text_sensor"][-1]["on_value"]["then"]["lambda"]
        sensors = {sensor["id"]: sensor for sensor in config["sensor"] if "id" in sensor}
        for name in ["${charging_advanced_id_prefix}_grid_power", "grid_power_consumed", "grid_power_produced"]:
            with self.subTest(name=name):
                self.assertEqual(sensors[name]["update_interval"], "never")
                self.assertNotIn("lambda", sensors[name])
                self.assertNotIn("filters", sensors[name])
                self.assertLess(callback.index("x.size() < 14"),
                                callback.index("id(" + name + ").publish_state("))
                integrator = next(sensor for sensor in config["sensor"]
                                  if sensor["platform"] == "integration" and sensor["sensor"] == name)
                self.assertIn({"delta": "0.0005"}, integrator["filters"])

    def test_display_filters_preserve_native_resolution(self):
        for feed, fields in [("basic", {"seconds": "0.5", "energy": "0.0005"}),
                             ("car", {"p1": "0.0005", "p2": "0.0005", "p3": "0.0005"})]:
            sensors = {sensor["id"].split("}_")[-1]: sensor
                       for sensor in package("charging_" + feed + "_data")["sensor"]}
            for name, delta in fields.items():
                with self.subTest(feed=feed, name=name):
                    self.assertIn({"delta": delta}, sensors[name]["filters"])

    def test_grid_type_checks_basic_age_before_commit(self):
        config = package("generic_data")
        transaction = next(s for s in config["script"] if s["id"] == "apply_config_change")
        check = next(a["if"]["condition"]["lambda"] for a in transaction["then"]
                     if "if" in a and "config_change().expected" in a["if"]["condition"].get("lambda", "")
                     and "unplugged" in a["if"]["condition"].get("lambda", ""))
        self.assertIn("basic.fresh(millis(), 45000U)", check)

    def test_grid_refresh_is_bounded_and_before_config_read(self):
        config = package("generic_data")
        steps = next(s["then"] for s in config["script"] if s["id"] == "apply_config_change")
        refresh = steps[0]["if"]["then"]
        self.assertIn("_charging_basic_data).update()", refresh[0]["lambda"])
        self.assertEqual(refresh[1]["wait_until"]["timeout"], "5s")
        self.assertIn("basic.fresh", refresh[1]["wait_until"]["condition"]["lambda"])
        self.assertEqual(steps[1]["if"]["then"], [
            {"lambda": "config_change().finish();"}, {"script.stop": "apply_config_change"}])
        self.assertIn("g.begin_read()", steps[2]["lambda"])

    def test_basic_parser_receives_binary_gatt_data(self):
        ble = package("ble")
        observer = ble["esphome"]["on_boot"]["then"][0]["lambda"]
        self.assertIn("param->read.value_len", observer)
        self.assertIn("param->notify.value_len", observer)
        self.assertEqual(observer.count("id(handle_basic_packet).execute("), 2)
        basic = package("charging_basic_data")
        self.assertNotIn("on_value", basic["text_sensor"][-1])
        parser = next(s for s in basic["script"] if s["id"] == "handle_basic_packet")["then"][0]["lambda"]
        self.assertIn("x.size() < 14", parser)
        self.assertLess(parser.index("Rejected Basic packet"), parser.index("basic.received"))
