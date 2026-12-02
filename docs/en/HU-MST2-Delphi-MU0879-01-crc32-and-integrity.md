# Delphi MU0879: CRC32 and SystemManager integrity checks

Scope: the investigated `SystemManager` from Delphi `MST2_EU_VW_P0879D / MU0879`. Its code checks two fixed, ordered file lists. Editing `runHMI.sh` affects verification before any added Java class executes.

The algorithm was recovered from ARM instructions and the CRC table. A local implementation passed 64 checks: 28 CRC vectors and 36 comparisons between original and modified launchers using different incoming states. All 256 table entries and instructions at ten locations were checked. This is a host transcription verified against original bytes; the original ARM function was not executed in this check.

## Monitored lists and order

### SWDL

1. `/etc/rc`
2. `/etc/procman_core.cfg`
3. `/ffs/sbin/InstallationManager`
4. `/ffs/sbin/APUpdate`

### Apps

1. `/extbin/apps/bin/AudioManager`
2. `/ifs2/SWaP`
3. `/proc/boot/SystemManager`
4. `/proc/boot/ConsoleManager`
5. `/extbin/apps/GEM/OnlineCoreServices.esd`
6. `/extbin/apps/GEM/OnlineServices.esd`
7. `/extbin/apps/hmi/HMI/runHMI.sh`

These are the paths supplied by the verifier. In the investigated filesystem layout, installation operations for the first two configuration files use `/ffs/etc/rc` and `/ffs/etc/procman_core.cfg`. On another system, separately establish path correspondence and the content actually read.

The lists belong to this particular SystemManager. A file's absence from these lists does not establish that no other component checks it.

## Single-file algorithm

The reflected polynomial is `0xEDB88320`. Each byte is processed as follows:

```python
state = incoming_seed
for byte in data:
    state = table[(state ^ byte) & 0xFF] ^ (state >> 8)
result = (~state) & 0xFFFFFFFF
```

With `incoming_seed=0xFFFFFFFF`, the result equals standard `zlib.crc32(data)`. For an arbitrary incoming raw state `S`:

```python
result = zlib.crc32(data, S ^ 0xFFFFFFFF) & 0xFFFFFFFF
```

The entire file content is read. The primitive does not add the pathname or the length suffix used by POSIX `cksum`.

## List aggregation

Each list starts with `0xFFFFFFFF`. The completed, already complemented result of one file becomes the next file's **raw incoming state**. Consequently, this is not ordinary CRC over the concatenation of all files.

Example for an explicitly ordered list of local copies:

```python
from pathlib import Path
import zlib

def systemmanager_list_crc(paths):
    state = 0xFFFFFFFF
    for path in paths:
        state = zlib.crc32(Path(path).read_bytes(), state ^ 0xFFFFFFFF)
        state &= 0xFFFFFFFF
    return state
```

Paths must appear in the monitored list's order. This example only reads existing copies; it changes neither files nor stored expected values.

A single-file CRC32, a list result and SHA256 are different quantities. Comparing the complete system result requires every file in the list, not just the launcher.

## Verifier report

Both result fields initially receive `0xFFFFFFFF`; the code computes the lists under the applicable conditions. In the analyzed path, the two 32-bit results are written little-endian after a one-byte mode. A `02 01 08 29` header wraps this nine-byte payload; the complete submission is 13 bytes.

The internal sender uses SAL event `373` (decimal). This is an internal SystemManager report, not a demonstrated raw CAN frame. Analyzing the sender does not establish the entire acceptance logic, reset cause or exact emergency timer at the receiving end.

## Preserved checksum values

The verified filesystem baseline uses these standard CRC32 values:

| File in the installed layout | Size | CRC32 |
|---|---:|---|
| `/extbin/apps/hmi/HMI/runHMI.sh` | `12127` bytes | `82D38C49` |
| `/ffs/etc/rc` | `2901` bytes | `DF24D21B` |
| `/ffs/etc/procman_core.cfg` | `5315` bytes | `D21F174E` |

The preparation name `rc.early` refers to content installed at `/ffs/etc/rc`. SystemManager itself checks `/etc/rc`.

Comparing original and Congo `runHMI.sh` variants showed equal size and CRC despite different SHA digests and content. Their behavior also matched for 36 different incoming states. Because the launcher is the final Apps entry, preserving its behavior for the same incoming state preserves the Apps result when preceding files are unchanged.

The `procman_core.cfg` profile changing `ConnectMCP -dw/-ew` widths from `800` to `1024` was separately checked for equal original CRC and behavior across different incoming states. This changes video buffers; it does not establish a change to the HU display's physical resolution.

These sizes are the supported contract of the investigated baseline. The analysis did not establish a separate hardcoded requirement that `runHMI.sh` must be exactly 12127 bytes independently of CRC. These values must not be generalized to every software version.

## Checking a file copy

On a computer, without executing the file:

```sh
python3 - /path/to/runHMI.sh <<'PY'
from pathlib import Path
import sys
import zlib

data = Path(sys.argv[1]).read_bytes()
print(f"bytes={len(data)} crc32={zlib.crc32(data) & 0xFFFFFFFF:08X}")
PY
```

- **CRC32** checks compatibility with the recovered algorithm. It does not authenticate content or establish its safety.
- **POSIX `cksum`** uses a different calculation; its output cannot be compared directly to `82D38C49`.
- **SHA256** distinguishes particular original and modified files. Equal CRC32 does not mean equal content or a suitable starting variant.
- **Permissions, interpreter and syntax** need separate checks: a correct CRC does not make a broken script work.

Changes to a monitored file preserve its supported original contract and are checked against the appropriate list result. SystemManager, verification policy and stored expected values are left unchanged. Rollback must restore the exact immediate parent file and its permissions, including supported pre-existing changes.

[Contents](README.md) · [Русский](../ru/HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)
