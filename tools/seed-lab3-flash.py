"""Stage the same firmware code with a specified initial STM32 journal image."""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib


BASE = 0x08007000
PAGE_SIZE = 2048
TOTAL_SIZE = PAGE_SIZE * 2
MAGIC = 0x50545531
COMPLETE = 0x43524321
RECORD_SIZE = 48


def make_record(number):
    body = struct.pack("<IIIHH8h8B", MAGIC, 0, number, 105, 0, *([0] * 8), *([4] * 8))
    return body + struct.pack("<II", zlib.crc32(body), COMPLETE)


def flash_image(count, torn):
    image = bytearray(b"\xff" * TOTAL_SIZE)
    records_per_page = PAGE_SIZE // RECORD_SIZE
    for index in range(count):
        offset = index // records_per_page * PAGE_SIZE + index % records_per_page * RECORD_SIZE
        image[offset:offset + RECORD_SIZE] = make_record(index + 1)
    if torn:
        offset = count // records_per_page * PAGE_SIZE + count % records_per_page * RECORD_SIZE
        body = make_record(count + 1)[:torn * 8]
        image[offset:offset + len(body)] = body
    return bytes(image)


def intel_hex(data, address, code=0):
    record = bytes([len(data), (address >> 8) & 255, address & 255, code]) + data
    return ":" + (record + bytes([(-sum(record)) & 255])).hex().upper()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("output", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--image", type=Path)
    group.add_argument("--records", type=int, choices=range(43))
    parser.add_argument("--torn", type=int, default=0, choices=range(6))
    args = parser.parse_args()

    data = args.image.read_bytes() if args.image else flash_image(args.records, args.torn)
    if len(data) != TOTAL_SIZE:
        parser.error("journal image must have exactly 4096 bytes")
    source = args.firmware.read_text().splitlines()
    if source[-1] != ":00000001FF":
        parser.error("expected a standard terminating Intel HEX record")
    section = [intel_hex(struct.pack(">H", BASE >> 16), 0, 4)]
    section.extend(intel_hex(data[index:index + 16], BASE + index) for index in range(0, len(data), 16))
    args.output.write_text("\n".join(source[:-1] + section + [source[-1]]) + "\n")
    journal = args.output.with_suffix(".journal.bin")
    journal.write_bytes(data)
    manifest = {"journal_address": hex(BASE), "journal_sha256": hashlib.sha256(data).hexdigest(),
                "original_hex_sha256": hashlib.sha256(args.firmware.read_bytes()).hexdigest(),
                "project_hex_sha256": hashlib.sha256(args.output.read_bytes()).hexdigest(),
                "complete_records_seeded": args.records, "partial_doublewords": args.torn}
    args.output.with_suffix(".json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
