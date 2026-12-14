# MU0883 NAR to EU 17264 build inputs

Follow the [standard input checklist](../../docs/en/PROJECT-build-inputs.md) for
both AID geometries. This profile also requires the compass-enabled
`navsd-cold-early` retained from the NAR to EU compass candidate. Place an
authorized local copy at `inputs/compass/navsd-cold-early`. With
`--inputs-dir`, use the same path relative to that directory. With a custom
`--config`, set the top-level `compass_early_helper` key to the absolute
path of the file. The required SHA-256 is
`db3f91bd61198e7edb278b0e1b5ce626b95cf309d8969c27c4c781041b8ff4ad`.
The build verifies and copies these external bytes to
`/ffs/sbin/navsd-cold-early`. Keep the executable outside Git.

```sh
python3 -B tools/build_release.py --check-inputs \
  --profile delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264
```

The same profile builds the Java overlay with CompassInfo enabled. The EU
17263 profiles use a source-built early helper and disable CompassInfo.
The NAR build uses the same inputs for `aid-10` and `aid-12`.

The compass reads the vehicle heading services already available on the unit.
When heading services or data are unavailable, Java can still admit and
maintain the map after normal NavSD readiness. The prior vehicle check used
additional NAV libraries. Those libraries are outside this build and their
exact versions are unknown.
