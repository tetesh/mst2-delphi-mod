#!/usr/bin/env python3

import argparse
import shutil
import sys
import zlib
from pathlib import Path

TARGET_CRC = 0xD21F174E
TARGET_SIZE = 5315


def crc32(data):
    return zlib.crc32(data) & 0xFFFFFFFF


def patch(data, target_size, target_crc):
    prefix = b"\n# "
    suffix = b"\n"
    padding_size = target_size - len(data)
    editable_size = padding_size - len(prefix) - len(suffix)

    if padding_size < 0:
        raise ValueError(f"Исходный файл больше целевого размера на {-padding_size} байт")
    if padding_size == 0:
        if crc32(data) == target_crc:
            return data
        raise ValueError("Размер уже совпадает, а CRC32 отличается. Места для добивки нет")
    if editable_size < 0:
        raise ValueError(f"Доступно {padding_size} байт. Для комментария нужно минимум 4")

    # Четыре младших бита дают символы от '@' до 'O'.
    # Девять соседних байтов дают 32 независимых изменения CRC32.
    result = bytearray(data + prefix + b"@" * editable_size + suffix)
    offset = len(data) + len(prefix)
    base_crc = crc32(result)
    delta = base_crc ^ target_crc
    variable_bits = min(editable_size, 9) * 4

    basis = [0] * 32
    masks = [0] * 32

    # Вычисляем влияние каждого изменяемого бита на CRC32.
    for i in range(variable_bits):
        byte_index, bit_index = divmod(i, 4)
        bit_mask = 1 << bit_index
        result[offset + byte_index] ^= bit_mask
        value = crc32(result) ^ base_crc
        result[offset + byte_index] ^= bit_mask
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

    # Решаем систему линейных уравнений над GF(2).
    solution = 0
    for bit in range(31, -1, -1):
        if delta & (1 << bit):
            if not basis[bit]:
                raise ValueError(
                    f"CRC32 {target_crc:08X} недостижим с помощью комментария "
                    f"в пределах {padding_size} байт. От 13 байт достижим любой CRC32"
                )

            delta ^= basis[bit]
            solution ^= masks[bit]

    for i in range(variable_bits):
        if solution & (1 << i):
            byte_index, bit_index = divmod(i, 4)
            result[offset + byte_index] ^= 1 << bit_index

    if len(result) != target_size or crc32(result) != target_crc:
        raise RuntimeError("Итоговый размер или CRC32 не совпадает с ожидаемым")

    return result


def main():
    parser = argparse.ArgumentParser(description="Дописывает комментарий для заданных размера и CRC32")
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--target-size", type=int, default=TARGET_SIZE, help=f"по умолчанию {TARGET_SIZE}")
    parser.add_argument("--target-crc", default=f"{TARGET_CRC:08X}", help="CRC32 в hex, по умолчанию C71E77EA")
    args = parser.parse_args()

    try:
        target_crc = int(args.target_crc, 16)
    except ValueError:
        parser.error("--target-crc должен быть числом в шестнадцатеричном виде")
    if not 0 <= target_crc <= 0xFFFFFFFF:
        parser.error("--target-crc должен быть в диапазоне 00000000–FFFFFFFF")
    if args.target_size < 0:
        parser.error("--target-size должен быть неотрицательным")

    src = args.input
    dst = args.output
    data = src.read_bytes()

    print(f"Source size:  {len(data)}")
    print(f"Source CRC32: {crc32(data):08X}")

    try:
        result = patch(data, args.target_size, target_crc)
    except ValueError as error:
        sys.exit(str(error))

    dst.write_bytes(result)
    shutil.copymode(src, dst)

    print(f"Target size:  {len(result)}")
    print(f"Target CRC32: {crc32(result):08X}")
    print(f"Padding:      {len(result) - len(data)} bytes")
    print(f"Saved:        {dst}")


if __name__ == "__main__":
    main()