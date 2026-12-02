#!/usr/bin/env python3
"""Verify a completed diagnostic bundle, then unpack its captured source files."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat

MIB = 1024 * 1024
PHASES = {"snapshot", "initial", "periodic", "fault", "final"}
SOURCE = re.compile(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,62}")
RUN = re.compile(r"run-[0-9a-f]{16}-[0-9a-f]{8}-[0-9a-f]{3}")
DIGEST = re.compile(r"[0-9a-f]{64}")


def regular_bytes(path, limit):
    flags = os.O_RDONLY | os.O_NONBLOCK | getattr(os, "O_NOFOLLOW", 0)
    with os.fdopen(os.open(path, flags), "rb") as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > limit:
            raise ValueError(f"{path.name} is not a regular file within the size bound")
        data = stream.read(limit + 1)
        if len(data) != info.st_size:
            raise ValueError(f"{path.name} changed while reading")
    return data


def unique_object(items):
    result = {}
    for key, value in items:
        if key in result:
            raise ValueError(f"duplicate JSON key {key!r}")
        result[key] = value
    return result


def metadata(path, limit):
    data = regular_bytes(path, limit)
    obj = json.loads(data, object_pairs_hook=unique_object)
    if not isinstance(obj, dict) or type(obj.get("schema")) is not int or obj["schema"] != 1:
        raise ValueError(f"unsupported schema for {path.name}")
    return data, obj


def integer(value, bound):
    return type(value) is int and 0 <= value <= bound


def unpack(run, destination):
    marker_data, marker = metadata(run / "complete.json", 512)
    index_data, index = metadata(run / "index.json", MIB)
    bundle = regular_bytes(run / "bundle.bin", 15 * MIB)
    status = marker.get("status")
    run_name = marker.get("run")
    if (marker.get("owner") != "mst2-diag-v1" or not isinstance(run_name, str)
            or not RUN.fullmatch(run_name) or run.name != run_name
            or status not in ("COLLECT_OK", "COLLECT_PARTIAL")
            or index.get("status") != status or index.get("payload_bytes") != len(bundle)):
        raise ValueError("completion marker and index do not match")
    records = index.get("records")
    if not isinstance(records, list) or len(records) > 1024:
        raise ValueError("invalid index record count")

    exports = []
    names = set()
    offset = 0
    for ordinal, record in enumerate(records):
        if not isinstance(record, dict):
            raise ValueError(f"invalid record {ordinal}")
        id_, phase, batch = (record.get(field) for field in ("id", "phase", "batch"))
        if (not isinstance(id_, str) or not SOURCE.fullmatch(id_)
                or not isinstance(phase, str) or phase not in PHASES or not integer(batch, 1024)):
            raise ValueError(f"invalid name in record {ordinal}")
        name = (f"{batch:04d}-{phase}", id_)
        if name in names:
            raise ValueError(f"duplicate source in record {ordinal}")
        names.add(name)
        length, start, digest = (record.get(field) for field in ("bytes", "offset", "sha256"))
        if (not integer(length, MIB) or not integer(start, len(bundle)) or start != offset
                or offset + length > len(bundle)):
            raise ValueError(f"invalid payload range in record {ordinal}")
        offset += length
        if digest is None and not length:
            continue
        if (not isinstance(digest, str) or not DIGEST.fullmatch(digest)
                or hashlib.sha256(memoryview(bundle)[start:offset]).hexdigest() != digest):
            raise ValueError(f"SHA256 mismatch in record {ordinal}")
        exports.append((name, start, offset))
    if offset != len(bundle):
        raise ValueError("index does not cover the full bundle")

    destination.mkdir()
    with (destination / "index.json").open("xb") as target:
        target.write(index_data)
    with (destination / "complete.json").open("xb") as target:
        target.write(marker_data)
    for (batch, id_), start, end in exports:
        output = destination / batch
        output.mkdir(exist_ok=True)
        with (output / id_).open("xb") as target:
            target.write(memoryview(bundle)[start:end])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="directory with complete.json, index.json and bundle.bin")
    parser.add_argument("destination", type=Path, help="new directory for verified files")
    args = parser.parse_args()
    try:
        unpack(args.run, args.destination)
    except (OSError, ValueError) as error:
        parser.exit(1, f"unpack_diagnostics: {error}\n")


if __name__ == "__main__":
    main()
