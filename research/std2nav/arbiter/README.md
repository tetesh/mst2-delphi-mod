# Video lease arbiter

[The C99 core](arbiter.c) models ownership decisions for the research model
of an original NavigationServer and Android Auto sharing a single video
allocation. The controller must serialize calls and perform the returned
actions. The core uses no I/O or clock and grants no ownership from an ACK
alone. The caller supplies verified process epochs, correlates receipts with
operation tokens, and establishes the lower-layer allocation and release.

The [host runner](../run_host_tests.py) exercises cold startup and reattach,
orderings of cancellation and ownership change, stale tokens, writer close,
local drain and timeout with fixture evidence. Run it from the repository root.

```sh
python3 -B research/std2nav/run_host_tests.py
```

Cross-compile the ARMv7 object using the repository's [QNX compiler
wrapper](../../../tools/qnx_cc.sh) and a locally prepared QNX 6.5 sysroot.

```sh
MST2_QNX_SYSROOT=/path/to/qnx6 \
  research/std2nav/arbiter/build-qnx.sh /tmp/arbiter-qnx.o
```

Host execution and a QNX-target object build cover the isolated core. The
controller and evidence producers for an executed Native→AA→Native handoff
remain outside this module.
