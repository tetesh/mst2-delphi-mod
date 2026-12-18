# Diagnostic interposers

These source files record the earlier NAV graphics and SAL investigation:

- `nav_sal_observer.c`: observes selected stock SAL calls/events while forwarding to the original API.
- `screen_fault_observer.c`: records mapping/fault context to distinguish a missing MMIO mapping from a later graphics initialization failure.
- `screen_dlopen_trace.c`: records graphics library loading.

They target the laboratory QNX/ARM environment. They are not a Screen/SGX implementation, are not part of an installer, and have not been accepted as portable to other NAV firmware. Building or resolving symbols is not proof that the intended runtime event path executed. Preserve the exact pinned process/ABI when continuing the experiment. Consult [evidence](../EVIDENCE.md) and [remaining work](../TODO.md).
