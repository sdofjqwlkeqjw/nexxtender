"""Run from the repository root with Python, PyYAML, pytest and g++/clang++ or ziglang."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from importlib.util import find_spec

import yaml

root = Path(__file__).resolve().parents[1]
os.chdir(root)
pkg = root / "config/nexxtender_packages"
if not (pkg / "nexxtender.h").exists():
    sys.exit("Run from the root of the Nexxtender checkout.")
compiler = ([sys.executable, "-m", "ziglang", "c++"] if find_spec("ziglang")
            else [shutil.which("g++") or "clang++"])


def load(name):
    return yaml.load((pkg / (name + ".yaml")).read_text(encoding="utf-8"),
                     Loader=yaml.BaseLoader)


def adapt(body):
    body = re.sub(r"\$\{charging_(\w+)_id_prefix\}", r"\1", body)
    body = body.replace("${generic_data_id_prefix}", "generic")
    return body.replace("publish_if_changed(id(", "publish_if_changed(&id(")


# Extract production callbacks and bind their ESPHome entities to host doubles.
source = ""
handlers = {}
for group in ["basic", "grid", "car", "advanced"]:
    packet = load("charging_" + group + "_data")["text_sensor"][-1]
    if group == "basic":
        handler = next(s for s in load("charging_basic_data")["script"] if s["id"] == "handle_basic_packet")
        handlers[group] = adapt(handler["then"][0]["lambda"])
    else:
        trigger = "on_value" if group == "advanced" else "on_notify"
        handlers[group] = adapt(packet[trigger]["then"]["lambda"])
expire = next(s for s in load("ble")["script"] if s["id"] == "expire_telemetry")
handlers["expire"] = adapt(expire["then"][0]["lambda"])
for name in sorted(set(re.findall(r"\bid\((\w+)\)", "\n".join(handlers.values())))):
    if name == "esptime":
        continue
    kind = "Entity<float>"
    if name.startswith("g_"):
        kind = "int"
    elif name in ["basic_status", "basic_discriminator", "advanced_car_power_mode"]:
        kind = "Entity<std::string>"
    source += f"{kind} {name}{{}};\n"
for key, body in handlers.items():
    arg = "bool force" if key == "expire" else "const std::string &x"
    source += f"auto {key} = [&]({arg}) {{\n{body}\n}};\n"

# Replay the grid preflight against the same Basic parser as live telemetry.
steps = next(s["then"] for s in load("generic_data")["script"] if s["id"] == "apply_config_change")
for name, step in zip(("needs_refresh", "blocked"), steps):
    source += "auto " + name + " = [&]() { " + adapt(step["if"]["condition"]["lambda"]) + " };\n"

# Exercise the exact ESPHome dispatch code without a BLE stack.
watchdog = load("ble")["interval"][0]["then"][0]["lambda"]
dispatch = watchdog[watchdog.index("const auto action = m.repair"):watchdog.index("if (m.due")]
dispatch = dispatch.replace("${device_name}_charging_advanced_data", "power_reader")
source += "auto dispatch = [&](bool charging) { auto &m=charger_monitor(); auto &r=ble_recovery(); "
source += "auto now=millis(); auto *client=&mock_client; " + dispatch + "};\n"

subprocess.run([sys.executable, "-B", "-m", "pytest", "-q", "-p", "no:cacheprovider", "tests"], check=True)
with tempfile.TemporaryDirectory() as temp:
    path = Path(temp)
    replay = path / "replay.cpp"
    template = (root / "tests/replay.cpp.in").read_text(encoding="utf-8")
    replay.write_text(template.replace("// INSERT_CALLBACKS", source), encoding="utf-8")
    for test in [root / "tests/frames.cpp", replay]:
        binary = path / (test.stem + (".exe" if os.name == "nt" else ""))
        subprocess.run(compiler + ["-std=c++17", "-I", str(pkg), str(test), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
        print("PASS:", test.name, flush=True)
