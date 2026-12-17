# MU0883 NAR to EU 17264 build inputs

Follow the [standard input checklist](../../docs/en/PROJECT-build-inputs.md) for
both AID geometries. This profile also requires the compass-enabled
`navsd-cold-early` binary bootstrap input. Place an
authorized local copy at `inputs/compass/navsd-cold-early`. With
`--inputs-dir`, use the same path relative to that directory. With a custom
`--config`, set the top-level `compass_early_helper` key to the absolute
path of the file. The required SHA-256 is
`db3f91bd61198e7edb278b0e1b5ce626b95cf309d8969c27c4c781041b8ff4ad`.
The build verifies these immutable external bytes. For a CarPlay-enabled
build, it deterministically derives the installed helper by retargeting the
obsolete 800-wide procman digest slot to the exact prepared CarPlay startup
file. The published 1024-wide startup digest stays accepted. Only a digest
and its three-character diagnostic label change: all executable sections,
layout and compass code remain identical. The derived SHA-256 is
`6ee542ef02941f401b2a6a1ea92366b09ee4a355a4c4f88de55823eb7e20fb04`.
The original remains pinned to the input hash above. SystemManager size/CRC
checks are unchanged. The obsolete factory 800-wide startup variant is not
an accepted startup for this CarPlay build. Keep the executable outside Git.

The same profile builds the Java overlay with CompassInfo enabled. The EU
17263 profiles use a source-built early helper and disable CompassInfo.
The NAR build uses the same inputs for `aid-10` and `aid-12`.

The compass reads the vehicle heading services already available on the unit.
When heading services or data are unavailable, Java can still admit and
maintain the map after normal NavSD readiness. The prior vehicle check used
additional NAV libraries. Those libraries are outside this build and their
exact versions are unknown.

## Obtain the pinned bootstrap input

The accepted input is available in the published [v0.0.7 SD archive](https://github.com/tetesh/mst2-delphi-mod/releases/download/v0.0.7/mst2-delphi-mod-0.0.7.zip). Its archive SHA-256 is `a0dbd30b37575a59af96e9bdc16532a77234d134e3b4f22c49903f532e9066eb`. After obtaining that archive locally, run this from the source checkout, replacing `/path/to/` with its local location:

```sh
python3 -B - "/path/to/mst2-delphi-mod-0.0.7.zip" <<'PYTHON'
import hashlib
import pathlib
import sys
import zipfile

archive = pathlib.Path(sys.argv[1])
if hashlib.sha256(archive.read_bytes()).hexdigest() != \
        "a0dbd30b37575a59af96e9bdc16532a77234d134e3b4f22c49903f532e9066eb":
    raise SystemExit("Unexpected v0.0.7 archive SHA-256")
member = ("mst2-delphi-mod-0.0.7/profiles/"
          "delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/"
          "payload/ffs/sbin/navsd-cold-early")
with zipfile.ZipFile(archive) as package:
    data = package.read(member)
if hashlib.sha256(data).hexdigest() != \
        "db3f91bd61198e7edb278b0e1b5ce626b95cf309d8969c27c4c781041b8ff4ad":
    raise SystemExit("Unexpected compass helper SHA-256")
destination = pathlib.Path("inputs/compass/navsd-cold-early")
destination.parent.mkdir(parents=True, exist_ok=True)
destination.write_bytes(data)
print(destination)
PYTHON
```

This is the original pinned build input, not the derived helper installed by a CarPlay-enabled 1.0.1 package. Do not feed the latter back into the build. The current NAR recipe verifies and transforms this external binary; it does not compile the complete compass helper from source. Rebuilding the other components or reproducing the archive must not be described as a source-only rebuild of this input. The [input checklist](../../docs/en/PROJECT-build-inputs.md) also documents the prepared OEM-derived VIP byte arrays that do not yet have a public factory-image-to-header generator.

After preparing this file and the other documented inputs, run:

```sh
python3 -B tools/build_release.py --check-inputs --experimental-carplay111 \
  --profile delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264
```
