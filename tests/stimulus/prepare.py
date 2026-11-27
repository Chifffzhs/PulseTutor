"""Build the sensor stimulus and stage a Wokwi configuration beside the measured firmware."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

root = Path(__file__).resolve().parents[2]
build = root / "firmware/build"
source = Path(__file__).resolve().parent


def fixture_diagram():
    original = json.loads((root / "diagram.json").read_text())
    removed = {"imu", "tempo", "tap"}
    replace = {
        "imu:SCL": "stimulus:SCL", "imu:SDA": "stimulus:SDA",
        "imu:GND": "stimulus:GND", "tempo:SIG": "stimulus:TEMPO",
        "tap:2.l": "stimulus:TAP", "tap:2.r": "stimulus:TAP",
    }
    original["parts"] = [part for part in original["parts"] if part["id"] not in removed]
    logic = next(part for part in original["parts"] if part["id"] == "logic")
    logic["attrs"]["channelNames"] = "LD4,SCL,SDA,TX,TAP,ADC_STROBE,TAP_ACCEPT,FAULT"
    original["parts"].append({
        "type": "chip-pt-stimulus", "id": "stimulus", "top": 0, "left": 350, "attrs": {},
    })
    connections = []
    for a, b, colour, route in original["connections"]:
        a, b = replace.get(a, a), replace.get(b, b)
        if a.split(":")[0] not in removed and b.split(":")[0] not in removed:
            connections.append([a, b, colour, route])
    connections.append(["stimulus:FAULT", "logic:D7", "red", []])
    original["connections"] = connections
    return original


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("--clang", required=True, type=Path, help="WASI SDK clang executable")
    args = parser.parse_args()
    stand = build / "sensor-stimulus"
    stand.mkdir(parents=True, exist_ok=True)
    subprocess.run([
        str(args.clang), "-O2", "-Wall", "-Wextra", "-Werror", "-isystem", str(source),
        "-nostartfiles", "-Wl,--import-memory", "-Wl,--export-table",
        "-Wl,--no-entry", "-Wl,--export=chip_init", str(source / "pt-stimulus.chip.c"),
        "-o", str(stand / "pt-stimulus.chip.wasm"),
    ], check=True)
    shutil.copyfile(source / "pt-stimulus.chip.json", stand / "pt-stimulus.chip.json")
    for name in ("firmware.elf", "firmware.hex"):
        shutil.copyfile(build / name, stand / name)
    (stand / "diagram.json").write_text(json.dumps(fixture_diagram(), indent=2) + "\n")
    (stand / "wokwi.toml").write_text("""[wokwi]
version = 1
firmware = 'firmware.hex'
elf = 'firmware.elf'
vcdFile = 'fixture.vcd'
rfc2217ServerPort = 48738

[[chip]]
name = 'pt-stimulus'
binary = 'pt-stimulus.chip.wasm'
""")


if __name__ == "__main__":
    main()
