#!/usr/bin/env python3
import struct, sys
path = sys.argv[1]
d = bytearray(open(path, 'rb').read())
e_phoff = struct.unpack_from('<I', d, 28)[0]
e_phnum = struct.unpack_from('<H', d, 44)[0]
e_phentsize = struct.unpack_from('<H', d, 42)[0]
# idempotent: skip if already has QNX note
for i in range(e_phnum):
    off = e_phoff + i * e_phentsize
    p_type, p_offset, _, _, p_filesz = struct.unpack_from('<IIIII', d, off)
    if p_type == 4 and p_filesz >= 20 and d[p_offset+12:p_offset+16] == b'QNX\x00':
        print('QNX note already present')
        sys.exit(0)
note = struct.pack('<III', 4, 8, 3) + b'QNX\x00' + struct.pack('<II', 0, 0x00100000)
note_off = (len(d) + 3) & ~3
d.extend(b'\0' * (note_off - len(d)))
d.extend(note)
phdr_end = e_phoff + e_phnum * e_phentsize
if phdr_end + 32 > 0x1000:
    sys.exit('no room for NOTE phdr')
for i in range(e_phnum):
    off = e_phoff + i * e_phentsize
    p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = struct.unpack_from('<IIIIIIII', d, off)
    if p_type == 6:
        struct.pack_into('<II', d, off + 16, p_filesz + 32, p_memsz + 32)
d[phdr_end:phdr_end + 32] = struct.pack('<IIIIIIII', 4, note_off, 0x100000, 0, len(note), len(note), 4, 4)
struct.pack_into('<H', d, 44, e_phnum + 1)
open(path, 'wb').write(d)
print('added QNX note at', hex(note_off))
