"""Stage PulseTutor's timed exercise stand for a selected firmware image."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess

source = Path(__file__).resolve().parent
root = source.parents[1]
parser = argparse.ArgumentParser(__doc__)
parser.add_argument("--clang", required=True, type=Path)
parser.add_argument("--build", type=Path, default=root / "firmware/build")
parser.add_argument("--port", type=int, default=48740)
parser.add_argument("--tempo", type=int, choices=range(60, 151), default=105)
parser.add_argument("--switch-tempo", type=int, choices=(0, *range(60, 151)), default=0)
parser.add_argument("--name", default="round-stimulus")
parser.add_argument("--fault-ms", type=int, default=0)
parser.add_argument("--fault-duration", type=int, default=0)
options = parser.parse_args()

stand = options.build / options.name
stand.mkdir(parents=True, exist_ok=True)
subprocess.run([
    str(options.clang), "-O2", "-Wall", "-Wextra", "-Werror",
    "-isystem", str(root / "tests/stimulus"),
    "-nostartfiles", "-Wl,--import-memory", "-Wl,--export-table",
    "-Wl,--no-entry", "-Wl,--export=chip_init",
    str(source / "pt-round.chip.c"), "-o", str(stand / "pt-round.chip.wasm"),
], check=True)
shutil.copyfile(source / "pt-round.chip.json", stand / "pt-round.chip.json")
for name in ("firmware.elf", "firmware.hex"):
    shutil.copyfile(options.build / name, stand / name)

diagram = json.loads((root / "diagram.json").read_text())
removed = {"imu", "tempo", "tap"}
diagram["parts"] = [part for part in diagram["parts"] if part["id"] not in removed]
logic = next(part for part in diagram["parts"] if part["id"] == "logic")
logic["attrs"]["bufferSize"] = "5000000"
diagram["parts"].append({
    "type":"chip-pt-round", "id":"bench", "top":0, "left":345,
    "attrs": {
        "faultMs": str(options.fault_ms),
        "faultDuration": str(options.fault_duration),
        "tempoBpm": str(options.tempo),
        "switchTempo": str(options.switch_tempo),
    },
})
table = {"imu:SCL":"bench:SCL", "imu:SDA":"bench:SDA", "imu:GND":"bench:GND",
         "tempo:SIG":"bench:TEMPO", "tap:2.l":"bench:TAP", "tap:2.r":"bench:TAP"}
connections = []
for a,b,colour,route in diagram["connections"]:
    a,b=table.get(a,a),table.get(b,b)
    if a.split(":")[0] not in removed and b.split(":")[0] not in removed:
        connections.append([a,b,colour,route])
connections.append(["nucleo:PA5","bench:CUE","green",[]])
diagram["connections"] = connections
(stand / "diagram.json").write_text(json.dumps(diagram,indent=2)+"\n")
(stand / "wokwi.toml").write_text(f"""[wokwi]
version = 1
firmware = 'firmware.hex'
elf = 'firmware.elf'
vcdFile = 'round.vcd'
rfc2217ServerPort = {options.port}

[[chip]]
name = 'pt-round'
binary = 'pt-round.chip.wasm'
""")
