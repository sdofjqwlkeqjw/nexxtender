"""Validate and compare the same ESPHome profile in two trusted checkouts."""
import argparse
from collections import Counter
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import yaml


def entities(config):
    result = Counter()
    for domain in ("sensor", "binary_sensor", "text_sensor", "switch", "button",
                   "select", "number", "light"):
        for item in config.get(domain, []):
            if item.get("name") and item.get("internal") != "true":
                result[(domain, item["name"], item.get("unit_of_measurement", ""))] += 1
    if not result:
        raise ValueError("ESPHome returned no named entities")
    return result


def sizes(log):
    clean = re.sub(r"\x1b\[[\d;]*m", "", log)
    sizes = {}
    for kind in ("RAM", "Flash"):
        matches = re.findall(rf"{kind}:[^\n]*?used\s+(\d+)\s+bytes", clean, re.I)
        if not matches:
            raise ValueError(f"No {kind} summary in ESPHome output")
        sizes[kind] = int(matches[-1])
    return sizes


def check(checkout, profile, generate_only):
    # Do not overwrite real credentials or ship a flashable artifact from CI.
    with tempfile.TemporaryDirectory() as folder:
        directory = Path(folder) / "config"
        shutil.copytree(checkout / "config", directory,
                        ignore=shutil.ignore_patterns("secrets.yaml", ".esphome"))
        (directory / "secrets.yaml").write_text(yaml.safe_dump({
            "wifi_ssid": "CI-offline", "wifi_password": "CI-dummy-only",
            "esphome_api_key": "2EhugO+jJDJ+BiVEiRxzXnkDWTmxpdfvgdMXRv26/pA=",
            "nexxtender_mac": "02:00:00:00:00:01", "nexxtender_passkey": "123456",
        }), encoding="utf-8")
        target = directory / f"{profile}.github_build.yaml"
        command = [sys.executable, "-m", "esphome"]
        checked = subprocess.run(command + ["config", str(target)], stdout=subprocess.PIPE,
                                 encoding="utf-8", errors="replace")
        if checked.returncode:
            print(checked.stdout)
            checked.check_returncode()
        config = checked.stdout
        names = entities(yaml.load(config, Loader=yaml.BaseLoader))
        args = ["compile"] + (["--only-generate"] if generate_only else [])
        run = subprocess.run(command + args + [str(target)], stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
        print(run.stdout if run.returncode else "\n".join(run.stdout.splitlines()[-14:]))
        run.check_returncode()
        return names, {} if generate_only else sizes(run.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=["nexxtender", "nexxtender.mqtt",
                                          "nexxtender.s3", "nexxtender.s3.mqtt"])
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--generate-only", action="store_true")
    args = parser.parse_args()
    base, old = check(args.base, args.profile, args.generate_only)
    current, new = check(Path(__file__).resolve().parents[1], args.profile, args.generate_only)
    report = [f"### {args.profile}", f"Named entities: {base.total()} -> {current.total()}"]
    for key in old:
        report.append(f"- {key}: {old[key]} -> {new[key]} bytes ({new[key]-old[key]:+d})")
    for title, items in [("Added", current - base), ("Removed or changed", base - current)]:
        if items:
            report.append(f"- {title}: {list(items.elements())}")
    result = "\n".join(report) + "\n"
    print(result)
    if os.getenv("GITHUB_STEP_SUMMARY"):
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as output:
            output.write(result)
    if base - current:
        sys.exit("Review removed/renamed entities and unit changes before merging.")


if __name__ == "__main__":
    main()
