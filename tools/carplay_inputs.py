"""Verified factory inputs for the Delphi CarPlay and iAP2 build recipes."""

from hashlib import sha256
from pathlib import Path

from aa_media_inputs import PROJECT, checked


DEFAULT_PROFILE = 'delphi-mst2-eu-vw-p0879d-std2plus-variant-17263'
CARPLAY_PROFILES = {
    DEFAULT_PROFILE: '0879',
    'delphi-mst2-eu-vw-p0883d-std2plus-variant-17263': '0883',
    'delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264': '0883',
}
VIDEO_PROFILES = {
    'aid-10': (),
    'aid-12': ('-DAID_VIDEO_800X480=1',),
}

# Factory EXTBIN_APPS for MU0879 and MU0883 carries identical copies of
# these files. The existing native guards therefore cover both revisions.
SHARED_OEM_SHA = {
    'libAirPlay.so': 'ff1f00e43394c451c8578e4f7e237d0a58ebe9916a8d7b3e25e6132ff8392791',
    'libAirPlaySupport.so': '464877138ba69efe1e4c0818bcdf508717a8c07d5b8d022abad2d094f0acea82',
    'ipod-drvr-iap2.so': '2cc1439bd71d3a394291915a8c324d87ce34e985b9be69237ed6905e64394425',
    'mm-ipod': '9df103a24635cdf3a81bcb975861532b2ac8875ffeab75b814e059400d7e6b70',
    'iap2.cfg': '8d881170f61f520d92108c75df5d07ffe494255716fd899efb7ec7c6c0b4af26',
    'libiap2client.so.1': '3cf892cb02a36176c3c8fcd4a32df94bdbdcbffd98b786ccefc06dacb1d74bfb',
    'MHConfig.cfg': '0bc955fec2a98a88a1745733c7beff7f5259d47dd70af4757be80c8b5ccdcf2e',
}

# These executables differ only in the build date and time in .rodata.
# Keep their original identities explicit when verifying prepared inputs.
PROFILE_OEM_SHA = {
    '0879': {
        'CarPlay': '0bbc2227e5e8850967c033655a6492792886b9d9075e8409244ae44cf054843f',
        'CarPlayServices': 'e347ef9379c4910dc9e68cc95d7548734cc1710949d5e8425d94ac9b36088e1f',
        'MediaHandler': 'cc0782b0cc16d94d29329ec91761b7863e4e1dff12076743a65aec4d286b0ff2',
    },
    '0883': {
        'CarPlay': 'cb4ada1fcd6b81363a486a131d16886e7c78184a546dfac7c947e2aa2843198d',
        'CarPlayServices': '3108b04e0c4a5ec7fa10ee4d5f4cce0d0ab456e57965e9866eb5964054aee516',
        'MediaHandler': '71c0a11719ebee0d357155e890ebed48377d0905a9bcc85cd6eec167f79422df',
    },
}

# Derive this configuration from the user's verified factory input rather
# than carrying an OEM configuration file in the project source tree.
IAP2_CONFIG_SHA = 'd4496035ea7b6ade3a7992c90053ccd5bd785f17db12f1d895767eebff9c830c'


def add_profile_arguments(parser):
    parser.add_argument('--profile', choices=CARPLAY_PROFILES, default=DEFAULT_PROFILE)
    parser.add_argument('--video-profile', choices=VIDEO_PROFILES, default='aid-10')
    parser.add_argument('--oem-dir', type=Path, help='directory of exact factory CarPlay and iAP2 files')


def iap2_config_bytes(profile_inputs):
    source = Path(profile_inputs['verified_oem']['iap2.cfg']['path'])
    data = source.read_bytes()
    if sha256(data).hexdigest() != SHARED_OEM_SHA['iap2.cfg']:
        raise ValueError(f'{source}: factory iAP2 configuration changed after verification')
    before, after = b'[nowplaying]\nenable=no\n', b'[nowplaying]\nenable=yes\n'
    if data.count(before) != 1:
        raise ValueError('unexpected factory NowPlaying configuration shape')
    result = data.replace(before, after)
    if sha256(result).hexdigest() != IAP2_CONFIG_SHA:
        raise ValueError('derived iAP2 configuration does not match the verified output')
    return result


def verify_profile_inputs(args):
    mu = CARPLAY_PROFILES[args.profile]
    pins = {**SHARED_OEM_SHA, **PROFILE_OEM_SHA[mu]}
    directory = args.oem_dir.resolve() if args.oem_dir else None
    if directory is None:
        raise ValueError(f'{args.profile} requires --oem-dir with the exact MU{mu} factory inputs')
    return {
        'profile_id': args.profile,
        'mu_version': mu,
        'video_profile': args.video_profile,
        'factory_sha256': pins,
        'verified_oem': {name: checked(directory / name, digest) for name, digest in pins.items()}
        if directory is not None else {},
    }
