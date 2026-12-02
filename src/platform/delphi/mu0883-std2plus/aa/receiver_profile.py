"""Exact MU0883 OEM Android Auto binding profile evaluated by the DSO builder."""
import re
import struct

RECEIVER_SHA = '55af83697d2eaefb076c3c4091b7c3a2f4ea0b2af0c9c12cef01f32969fb4333'
RECEIVER_SIZE = 1621766
EXPORTS = {'version_request': ('_ZN10Controller18sendVersionRequestEv', 479540), 'version_response': ('_ZN10Controller21handleVersionResponseEPvj', 479428), 'queue_unencrypted': ('_ZN13MessageRouter24queueOutgoingUnencryptedEhPvj', 522444), 'controller_route': ('_ZN10Controller12routeMessageEhtRK10shared_ptrI8IoBufferE', 484380), 'nav_route': ('_ZN24NavigationStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE', 526184), 'nav_start': ('_ZN24NavigationStatusEndpoint5startEv', 524196), 'media_route': ('_ZN27MediaPlaybackStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE', 517068), 'media_status': ('_ZN27MediaPlaybackStatusEndpoint25handleMediaPlaybackStatusERK19MediaPlaybackStatus', 515968), 'media_metadata': ('_ZN27MediaPlaybackStatusEndpoint27handleMediaPlaybackMetadataERK21MediaPlaybackMetadata', 514216), 'gal_start': ('_ZN11GalReceiver5startEv', 487908), 'register': ('_ZN11GalReceiver15registerServiceEP20ProtocolEndpointBase', 487712), 'shutdown': ('_ZN11GalReceiver8shutdownEv', 487856), 'transport_start': ('_ZN9Transport5startEv', 579016), 'thread_join': ('_ZN6Thread4joinEv', 577956), 'transport_wait': ('_ZN9Transport11waitForExitEv', 578660), 'video_data': ('_ZN9VideoSink19handleDataAvailableEyRK10shared_ptrI8IoBufferEj', 580436), 'marshal': ('_ZN13MessageRouter13marshallProtoEtRKN6google8protobuf11MessageLiteEP8IoBuffer', 522100), 'queue': ('_ZN13MessageRouter13queueOutgoingEhPvj', 522060), 'channel_open': ('_ZN20ProtocolEndpointBase15onChannelOpenedEh', 534952), 'channel_close': ('_ZN20ProtocolEndpointBase15onChannelClosedEh', 534980), 'video_setup': ('_ZN9VideoSink11handleSetupEi', 581032), 'video_codec': ('_ZN9VideoSink17handleCodecConfigEPvj', 580528), 'video_play': ('_ZN9VideoSink13playbackStartEi', 580680), 'video_media': ('_ZN9VideoSink24handleMediaConfigurationEi', 580652), 'video_focus': ('_ZN9VideoSink13setVideoFocusEib', 580804), 'video_config': ('_ZN9VideoSink25addSupportedConfigurationEiiiiiii', 581864), 'video_drop': ('_ZN10shared_ptrI19IVideoSinkCallbacksED1Ev', 582492), 'video_destroy': ('_ZN9VideoSinkD1Ev', 585856), 'input_destroy': ('_ZN11InputSourceD1Ev', 501124), 'ack_frames': ('_ZN13MediaSinkBase9ackFramesEij', 518084)}
VTABLES = {'controller': ('_ZTV10Controller', 1139024, 1139052, 'controller_route'), 'nav': ('_ZTV24NavigationStatusEndpoint', 1139456, 1139484, 'nav_route'), 'media': ('_ZTV27MediaPlaybackStatusEndpoint', 1139312, 1139340, 'media_route')}
CALLS = {'version_request_call': (479644, 'queue_unencrypted', 1155612), 'version_response_call': (484532, 'version_response', 1153200)}


def generate(out, receiver, arm_words, sha, readelf):
    if receiver.stat().st_size != RECEIVER_SIZE or sha(receiver) != RECEIVER_SHA:
        raise ValueError('OEM receiver file identity differs from profile')
    symbol_lines = readelf('--dyn-syms', '-W', receiver).splitlines()
    symbols = {fields[7]: (int(fields[1], 16), int(fields[2]), fields[3])
               for line in symbol_lines if len(fields := line.split()) == 8
               and fields[0].rstrip(':').isdigit() and fields[6] != 'UND'}
    relocation_lines = readelf('-Wr', receiver).splitlines()
    relocations = {int(fields[0], 16): (fields[2], fields[4])
                   for line in relocation_lines if len(fields := line.split()) >= 5
                   and re.fullmatch('[0-9a-f]{8}', fields[0]) and fields[2].startswith('R_ARM_')}
    contents = receiver.read_bytes()
    phoff, = struct.unpack_from('<I', contents, 28)
    phsize, phcount = struct.unpack_from('<HH', contents, 42)
    load_segments = [
        fields for index in range(phcount)
        if (fields := struct.unpack_from('<8I', contents, phoff + index * phsize))[0] == 1
    ]

    def writable_word(address):
        for _, off, va, _, filesz, _, flags, _ in load_segments:
            if flags & 2 and va <= address <= va + filesz - 4:
                return struct.unpack_from('<I', contents, off + address - va)[0]
        raise ValueError(f'no writable file-backed OEM mapping at {address:#x}')

    def words(address, count):
        return ', '.join(f'{word:#010x}u' for word in arm_words(receiver, address, count, 3))

    def require(condition, name):
        if not condition:
            raise ValueError(f'OEM profile mismatch at {name}')

    sizes = {}
    mapped_end = max(segment[2] + segment[5] for segment in load_segments)
    definitions = ['#ifndef AA_GENERATED_OEM_PINS_H', '#define AA_GENERATED_OEM_PINS_H',
                   f'#define RECEIVER_HASH "{RECEIVER_SHA}"', f'#define RECEIVER_SIZE {RECEIVER_SIZE}u',
                   f'#define RECEIVER_MAPPED_END {mapped_end:#x}u',
                   '#define OEM_ROUTE_VTABLE_SLOT 7u']
    for key, (symbol, address) in EXPORTS.items():
        va, size, kind = symbols[symbol]
        require(va == address and size > 0 and size % 4 == 0 and kind == 'FUNC', symbol)
        sizes[key] = min(8, size // 4)
        definitions.append(f'#define OEM_{key.upper()} {address:#x}u')
    for key, (symbol, address, slot, route) in VTABLES.items():
        va, size, kind = symbols[symbol]
        require((va, slot, kind) == (address, address + 7 * 4, 'OBJECT') and size >= 32, symbol)
        require(relocations[slot] == ('R_ARM_ABS32', EXPORTS[route][0]), key)
        require(writable_word(slot) == 0, key)
        definitions.append(f'#define OEM_{key.upper()}_VTABLE {address:#x}u')
    for key, (address, imp, slot) in CALLS.items():
        require(relocations[slot] == ('R_ARM_JUMP_SLOT', EXPORTS[imp][0]), key)
        writable_word(slot)
        insn, = arm_words(receiver, address, 1, 3)
        require(insn >> 24 == 0xeb, key)
        disp = insn & 0xffffff
        target = address + 8 + 4 * (disp - (1 << 24) if disp & (1 << 23) else disp)
        load_plt = writable_word(slot)
        # Linker's ARM PLT has an ADD/ADD/LDR pc sequence. Decode its
        # rotated immediates and confirm the BL's GOT destination.
        add1, add2, ldr = arm_words(receiver, target, 3, 3)
        require(add1 & 0xfffff000 == 0xe28fc000 and add2 & 0xfffff000 == 0xe28cc000 and
                ldr & 0xfffff000 == 0xe5bcf000, key)
        def rotate(ins):
            imm, n = ins & 255, (ins >> 7) & 30
            return ((imm >> n) | (imm << (32 - n))) & 0xffffffff
        require(target + 8 + rotate(add1) + rotate(add2) + (ldr & 0xfff) == slot, key)
        definitions.extend((f'#define OEM_{key.upper()} {address:#x}u',
                            f'#define OEM_{key.upper()}ER {address + 4:#x}u',
                            f'#define OEM_{imp.upper()}_SLOT {slot:#x}u',
                            f'#define OEM_{imp.upper()}_LAZY {load_plt:#x}u'))
    definitions.extend(('#endif', ''))
    pins = out / 'oem_pins.h'
    pins.write_text('\n'.join(definitions))
    checks = out / 'oem_checks.inc'
    checks.write_text('static const struct oem_text_pin oem_text_pins[] = {\n' +
                      ''.join(f'    {{ "{symbol}", {address:#x}u, {sizes[key]}u, {{ {words(address, sizes[key])} }} }},\n'
                              for key, (symbol, address) in EXPORTS.items()) +
                      ''.join(f'    {{ NULL, {address:#x}u, 8u, {{ {words(address, 8)} }} }},\n'
                              for address, _, _ in CALLS.values()) + '};\n')
    return pins, checks
