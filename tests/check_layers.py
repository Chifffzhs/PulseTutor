from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1] / "firmware"
includes = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE)
firmware_headers = {
    header.name: layer
    for layer in ("App", "Devices", "Platform", "Core", "Drivers")
    for header in (ROOT / layer).rglob("*.h")
}
allowed = {"App": {"App", "Devices"}, "Devices": {"Devices"}}

for layer, dependencies in allowed.items():
    for source in (ROOT / layer).rglob("*.[ch]"):
        for header in includes.findall(source.read_text()):
            target = firmware_headers.get(Path(header).name)
            if target and target not in dependencies:
                raise SystemExit(f"{source.relative_to(ROOT)} may not include {header}")
print("Application and device includes respect the layer boundaries.")
