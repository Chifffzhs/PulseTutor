"""Drive one PulseTutor scenario and validate a continuous interval on the MCU clock."""

import argparse
from importlib import import_module
import json
from pathlib import Path
import re
from time import monotonic, sleep

import serial


HEART = re.compile(r"HEART t_ms=(\d+) records=(\d+) imu=(\d+) tap_miss=(\d+) cue_miss=(\d+) "
                   r"adc_miss=(\d+) imu_miss=(\d+) busy_pm=(\d+) ore=(\d+) rx_drop=(\d+) out_drop=(\d+)")
RESULT = re.compile(r"SUMMARY id=(\d+) .* saved=(\d+)")
history_integrity = import_module("analyze-lab3").history_integrity

def connect(port, timeout):
    deadline = monotonic() + timeout
    while monotonic() < deadline:
        try:
            return serial.serial_for_url(f"rfc2217://127.0.0.1:{port}", baudrate=115200, timeout=0.2)
        except serial.SerialException:
            sleep(0.25)
    raise RuntimeError("RFC2217 did not open")


class Scenario:
    def __init__(self, serial_port, output, name, duration):
        self.uart = serial_port
        self.out = output
        self.name = name
        self.duration = duration
        self.hearts = []
        self.completed = []
        self.tap_count = 0
        self.starts_sent = 0
        self.start_rejected = 0
        self.boot = 0
        self.status_count = 0
        self.hist_rows = 0
        self.continuity = True
        self.readiness = True
        self.last = 0
        self.start_time = None
        self.next_attempt = 0
        self.next_status = 0
        self.next_history = 0
        self.active = False
        self.attempt_end = -1
        self.stress_started = False
        self.prefill_timed_out = False
        self.store_receipts = {}
        self.accepted = 0

    def send(self, command):
        self.uart.write(command + b"\n")

    def stimulus(self, now, record_count):
        if self.name == "S1":
            return
        if now >= self.next_status:
            self.send(b"STATUS")
            self.next_status = now + (2000 if self.name == "S3" else 30000)

        if self.name == "S3" and record_count == 8 and not self.stress_started:
            self.stress_started = True
            self.start_time = now
            self.tap_count = 0
            self.status_count = 0
            self.hist_rows = 0
        if self.name == "S2" and record_count and now >= self.next_history:
            self.send(b"HISTORY")
            self.next_history = now + 60000

        # Every elapsed release starts at most one round. A missing response
        # cannot cause the driver to send repeated START commands in one slot.
        if not self.active and now >= self.next_attempt:
            self.send(b"START")
            self.starts_sent += 1
            self.active = True
            self.next_attempt = now + (7500 if self.name == "S3" else 30000)
            self.attempt_end = now + 16000
        elif self.active and now >= self.attempt_end:
            self.active = False

        # Place the functional requests before the intentional flood so their
        # response is measurable even when the UART ring reaches capacity.
        if self.name == "S3" and self.stress_started and now >= self.next_history:
            self.send(b"HISTORY")
            self.uart.write(b"STATUS\n" * 30)
            self.next_history = now + 4000

    def process(self, line):
        if line.startswith("BOOT "):
            self.boot += 1
            if self.hearts:
                self.continuity = False
        if line.startswith("TAP "):
            self.tap_count += 1
        if line.startswith("STATUS "):
            self.status_count += 1
        if line.startswith("HIST "):
            self.hist_rows += 1
        if line.startswith("ERR busy") or line.startswith("ERR inputs"):
            self.active = False
            self.start_rejected += 1
        if line == "OK START":
            self.accepted += 1
        store = re.match(r"STORE id=(\d+) ok=(\d+) ", line)
        if store:
            self.store_receipts[int(store[1])] = bool(int(store[2]))
        result = RESULT.fullmatch(line)
        if result:
            self.completed.append({"id": int(result[1]), "saved": bool(int(result[2]))})
            self.active = False
        heartbeat = HEART.fullmatch(line)
        if not heartbeat:
            return
        reading = tuple(map(int, heartbeat.groups()))
        if self.hearts and not 4900 <= reading[0] - self.hearts[-1][0] <= 5100:
            self.continuity = False
        self.hearts.append(reading)
        self.last = reading[0]
        self.readiness &= bool(reading[2])
        if self.start_time is None and self.name != "S3":
            self.start_time = self.last
        if self.name == "S3" and not self.stress_started and self.last - self.hearts[0][0] >= 120000:
            self.prefill_timed_out = True
        if not self.completed_window() and not self.prefill_timed_out:
            self.stimulus(self.last, reading[1])

    def completed_window(self):
        return self.start_time is not None and self.last - self.start_time >= self.duration

    def run(self):
        no_progress = monotonic() + 50
        with (self.out / "nominal.uart").open("w", buffering=1) as raw:
            while not self.completed_window() and monotonic() < no_progress:
                line = self.uart.readline().decode(errors="replace").strip()
                if line:
                    raw.write(line + "\n")
                    before = self.last
                    self.process(line)
                    if self.last > before:
                        no_progress = monotonic() + 45
                if not self.continuity or self.boot > 1 or self.prefill_timed_out:
                    break

            if self.completed_window():
                if self.name == "S3":
                    # A saturated RX ring can leave a partial final command.
                    # Clear that line after the measurement window.
                    self.send(b"")
                    sleep(0.25)
                self.send(b"STATS")
                deadline = monotonic() + 8
                while monotonic() < deadline:
                    line = self.uart.readline().decode(errors="replace").strip()
                    if line:
                        raw.write(line + "\n")
                        if line.startswith("JITTER "):
                            break

        elapsed = self.last - self.start_time if self.start_time is not None else 0
        evidence = {
            "scenario": self.name,
            "interval_ms": elapsed,
            "target_ms": self.duration,
            "boot_lines": self.boot,
            "continuous": self.continuity,
            "available_at_each_heart": self.readiness,
            "first_measured_heart_ms": self.start_time,
            "last_measured_heart_ms": self.last,
            "heartbeats": len(self.hearts),
            "starts_sent": self.starts_sent,
            "starts_accepted": self.accepted,
            "prefill_timed_out": self.prefill_timed_out,
            "start_rejected": self.start_rejected,
            "completed_attempts": self.completed,
            "tap_events": self.tap_count,
            "status_lines": self.status_count,
            "history_rows": self.hist_rows,
        }
        if self.hearts:
            keys = ("t_ms","records","imu","tap_miss","cue_miss","adc_miss","imu_miss","busy_pm","ore","rx_drop","out_drop")
            evidence["final_heartbeat"] = dict(zip(keys, self.hearts[-1]))
        ids = [row["id"] for row in self.completed]
        evidence["window_valid"] = bool(self.completed_window() and self.continuity and self.boot == 1)
        evidence["valid"] = evidence["window_valid"]
        if self.name == "S3":
            evidence["valid"] &= self.tap_count >= 30 and self.hist_rows > 0
        if self.name == "S2":
            minimum_attempts = max(1, self.duration // 30000 - 1)
            history = history_integrity((self.out / "nominal.uart").read_text().splitlines())
            evidence["history_exam"] = history
            evidence["crc_backed_saves"] = sum(
                row["saved"] and self.store_receipts.get(row["id"], False) for row in self.completed
            )
            evidence["save_sequence_valid"] = all(second == first + 1 for first, second in zip(ids, ids[1:]))
            evidence["product_pass"] = (
                self.readiness and len(self.completed) >= minimum_attempts
                and evidence["save_sequence_valid"] and evidence["crc_backed_saves"] == len(self.completed)
                and all(value == 0 for value in self.hearts[-1][8:11])
                and history["complete_exports"] > 0
                and history["ordered_unique_in_each_export"] and not history["mismatched_rows"]
            )
            evidence["valid"] &= evidence["product_pass"]
        return evidence


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scenario", choices=("S1", "S2", "S3"))
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--duration", type=int, required=True, help="MCU milliseconds")
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    options.output.mkdir(exist_ok=True, parents=True)
    with connect(options.port, 50) as uart:
        evidence = Scenario(uart, options.output, options.scenario, options.duration).run()
    path = options.output / f"{options.scenario}.result.json"
    path.write_text(json.dumps(evidence, indent=2) + "\n")
    return 0 if evidence["valid"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
