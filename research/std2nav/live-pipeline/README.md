# Historical single-requester AA fixture

These files preserve the synthetic AA-to-stock-Most experiment:

- `live_bridge.c`: one SAL requester, generation-checked isoTX submission and local drain correlation.
- `test_retirement_fault.c`: injected writer/clock/retirement failures against that fixture.
- `hwve_fixture.c`: explicitly substituted software video encoder boundary for the QNX experiment.

This is not the two-owner runtime arbiter. The original model run used synthetic phone callbacks, software VE and modeled INIC/AID. The observed 48 AA frames and three placeholders were captured with the earlier drain observer; that earlier transfer is not acceptance of the corrected observer in the complete pipeline. A later connection-epoch/mutex run delivered 620024 exact bytes with 48 AA frames and three placeholders; it still predates the final constructor cleanup revision and does not prove factory-map handover.

The code's dependency on the then-current `permanent_media`, focus/ring and TX APIs needs explicit reconciliation with today's `src/`. These legacy fixture sources are not built by the host runner or release builder. Reproduction of the whole QNX experiment also needs the original licensed local inputs and laboratory peripheral models. No original OEM or SDK files, generated headers, built libraries, images or private run scripts are included.

For reusable isolated modules, start with [arbiter](../arbiter), [isotx](../isotx), [local-drain](../local-drain) and [native-writer](../native-writer). The required adapter work is listed in [TODO.md](../TODO.md).
