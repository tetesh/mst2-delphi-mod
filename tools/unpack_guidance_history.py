#!/usr/bin/env python3
"""Decode incoming AGD2 or Java NavSD history files exported by unpack_diagnostics.py."""
import argparse
import json
from pathlib import Path
import re
import struct
import sys
import zlib


CAP = 1024 * 1024
HEADER = struct.Struct(">4sQQQQHHI")
KIND = {
    1: "OPEN_LEGACY", 2: "CLOSE", 3: "GAP", 4: "OPEN_MODERN",
    0x8003: "NavigationStatus", 0x8004: "NextTurn", 0x8005: "NextTurnDistance",
    0x8006: "NavigationNotification", 0x8007: "NavigationCurrentPosition",
}

# Wire fields are retained in order, including repeated empty strings and
# unrecognized fields. Output shows what the phone sent on the AA channel.
DISTANCE = {1: ("meters", int), 2: ("display_distance", str), 3: ("display_unit", int)}
SCHEMA = {
    0x8003: {1: ("status", int)},
    0x8004: {1: ("road", str), 2: ("side", int), 3: ("event", int),
             4: ("icon", bytes), 5: ("turn_number", int), 6: ("turn_angle", int)},
    0x8005: {1: ("meters", int)},
    0x8006: {
        1: ("step", {
            1: ("maneuver", {1: ("type", int), 2: ("turn_number", int), 3: ("turn_angle", int)}),
            2: ("instruction", {1: ("text", str)}),
            3: ("lane", {1: ("direction", {})}),
            4: ("road_names", {1: ("road", str)}),
        }),
        2: ("destination", {1: ("address", str), 2: ("charging", bytes)}),
    },
    0x8007: {
        1: ("next_step", {1: ("distance", DISTANCE), 2: ("seconds", int)}),
        2: ("destination", {1: ("distance", DISTANCE), 2: ("eta", str), 3: ("seconds", int)}),
        3: ("current_road", {1: ("text", str)}),
    },
}
OUTGOING_CAP = 512 * 1024
STATUS_CAP = 4096
OUTGOING_TEXT_CAP = 76
ORIGIN = re.compile(r"-?[0-9]{1,19}-[1-9][0-9]{0,18}")
INTEGER = re.compile(r"-?[0-9]{1,19}")
HEX_CRC = re.compile(rb"[0-9a-fA-F]{1,8}")
HEX_TEXT = re.compile(r"[0-9a-fA-F]*")
EVENTS = {"prepared", "decision", "attempt", "return", "failure", "entity_failure"}
SELECTION_NUMBERS = {"datatype", "value", "source_token"}
SELECTION_RESULTS = {"accepted", "rejected", "ignored", "waiting_parked_map", "transport_error", "interrupted"}
REQUIRED_NUMBERS = {
    "v", "seq", "mono_ms", "fid", "call", "owner_epoch", "admitted_epoch", "owns", "running", "attachment",
}
OPTIONAL_NUMBERS = {
    "generation", "revision", "route_epoch", "active", "maneuver", "direction",
    "distance_m", "road_chars", "instruction_chars",
}
STATUS_NUMBERS = {"offered", "written", "dropped_full", "dropped_io", "rotations", "closed", "writer_failures"}


def varint(data, offset):
    value = 0
    for shift in range(0, 70, 7):
        if offset == len(data):
            raise ValueError("truncated varint")
        byte = data[offset]
        offset += 1
        if shift == 63 and byte > 1:
            raise ValueError("varint exceeds 64 bits")
        value |= (byte & 127) << shift
        if byte < 128:
            return value, offset
    raise ValueError("varint exceeds 64 bits")


def fields(data, schema):
    result = []
    offset = 0
    while offset < len(data):
        tag, offset = varint(data, offset)
        number, wire = divmod(tag, 8)
        if not 0 < number < 2**29:
            raise ValueError(f"invalid field number {number}")
        cell = {"field": number, "wire": wire}
        name, kind = schema.get(number, (None, None))
        if name is not None:
            cell["name"] = name
        if wire == 0:
            cell["value"], offset = varint(data, offset)
            if kind is not None and kind is not int:
                cell["error"] = "expected length-delimited field"
        elif wire in (1, 2, 5):
            if wire == 2:
                size, offset = varint(data, offset)
            else:
                size = 8 if wire == 1 else 4
            if size > len(data) - offset:
                raise ValueError(f"truncated field {number}")
            payload = data[offset:offset + size]
            offset += size
            if wire == 2 and kind is str:
                try:
                    cell["value"] = payload.decode("utf-8")
                except UnicodeDecodeError:
                    cell.update(hex=payload.hex(), error="invalid UTF-8")
            elif wire == 2 and isinstance(kind, dict):
                try:
                    cell["fields"] = fields(payload, kind)
                except ValueError as exc:
                    cell.update(hex=payload.hex(), error=str(exc))
            else:
                cell["hex"] = payload.hex()
                if kind is not None and (wire != 2 or kind is int):
                    cell["error"] = "unexpected wire type"
        else:
            raise ValueError(f"unsupported wire type {wire}")
        result.append(cell)
    return result


def decode(data, expected_boot=None):
    if len(data) > CAP:
        raise ValueError("history exceeds 1 MiB")
    boot = expected_boot
    records, gaps = [], []
    offset = previous_serial = previous_generation = 0
    issue = None
    while offset < len(data):
        tail = len(data) - offset
        prefix = b"AGD2" if boot is None else b"AGD2" + boot.to_bytes(8, "big")
        common = min(len(prefix), tail)
        if data[offset:offset + common] != prefix[:common]:
            issue = "bad AGD2 magic or boot token"
            break
        if tail < HEADER.size:
            issue = "short final header"
            break
        _, token, generation, serial, at, channel, kind, size = HEADER.unpack_from(data, offset)
        if (not token or not 1 <= channel <= 255 or
                not previous_serial < serial < 2**63 or
                not max(1, previous_generation) <= generation < 2**63 or
                not at or kind not in KIND or size > 8192 or (kind <= 4 and size)):
            issue = "invalid AGD2 header or record order"
            break
        end = offset + HEADER.size + size
        if end + 4 > len(data):
            issue = "short final body or CRC"
            break
        crc, = struct.unpack_from(">I", data, end)
        if zlib.crc32(data[offset:end]) != crc:
            issue = "bad AGD2 CRC"
            break
        boot = token
        if serial > previous_serial + 1:
            gaps.append({"from": previous_serial + 1, "through": serial - 1})
        body = data[offset + HEADER.size:end]
        record = {"offset": offset, "serial": serial, "generation": generation, "monotonic_ms": at,
                  "channel": channel, "kind": f"{kind:04x}", "message": KIND[kind], "body_hex": body.hex()}
        if kind in SCHEMA:
            try:
                record["fields"] = fields(body, SCHEMA[kind])
            except ValueError as exc:
                record["body_error"] = str(exc)
        records.append(record)
        offset = end + 4
        previous_serial, previous_generation = serial, generation
    return {"boot": f"{boot:016x}" if boot is not None else None, "file_bytes": len(data),
            "valid_bytes": offset, "trailing_bytes": len(data) - offset,
            "issue": issue, "serial_gaps": gaps, "records": records}


def boot_token(value):
    if len(value) != 16 or any(c not in "0123456789abcdefABCDEF" for c in value) or int(value, 16) == 0:
        raise argparse.ArgumentTypeError("expected a nonzero 16-digit hex boot token")
    return int(value, 16)


def outgoing_fields(line, required, optional=()):
    body, separator, checksum = line.rpartition(b" crc32=")
    if not separator or not HEX_CRC.fullmatch(checksum) or zlib.crc32(body) != int(checksum, 16):
        raise ValueError("bad FID20 CRC")
    values = {}
    for token in body.decode("ascii").split(" "):
        key, separator, value = token.partition("=")
        if not separator or not key or key in values or (value and not value.isprintable()):
            raise ValueError("invalid or duplicate FID20 field")
        if key in required or key in optional:
            if not INTEGER.fullmatch(value) or not -(2**63) <= int(value) < 2**63:
                raise ValueError(f"invalid FID20 integer {key}")
            value = int(value)
        values[key] = value
    if not required <= values.keys() or not ORIGIN.fullmatch(values.get("origin", "")):
        raise ValueError("missing FID20 numbers or writer origin")
    return values


def outgoing_record(line):
    row = outgoing_fields(line, REQUIRED_NUMBERS, OPTIONAL_NUMBERS | SELECTION_NUMBERS | {"text_bytes"})
    if (row["v"] != 1 or row["seq"] < 1 or row["mono_ms"] < 0 or row["call"] < 0 or
            row["attachment"] < 1 or row["owns"] not in (0, 1) or row["running"] not in (0, 1) or
            row.get("phone") not in {"none", "aa", "carplay"} or not row.get("detail")):
        raise ValueError("invalid FID20 event header")
    if row["fid"] == 39:
        event = row.get("event")
        allowed = {"-"} if event == "receive" else SELECTION_RESULTS
        if (row["call"] == 0 or event not in {"receive", "result"} or row.get("op") != "setget" or
                row.get("flow") != "aid_to_hu" or row["detail"] not in allowed or
                not SELECTION_NUMBERS <= row.keys() or not 0 <= row["source_token"] <= 0xFFFFFFFF):
            raise ValueError("invalid FID39 SetGet header")
        return row
    if row["fid"] != 20 or row.get("event") not in EVENTS or row.get("op") not in {"-", "status", "get"}:
        raise ValueError("invalid FID20 event header")
    if "text_bytes" in row or "text_hex" in row:
        size = row.get("text_bytes", -1)
        encoded = row.get("text_hex")
        if (size < 0 or encoded is None or not HEX_TEXT.fullmatch(encoded) or
                len(encoded) != 2 * min(size, OUTGOING_TEXT_CAP)):
            raise ValueError("invalid FID20 text bytes")
        text = bytes.fromhex(encoded)
        if len(text) == size:
            row["text"] = text.decode("utf-8")
        else:
            row["text_prefix"] = text.decode("utf-8", errors="replace")
            row["text_truncated"] = True
    return row


def decode_outgoing(current, previous=None, status=None):
    records, conflicts, issues = {}, set(), []
    duplicate_count = 0
    segments = {}
    for segment, data in (("previous", previous), ("current", current)):
        if data is None:
            continue
        if len(data) > OUTGOING_CAP:
            raise ValueError(f"{segment} FID20 trace exceeds 512 KiB")
        segments[segment] = len(data)
        lines = data.split(b"\n")
        for line_number, line in enumerate(lines[:-1], 1):
            try:
                if len(line) > 2048:
                    raise ValueError("oversize FID20 record")
                row = outgoing_record(line)
                origin_rows = records.setdefault(row["origin"], {})
                key = (row["origin"], row["seq"])
                if key in conflicts:
                    continue
                prior = origin_rows.get(row["seq"])
                if prior is not None:
                    if prior != row:
                        conflicts.add(key)
                        del origin_rows[row["seq"]]
                        raise ValueError("conflicting duplicate FID20 sequence")
                    duplicate_count += 1
                else:
                    origin_rows[row["seq"]] = row
            except ValueError as exc:
                issues.append({"segment": segment, "line": line_number, "error": str(exc)})
        if lines[-1]:
            issues.append({"segment": segment, "line": len(lines), "error": "short final FID20 record"})

    writer = None
    if status is not None:
        try:
            if len(status) > STATUS_CAP or status.count(b"\n") != 1 or not status.endswith(b"\n"):
                raise ValueError("invalid FID20 status framing")
            writer = outgoing_fields(status[:-1], STATUS_NUMBERS)
            if any(writer[key] < 0 for key in STATUS_NUMBERS) or writer["closed"] not in (0, 1):
                raise ValueError("invalid FID20 status counters")
            records.setdefault(writer["origin"], {})
        except ValueError as exc:
            issues.append({"segment": "status", "error": str(exc)})
            writer = None

    ordered, gaps = [], []
    for origin, rows in records.items():
        last = 0
        for seq, row in sorted(rows.items()):
            if seq > last + 1:
                gaps.append({"origin": origin, "from": last + 1, "through": seq - 1,
                             "position": "between" if last else "before_retained"})
            ordered.append(row)
            last = seq
        if writer and writer["origin"] == origin and writer["offered"] > last:
            gaps.append({"origin": origin, "from": last + 1, "through": writer["offered"],
                         "position": "after_retained"})
    return {"format": "FID20", "segments": segments, "issues": issues, "writer_status": writer,
            "duplicate_records": duplicate_count, "serial_gaps": gaps, "records": ordered}


def read_bounded(path, cap):
    with path.open("rb") as stream:
        return stream.read(cap + 1)


def print_outgoing(result):
    for row in result["records"]:
        if row["fid"] == 39:
            print(f"{row['mono_ms']:>10}ms origin={row['origin']} seq={row['seq']} "
                  f"{row['event']} AID->HU SetGet fid=39 value={row['value']} datatype={row['datatype']} "
                  f"call={row['call']} source_token={row['source_token']} detail={row['detail']}")
            continue
        text = row.get("text", row.get("text_prefix"))
        print(f"{row['mono_ms']:>10}ms origin={row['origin']} seq={row['seq']} "
              f"{row['event']} op={row['op']} phone={row['phone']} call={row['call']} "
              f"detail={row['detail']} reason={row.get('reason', '-')} "
              f"selection={row.get('selection', '-')} text={json.dumps(text, ensure_ascii=False)}"
              f"{' (prefix)' if row.get('text_truncated') else ''}")
    for gap in result["serial_gaps"]:
        print(f"serial gap origin={gap['origin']} {gap['from']}..{gap['through']} ({gap['position']})")
    if result["writer_status"]:
        print("writer", json.dumps(result["writer_status"]))
    for issue in result["issues"]:
        print(json.dumps(issue), file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("history", type=Path)
    parser.add_argument("--boot", type=boot_token)
    parser.add_argument("--format", choices=("auto", "incoming", "outgoing"), default="auto")
    parser.add_argument("--previous", type=Path, help="previous 512 KiB Java history segment")
    parser.add_argument("--status", type=Path, help="Java history writer status from the same capture")
    parser.add_argument("--json", action="store_true", help="emit chronological machine-readable JSON")
    parser.add_argument("--allow-torn", action="store_true", help="accept a reported short final record")
    args = parser.parse_args()
    try:
        data = read_bounded(args.history, CAP)
        outgoing = args.format == "outgoing" or (args.format == "auto" and (
            args.previous is not None or args.status is not None or data.startswith(b"v=1 ")))
        if outgoing:
            if args.boot is not None:
                parser.error("--boot applies to incoming AGD2")
            previous = read_bounded(args.previous, OUTGOING_CAP) if args.previous else None
            status = read_bounded(args.status, STATUS_CAP) if args.status else None
            result = decode_outgoing(data, previous, status)
        else:
            if args.previous or args.status:
                parser.error("--previous and --status apply to outgoing FID20")
            result = decode(data, args.boot)
    except (OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")
    if args.json:
        print(json.dumps(result, indent=2, ensure_ascii=False))
    elif outgoing:
        print_outgoing(result)
    else:
        print(f"boot={result['boot']} valid_bytes={result['valid_bytes']} file_bytes={result['file_bytes']}")
        for record in result["records"]:
            payload = record.get("fields", record.get("body_error", ""))
            print(f"{record['monotonic_ms']:>10}ms seq={record['serial']} gen={record['generation']} "
                  f"ch={record['channel']} {record['message']} {json.dumps(payload, ensure_ascii=False)}")
        for gap in result["serial_gaps"]:
            print(f"serial gap {gap['from']}..{gap['through']}")
        if result["issue"]:
            print(f"offset={result['valid_bytes']} {result['issue']}", file=sys.stderr)
    issues = [i["error"] for i in result["issues"]] if outgoing else [result["issue"]]
    return int(any(issue and not (args.allow_torn and issue.startswith("short final ")) for issue in issues))


if __name__ == "__main__":
    sys.exit(main())
