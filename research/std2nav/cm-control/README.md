# Peripheral control models

`inic_scm` models the socket/connection allocation subset used by the earlier INIC bench. `aid_mcm` models selected AID control replies. The tests use deliberately constructed inputs and explicit allocation/link state.

These are software peripheral models, not code running on an INIC or AID. Their positive replies are not vehicle observations. They can support deterministic tests of the existing NAV control path when the substituted boundary is identified. See [evidence](../EVIDENCE.md).

The [host runner](../run_host_tests.py) builds and exercises both models without an SDK or OEM binary.
