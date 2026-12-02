"""Compare PulseTutor's UART measurements with analyzer transitions."""
import argparse
import json
from pathlib import Path
import re
import statistics

from importlib import import_module

read_channels = import_module("analyze-lab2").read_channels


def summary(values):
    if not values:
        return {"n": 0}
    ordered = sorted(values)
    return {"n": len(values), "min": ordered[0], "avg": statistics.fmean(values),
            "p99": ordered[(99 * len(ordered) + 99) // 100 - 1], "max": ordered[-1]}


def spans(trace):
    raised_at = None
    for stamp, value in trace:
        if value:
            raised_at = stamp
        elif raised_at is not None:
            yield raised_at, stamp
            raised_at = None


def trace_stats(trace, period_us):
    pulses = list(spans(trace))
    return {
        "width_us": summary([(end - start) / 1000 for start, end in pulses]),
        "jitter_us": summary([(second - first) / 1000 - period_us
                              for (first, _), (second, _) in zip(pulses, pulses[1:])]),
    }


def button_latency(trace):
    rises = [stamp for stamp, value in trace["TAP"] if value]
    accepts = [stamp for stamp, _ in trace["TAP_ACCEPT"] if stamp]
    index = 0
    values = []
    for stamp in accepts:
        while index + 1 < len(rises) and rises[index + 1] <= stamp:
            index += 1
        if rises and rises[index] <= stamp:
            values.append((stamp - rises[index]) / 1000)
    return values, len(rises), len(accepts)


def history_integrity(lines):
    data = {}
    mismatches = []
    exports = []
    history = None
    for line in lines:
        found = re.fullmatch(r"(HIST )?(\d+),(\d+),(-?\d*),(ON|EARLY|LATE|MISS|MOTION),(\d+),([01])", line)
        if line == "HISTORY BEGIN":
            history = []
        elif line == "HISTORY END" and history is not None:
            exports.append(history)
            history = None
        elif found:
            key = (int(found[2]), int(found[3]))
            values = found.groups()[3:]
            if found[1] is None:
                data[key] = values
            elif history is not None:
                history.append(key)
                if key in data and data[key] != values:
                    mismatches.append(key)
    return {
        "score_rows": len(data), "complete_exports": len(exports),
        "complete_rows": sum(map(len, exports)), "unfinished_export": history is not None,
        "ordered_unique_in_each_export": all(sorted(set(rows)) == rows for rows in exports),
        "mismatched_rows": mismatches,
    }


def measure(run):
    lines = (run / "nominal.uart").read_text().splitlines()
    trace = read_channels(run / "capture.vcd")
    taps, raw_rises, accepts = button_latency(trace)
    timing = {"adc": trace_stats(trace["ADC"], 20_000), "imu": trace_stats(trace["IMU"], 10_000)}
    cue_us = [(end - start) / 1000 for start, end in spans(trace["CUE"])]
    store_us = [(end - start) / 1000 for start, end in spans(trace["FLASH"])]
    matches = re.findall(r"CUE id=\d+ beat=\d+ due_ms=(\d+) at_ms=(\d+) edge=(\d+)", "\n".join(lines))
    due_errors = [int(actual) - int(due) for due, actual, _ in matches]
    mcu_tap = [int(accepted) - int(edge) for edge, accepted in
               re.findall(r"TAP edge=(\d+) accepted=(\d+)", "\n".join(lines))]
    status_us = [int(line.rsplit("reply_us=", 1)[-1]) for line in lines if line.startswith("STATUS ")]
    high_load = [int(m[1]) for line in lines if (m := re.search(r" busy_pm=(\d+)", line))]
    return {
        "adc_imu_trace": timing, "tap_latency_us": summary(taps), "tap_mcu_ms": summary(mcu_tap),
        "raw_taps": raw_rises, "pin_accepts": accepts, "cue_pulse_us": summary(cue_us),
        "cue_error_ms": summary(due_errors), "cue_missing_edge": sum(edge == "0" for _, _, edge in matches),
        "flash_pulse_us": summary(store_us), "status_reply_us": summary(status_us),
        "busy_permille": summary(high_load), "history": history_integrity(lines),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    print(json.dumps(measure(parser.parse_args().run), indent=2))
