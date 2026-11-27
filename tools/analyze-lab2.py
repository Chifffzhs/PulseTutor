"""Measure the digital transitions captured by the Wokwi analyzer."""
import argparse
import json
from pathlib import Path
from statistics import fmean, median


def read_channels(path):
    names = {}
    traces = {}
    current_ns = 0
    for row in path.read_text().splitlines():
        if row.startswith("$var "):
            _, _, _, token, name, _ = row.split()
            names[token] = name
            traces[name] = []
        elif row.startswith("#"):
            current_ns = int(row[1:])
        elif row[:1] in ("0", "1") and row[1:] in names:
            trace = traces[names[row[1:]]]
            level = int(row[0])
            if not trace or trace[-1][1] != level:
                trace.append((current_ns, level))
    return traces


def intervals_ns(timestamps):
    return [b - a for a, b in zip(timestamps, timestamps[1:])]


def stats(values):
    return {"n": len(values), "min": min(values), "avg": fmean(values), "max": max(values)} if values else None


def pulse_widths_ns(trace):
    rising = None
    widths = []
    for stamp, level in trace:
        if level:
            rising = stamp
        elif rising is not None:
            widths.append(stamp - rising)
            rising = None
    return widths


def match_previous(rises, marks):
    elapsed = []
    cursor = 0
    for mark in marks:
        while cursor + 1 < len(rises) and rises[cursor + 1] <= mark:
            cursor += 1
        if cursor < len(rises) and rises[cursor] <= mark:
            elapsed.append(mark - rises[cursor])
    return elapsed


def measure(traces):
    adc = [(t, v) for t, v in traces["ADC_STROBE"] if t]
    adc_rises = [t for t, v in adc if v]
    scl_rises = [t for t, v in traces["SCL"] if t and v]
    scl_periods = [dt for dt in intervals_ns(scl_rises) if 0 < dt < 35_000]
    raw_taps = [t for t, v in traces["TAP"] if t and v]
    tap_accepts = [t for t, _ in traces["TAP_ACCEPT"] if t]
    result = {
        "timebase": "ns",
        "adc_strobe_width_ns": stats(pulse_widths_ns(adc)),
        "adc_release_interval_ns": stats(intervals_ns(adc_rises[1:])),
        "i2c_period_ns": stats(scl_periods),
        "i2c_frequency_median_hz": 1e9 / median(scl_periods),
        "tap_rises_ns": raw_taps,
        "tap_accepts_ns": tap_accepts,
        "tap_latency_from_last_rise_ns": match_previous(raw_taps, tap_accepts),
    }
    if "FAULT" in traces:
        result["fault_transitions_ns"] = traces["FAULT"]
    return result


def crop(path, output, end_ns):
    with path.open() as vcd, output.open("w") as result:
        for line in vcd:
            if line.startswith("#") and int(line[1:]) > end_ns:
                break
            result.write(line)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("vcd", type=Path)
    parser.add_argument("--boot-vcd", type=Path)
    options = parser.parse_args()
    traces = read_channels(options.vcd)
    print(json.dumps(measure(traces), indent=2))
    if options.boot_vcd:
        crop(options.vcd, options.boot_vcd, 45_000_000)


if __name__ == "__main__":
    main()
