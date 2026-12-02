"""Exact MU0879 OEM Android Auto binding profile evaluated by the DSO builder."""
import re
import struct

RECEIVER_SHA = 'e14aa58d7867955d968d291fd43b941223fb5072ca7184d8885ef40f2323c92d'
RECEIVER_SIZE = 1621327
# Exported functions in the OEM GAL. Text checks cover the bindings used by
# guidance, the version handshake, media, and the existing video callbacks.
EXPORTS = {
    'version_request': ('_ZN10Controller18sendVersionRequestEv', 0x74fc0),
    'version_response': ('_ZN10Controller21handleVersionResponseEPvj', 0x74f50),
    'queue_unencrypted': ('_ZN13MessageRouter24queueOutgoingUnencryptedEhPvj', 0x7f758),
    'controller_route': ('_ZN10Controller12routeMessageEhtRK10shared_ptrI8IoBufferE', 0x762a8),
    'nav_route': ('_ZN24NavigationStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE', 0x805f4),
    'nav_start': ('_ZN24NavigationStatusEndpoint5startEv', 0x7fe30),
    'media_route': ('_ZN27MediaPlaybackStatusEndpoint12routeMessageEhtRK10shared_ptrI8IoBufferE', 0x7e258),
    'media_status': ('_ZN27MediaPlaybackStatusEndpoint25handleMediaPlaybackStatusERK19MediaPlaybackStatus', 0x7de0c),
    'media_metadata': ('_ZN27MediaPlaybackStatusEndpoint27handleMediaPlaybackMetadataERK21MediaPlaybackMetadata', 0x7d734),
    'gal_start': ('_ZN11GalReceiver5startEv', 0x77070),
    'register': ('_ZN11GalReceiver15registerServiceEP20ProtocolEndpointBase', 0x76fac),
    'shutdown': ('_ZN11GalReceiver8shutdownEv', 0x7703c),
    'transport_start': ('_ZN9Transport5startEv', 0x8d454),
    'thread_join': ('_ZN6Thread4joinEv', 0x8d030),
    'transport_wait': ('_ZN9Transport11waitForExitEv', 0x8d2f0),
    'video_data': ('_ZN9VideoSink19handleDataAvailableEyRK10shared_ptrI8IoBufferEj', 0x8d9e0),
    'marshal': ('_ZN13MessageRouter13marshallProtoEtRKN6google8protobuf11MessageLiteEP8IoBuffer', 0x7f600),
    'queue': ('_ZN13MessageRouter13queueOutgoingEhPvj', 0x7f5d8),
    'channel_open': ('_ZN20ProtocolEndpointBase15onChannelOpenedEh', 0x82834),
    'channel_close': ('_ZN20ProtocolEndpointBase15onChannelClosedEh', 0x82850),
    'video_setup': ('_ZN9VideoSink11handleSetupEi', 0x8dc34),
    'video_codec': ('_ZN9VideoSink17handleCodecConfigEPvj', 0x8da3c),
    'video_play': ('_ZN9VideoSink13playbackStartEi', 0x8dad4),
    'video_media': ('_ZN9VideoSink24handleMediaConfigurationEi', 0x8dab8),
    'video_focus': ('_ZN9VideoSink13setVideoFocusEib', 0x8db50),
    'video_config': ('_ZN9VideoSink25addSupportedConfigurationEiiiiiii', 0x8df74),
    'video_drop': ('_ZN10shared_ptrI19IVideoSinkCallbacksED1Ev', 0x8e1e8),
    'video_destroy': ('_ZN9VideoSinkD1Ev', 0x8ef0c),
    'input_destroy': ('_ZN11InputSourceD1Ev', 0x7a410),
    'ack_frames': ('_ZN13MediaSinkBase9ackFramesEij', 0x7e650),
}
VTABLES = {
    'controller': ('_ZTV10Controller', 0x116fb8, 0x116fd4, 'controller_route'),
    'nav': ('_ZTV24NavigationStatusEndpoint', 0x117168, 0x117184, 'nav_route'),
    'media': ('_ZTV27MediaPlaybackStatusEndpoint', 0x1170d8, 0x1170f4, 'media_route'),
}
# Each BL instruction below points to its corresponding import PLT entry.
CALLS = {
    'version_request_call': (0x75028, 'queue_unencrypted', 0x11b080),
    'version_response_call': (0x76340, 'version_response', 0x11a718),
}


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

    def writable_word(address):
        phoff, = struct.unpack_from('<I', contents, 28)
        phsize, phcount = struct.unpack_from('<HH', contents, 42)
        for index in range(phcount):
            kind, off, va, _, filesz, _, flags, _ = struct.unpack_from(
                '<8I', contents, phoff + index * phsize)
            if kind == 1 and flags & 2 and va <= address <= va + filesz - 4:
                return struct.unpack_from('<I', contents, off + address - va)[0]
        raise ValueError(f'no writable file-backed OEM mapping at {address:#x}')

    def words(address, count):
        return ', '.join(f'{word:#010x}u' for word in arm_words(receiver, address, count, 3))

    def require(condition, name):
        if not condition:
            raise ValueError(f'OEM profile mismatch at {name}')

    sizes = {}
    definitions = ['#ifndef AA_GENERATED_OEM_PINS_H', '#define AA_GENERATED_OEM_PINS_H',
                   f'#define RECEIVER_HASH "{RECEIVER_SHA}"', f'#define RECEIVER_SIZE {RECEIVER_SIZE}u',
                   '#define RECEIVER_MAPPED_END 0x11c780u',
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
