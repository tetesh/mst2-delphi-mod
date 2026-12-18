# Native writer observation

[The observer](native_writer_observer.c) forwards calls and publishes accepted
byte counts for a known original NavigationServer write descriptor. The caller
must verify the exact executable, observe the right PID and generation, and
correlate a bounded byte delta. The scalar ARM instruction witnesses in
[the classifier](native_writer_state.c) check the observed `open`, `write`, and
`close` return sites. The [ARM shim](fcntl_arm.S) forwards the original
variadic arguments without interpreting them. Ambiguous observation makes a
sample ineligible for a close certificate.

Run the [host fixtures](../run_host_tests.py) from the repository root. They
cover caller attribution, incomplete writes, wraparound, descriptor reuse,
failed closes and a concurrent writer and closer.

```sh
python3 -B research/std2nav/run_host_tests.py
```

Cross-compile the observer and optional QNX smoke fixture using a locally
prepared QNX 6.5 sysroot. The output directory holds all generated files.

```sh
MST2_QNX_SYSROOT=/path/to/qnx6 \
  research/std2nav/native-writer/build.sh /tmp/std2nav-native --smoke
```

The [smoke runner](run_qnx_smoke.py) requires a separately prepared QNX
transport stand with `argv.json`, `stand/hmi-seed/aa-cap/TransportServer`, its
comparison client and fixture stream. It copies the prepared stand to a new
output directory and checks for the recorded smoke milestones. Set
`--recorded-baseline` to the original absolute path in `argv.json` if the
stand was relocated. Other paths in `argv.json` must remain valid locally.

```sh
python3 -B research/std2nav/native-writer/run_qnx_smoke.py \
  --baseline /path/to/transport-stand \
  --artifact-dir /tmp/std2nav-native \
  --output /tmp/std2nav-native-smoke
```

The original recorded QNX smoke used ordinary file operations and an
unattributed synthetic transport producer. Physical NavigationServer map
writes and end-to-end video handoff remain unverified. A valid writer close
observation is only one part of a lease release. The local drain must be
established independently.

The optional stand runner requires a symlink-free materialized baseline. It rejects links before copying or launching, so later writes cannot follow a copied absolute link into the original/shared stand. Its explicit local inputs are not included in this branch.
