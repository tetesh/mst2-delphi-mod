# Generation-checked isoTX writer

`most0867_isotx` writes complete 188-byte MPEG-TS packets to the stock TransportServer endpoint. A caller-supplied current grant is required before and after open and before each submission. It handles zero-byte/retryable writes, rejects partial/framing failures, and quarantines an uncertain close.

The grant must be established by the runtime owner/controller. Opening the endpoint, accepting a write and successfully closing its FD do not prove MOST allocation, consumer drain, DMA completion or AID delivery. Keep the allocation until independent completion and cleanup checks finish.

`test_isotx.c` exercises the adapter with mocked syscalls. The [host runner](../run_host_tests.py) installs those mocks after parsing libc headers, including fortified glibc declarations.
