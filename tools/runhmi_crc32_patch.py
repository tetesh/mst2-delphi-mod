#!/usr/bin/env python3

import sys
import zlib
import shutil
from pathlib import Path

SOURCE_CRC = 0x03B42881
SOURCE_SIZE = 11865

TARGET_CRC = 0x82D38C49
TARGET_SIZE = 12127


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def patch(data):
    padding_size = TARGET_SIZE - len(data)

    if padding_size < 68:
        raise ValueError("Недостаточно места для padding")

    # Добавляем комментарий из печатных ASCII-символов
    result = bytearray(
        data + b"\n# " + b"0" * (padding_size - 4) + b"\n"
    )

    base_crc = crc32(result)
    delta = base_crc ^ TARGET_CRC
    offset = len(data) + 3

    basis = [0] * 32
    masks = [0] * 32

    # Вычисляем влияние каждого изменяемого символа
    for i in range(64):
        result[offset + i] = ord("1")
        value = crc32(result) ^ base_crc
        result[offset + i] = ord("0")

        mask = 1 << i

        for bit in range(31, -1, -1):
            if not (value & (1 << bit)):
                continue

            if basis[bit]:
                value ^= basis[bit]
                mask ^= masks[bit]
            else:
                basis[bit] = value
                masks[bit] = mask
                break

    # Решаем систему линейных уравнений над GF(2)
    solution = 0

    for bit in range(31, -1, -1):
        if delta & (1 << bit):
            if not basis[bit]:
                raise RuntimeError("CRC32 недостижим")

            delta ^= basis[bit]
            solution ^= masks[bit]

    # Применяем найденные изменения
    for i in range(64):
        if solution & (1 << i):
            result[offset + i] = ord("1")

    assert len(result) == TARGET_SIZE
    assert crc32(result) == TARGET_CRC

    return result


if len(sys.argv) != 3:
    sys.exit(f"Usage: {sys.argv[0]} input.sh output.sh")

src = Path(sys.argv[1])
dst = Path(sys.argv[2])

data = src.read_bytes()

print(f"Source size:  {len(data)}")
print(f"Source CRC32: {crc32(data):08X}")

if len(data) != SOURCE_SIZE or crc32(data) != SOURCE_CRC:
    sys.exit("Исходный файл не соответствует ожидаемым параметрам")

result = patch(data)

dst.write_bytes(result)
shutil.copymode(src, dst)

print(f"Target size:  {len(result)}")
print(f"Target CRC32: {crc32(result):08X}")
print(f"Padding:      {len(result) - len(data)} bytes")
print(f"Saved:        {dst}")
