# Local Most drain observer

[The observer](most_drain_observer.c) reports when the exact MU0867 Most has
retired a known byte count for a quiesced producer. The launcher must check the
complete Most executable identity before loading it. Scalar ARM instruction
witnesses check the expected ABI sites. The monitor requires the same live
connection epoch and DMA-idle/TX-allowed state. Acknowledgment covers local
retirement within the allocation. Delivery and decoding by a physical AID
require separate evidence.

The [host runner](../run_host_tests.py) checks the ACK predicate and executes
the observer translation unit with fake TSAPIL delegates and read-only hardware
samples. It covers late requests during blocked reads, stale idle samples,
concurrent invalidation and connection-address reuse.

```sh
python3 -B research/std2nav/run_host_tests.py
```

From the repository root, cross-compile an ARMv7 shared object with the
[QNX compiler wrapper](../../../tools/qnx_cc.sh) and the configured ARM GCC.
The target process resolves imports when loading the object.

```sh
out=$(mktemp -d)
MST2_QNX_SYSROOT=/path/to/qnx6 tools/qnx_cc.sh \
  -std=gnu11 -Wall -Wextra -Werror -marm -mfloat-abi=soft -fPIC -O2 \
  -c research/std2nav/local-drain/most_drain_observer.c \
  -o "$out/most_drain_observer.o"
"${MST2_ARM_GCC:-arm-none-eabi-gcc}" -march=armv7-a -marm -mfloat-abi=soft \
  -nostdlib -shared -Wl,--hash-style=sysv "$out/most_drain_observer.o" \
  -o "$out/most-drain-observer.so"
```

The standalone predicate, schedule tests and cross-build can be reproduced
without running Most. The historical stand and its modeled INIC/D6 provide
separate evidence. See [the evidence summary](../EVIDENCE.md) for its limits.
