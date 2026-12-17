"""Generate the selected Android Auto profile and cross-build the probe."""
import json
from functools import partial
import runpy
import struct

from aa_media_inputs import AA, COMMON, LAUNCHERS, MEDIA, RUNTIME, digest
from build_video import DEFAULT_VIDEO_BACKEND, AID10_480P_VIDEO_BACKEND, VIDEO_BACKEND_FLAGS


NATIVE = AA / 'probe/native'
AA_COMMON = AA / 'common'
INPUT = AA / 'input-source'
GUIDANCE = AA / 'guidance-native'
MODERN = AA / 'modern/native'
CONSTRUCTORS = (
    ('VIDEO_CTOR', 0x12165c, 'video_ctor_words'),
    ('INPUT_CTOR', 0x121ab0, 'input_ctor_words'),
    ('VIDEO_CODEC', 0x125b3c, 'video_codec_words'),
)
OWNERSHIP = (
    ('MAKE_REF', 0x125d64, 'make_ref_words'),
    ('BIND_VIDEO', 0x125b5c, 'bind_video_words'),
    ('COPY_KEYS', 0x12c06c, 'copy_keys_words'),
    ('VIDEO_WINDOW', 0x125b88, 'video_window_words'),
)
HELPERS = (
    ('SP_ASSIGN', 0x125cfc, 'sp_assign_words'),
    ('SP_PUTREF', 0x11c354, 'sp_putref_words'),
    ('SET_INSERT', 0x12c120, 'set_insert_words'),
)
CALLERS = (
    ('REGISTER_PRIMARY_VIDEO', 0x124e50, None),
    ('REGISTER_PRIMARY_INPUT', 0x12b958, None),
    ('TRANSPORT_START', 0x11ebb0, None),
)


def arm_words(file, address, count, expected_type):
    data = file.read_bytes()
    if (len(data) < 52 or data[:6] != b'\x7fELF\x01\x01' or address % 4 or
            struct.unpack_from('<HH', data, 16) != (expected_type, 40)):
        raise ValueError(f'Expected an ELF32 little-endian ARM input: {file}')
    phoff, = struct.unpack_from('<I', data, 28)
    phentsize, phnum = struct.unpack_from('<HH', data, 42)
    if phentsize != 32 or phoff + phentsize * phnum > len(data):
        raise ValueError(f'Invalid program headers: {file}')
    for index in range(phnum):
        kind, offset, vaddr, _, filesz, _, flags, _ = struct.unpack_from(
            '<8I', data, phoff + index * phentsize)
        if kind == 1 and flags & 1 and vaddr <= address <= vaddr + filesz - 4 * count:
            start = offset + address - vaddr
            if start + 4 * count <= len(data):
                return struct.unpack_from(f'<{count}I', data, start)
    raise ValueError(f'No executable file-backed mapping for {address:#x} in {file}')


def words(words_to_format):
    return ', '.join(f'{word:#010x}u' for word in words_to_format)


def write_pins(path, descriptors, windows, extras=(), define_count=False):
    lines = ['#define PIN_WORD_COUNT 8u'] if define_count else []
    for name, address, variable in descriptors:
        lines.append(f'#define {name}_ADDRESS {address:#x}u')
        lines.append(f'static const uint32_t {variable}[PIN_WORD_COUNT] = {{ {words(windows[name])} }};')
    path.write_text('\n'.join([*lines, *extras]) + '\n')


def generate_headers(out, oem, profile_dir, reference, toolchain, speed_limit_overlay=False):
    executable = oem / 'AndroidAuto'
    descriptors = (*CONSTRUCTORS, *OWNERSHIP, *HELPERS)
    extras = []
    if reference:
        descriptors += CALLERS
    else:
        libc = oem / 'libc.so.3'
        heap = words(arm_words(libc, 0x25688, 8, 3))
        allocate = words(arm_words(libc, 0x27ac4, 2, 3))
        extras = [f'static const uint32_t heap_words[PIN_WORD_COUNT] = {{ {heap} }};',
                  f'static const uint32_t allocator_words[2] = {{ {allocate} }};']
    windows = {name: arm_words(executable, address, 8, 2) for name, address, _ in descriptors}
    if reference:
        for name, address, _ in descriptors:
            if windows[name] != arm_words(reference, address, 8, 2):
                raise ValueError(f'AndroidAuto instruction window differs: {name} at {address:#x}')
    write_pins(out / 'instruction_pins.h', CONSTRUCTORS, windows, extras, define_count=True)
    write_pins(out / 'ownership_pins.h', OWNERSHIP, windows)
    write_pins(out / 'probe_pins.h', HELPERS, windows)
    if speed_limit_overlay:
        # Both stock images call the imported memcpy from the same primary
        # framebuffer routine. Validate the argument setup and the PLT slot
        # before admitting the assembly shim's caller-stack layout.
        primary = {
            'display_entry': (0x11d36c, (0xe92d4010, 0xe24dd028, 0xe59f4160, 0xe08f4004,
                                         0xe58d001c, 0xe58d1018, 0xe58d2014)),
            'display_copy': (0x11d480, (0xe59f306c, 0xe0843003, 0xe5933000, 0xe1a00003,
                                        0xe59d101c, 0xe59d2024, 0xebff9d29, 0xe59f3048)),
            'memcpy_plt': (0x104944, (0xe28fc600, 0xe28cca71, 0xe5bcf85c)),
        }
        for label, (address, expected) in primary.items():
            if arm_words(executable, address, len(expected), 2) != expected:
                raise ValueError(f'AndroidAuto primary frame anchor differs: {label} at {address:#x}')
        relocations = toolchain.run('readelf', '-Wr', executable)
        if not any(row.split()[:1] == ['001761a8'] and 'R_ARM_JUMP_SLOT' in row and
                   row.split()[-1] == 'memcpy' for row in relocations.splitlines()):
            raise ValueError('AndroidAuto primary frame copy import differs')
        pins = ['#define PRIMARY_COPY_RETURN 0x11d49c', '#define PRIMARY_COPY_SLOT 0x1761a8u']
        for label, (address, expected) in primary.items():
            pins.append(f'#define {label.upper()}_ADDRESS {address:#x}u')
            pins.append(f'static const uint32_t {label}_words[] = {{ {words(expected)} }};')
        (out / 'primary_speed_pins.h').write_text('\n'.join(pins) + '\n')
    (out / 'live_paths.h').write_text(
        f'#define AA_LIVE_CODEC_PATH {json.dumps(RUNTIME + "/aa-live-codec")}\n'
        f'#define AA_LIVE_TABLES_PATH {json.dumps(RUNTIME + "/ts-tables.bin")}\n')
    receiver = oem / 'libautoreceiver.so.1'
    recipe = runpy.run_path(str(profile_dir / 'receiver_profile.py'))
    recipe['generate'](out, receiver, arm_words, digest, partial(toolchain.run, 'readelf'))
    lines = ['#define AA17_PIN_WORDS 8u']
    for name in ('version_request', 'version_response', 'queue_unencrypted', 'controller_route',
                 'version_request_call', 'version_response_call'):
        if name in recipe['EXPORTS']:
            _, address = recipe['EXPORTS'][name]
        else:
            address, _, _ = recipe['CALLS'][name]
        content = words(arm_words(receiver, address, 8, 3))
        lines.append(f'static const uint32_t {name}_words[AA17_PIN_WORDS] = {{ {content} }};')
    (out / 'version_pins.h').write_text('\n'.join(lines) + '\n')


def build_probe(output, oem, profile_dir, reference, toolchain, video_backend=DEFAULT_VIDEO_BACKEND,
                *, speed_limit_overlay=False, without_speed_limit=False,
                experimental_aa_cluster_turn_card=False):
    out = output / 'probe-build'
    out.mkdir()
    generate_headers(out, oem, profile_dir, reference, toolchain, speed_limit_overlay=speed_limit_overlay)
    paths = out / 'live_paths.h'
    flags = ['-marm', '-mcpu=cortex-a8', '-mfloat-abi=soft', '-mno-unaligned-access',
             '-fshort-enums', '-fPIC', '-Os', '-Wall', '-Wextra', '-Werror', '-nostdlib',
             '-ffreestanding', '-fstack-usage', '-include', paths]
    profile_flags = ['-DAA_COMPANION_FEATURES=3', '-DAA_PROTOCOL_EXPERIMENTAL=1',
                     *VIDEO_BACKEND_FLAGS[video_backend],
                     '-I', out, '-I', NATIVE, '-I', AA_COMMON, '-I', COMMON, '-I', GUIDANCE, '-I', MODERN,
                     '-I', LAUNCHERS, '-DAA_OEM_PROFILE=1', '-I', MEDIA]
    # Compatibility CLI switch retained for older build recipes. Runtime
    # settings now select the offered capability on either AID video profile.
    if experimental_aa_cluster_turn_card:
        profile_flags += ['-DAA_CLUSTER_TURN_CARD=1']
    c_sources = [NATIVE / name for name in ('probe.c', 'discovery.c', 'marshal.c', 'callback.c', 'session.c')]
    c_sources += [LAUNCHERS / 'sha256.c', NATIVE / 'lc.c', INPUT / 'live_source.c',
                  INPUT / 'r14_source_core.c', COMMON / 'bounded_ring.c']
    qnx_sources = [AA_COMMON / 'ring_posix.c', INPUT / 'wake_qnx.c', INPUT / 'r14_direct.c',
                   NATIVE / 'receiver_identity.c', MODERN / 'version_request.c', MODERN / 'nav_route.c',
                   NATIVE / 'companion_hooks.c', GUIDANCE / 'companion_guidance.c',
                   GUIDANCE / 'start_channel.c', GUIDANCE / 'guidance_transport.c',
                   MEDIA / 'companion_media.c', MEDIA / 'art_consumer.c']
    if speed_limit_overlay:
        profile_flags += ['-DAID10_SPEED_LIMIT=1', '-I', INPUT]
        qnx_sources += [NATIVE / 'primary_speed_capture.c', AA.parent / 'video/speed-limit/speed_limit.c']
    if without_speed_limit:
        profile_flags += ['-DAID10_SPEED_LIMIT_CONTROL=1']
    objects = []
    for source in qnx_sources:
        obj = out / (source.stem + '.o')
        media_flags = ['-DCOMPANION_QNX_ARM'] if source.parent == MEDIA else []
        toolchain.qnx('-std=gnu11', '-Os', '-Wall', '-Wextra', '-Werror', '-fPIC', '-ffreestanding',
                      '-fstack-usage', '-fshort-enums', '-include', paths, *profile_flags, *media_flags,
                      '-c', source, '-o', obj, cwd=out)
        objects.append(obj)
    for name in ('owner', 'probe_input_callback'):
        obj = out / (name + '.o')
        toolchain.run('g++', *flags, '-std=c++17', '-fno-exceptions', '-fno-rtti',
                      '-fno-sized-deallocation', '-I', NATIVE, '-I', INPUT,
                      '-c', NATIVE / (name + '.cc'), '-o', obj, cwd=out)
        objects.append(obj)
    scope = out / 'companion_media_scope.o'
    toolchain.run('g++', *flags, '-fexceptions', '-nostdinc', '-isystem', toolchain.compiler_include,
                  '-isystem', toolchain.sdk / 'usr/include', '-D__QNXNTO__', '-D__QNX__', '-D__ARM__',
                  '-D__LITTLEENDIAN__', '-D_QNX_SOURCE', '-std=c++17',
                  '-c', NATIVE / 'companion_media_scope.cc', '-o', scope, cwd=out)
    objects.append(scope)
    library = out / 'libaa-second-probe.so'
    toolchain.run('gcc', *flags, '-std=c11', *profile_flags, '-I', out, '-I', NATIVE, '-I', INPUT,
                  '-shared', '-Wl,--fatal-warnings', '-Wl,--hash-style=sysv', '-Wl,-soname,' + library.name,
                  *c_sources, *objects, '-L' + str(toolchain.libs), '-Wl,-rpath-link,' + str(toolchain.libs),
                  '-l:libcpp.so.4', '-lgcc', '-o', library, cwd=out)
    toolchain.elf(library)
    return library
