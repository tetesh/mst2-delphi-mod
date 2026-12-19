# STD2Nav research: MU0867 and the factory AID video path

This branch publishes project-authored experimental sources and a record of earlier bench work. **There is no installable STD2Nav profile or SD package here.** The supported release profiles remain STD2Plus. The sources are a starting point for completing NAV integration, not evidence that the released package works on a NAV head unit.

Base: main commit `6be26adeabd45f405db2776c311ee13123050dbc` (1.0.2).
Target studied: Delphi `MST2_EU_VW_P0867D`, STD2Nav, factory Variant `17268`.
The vehicle in [issue #7](https://github.com/tetesh/mst2-delphi-mod/issues/7) displays its factory map on AID `2G0920790`. That is factory-video evidence, not a physical test of this research.
The P0891D unit and AID in [issue #17](https://github.com/tetesh/mst2-delphi-mod/issues/17) are a separate combination.

[Remaining work](TODO.md) · [Historical evidence and limits](EVIDENCE.md) · [Source provenance](PROVENANCE.md) · [Русский](README.ru.md)

## Start here

Follow the [setup and build guide](SETUP.md). The common entry point is:

```sh
python3 -B research/std2nav/dev.py test
python3 -B research/std2nav/dev.py prepare --sdk /path/to/qnx6
python3 -B research/std2nav/dev.py build
```

Host tests need no external inputs. ARM/QNX module builds need the local SDK and ARM GCC. An optional local firmware archive is prepared with `prepare --firmware /path/to/MST2_EU_VW_P0867D.7z`; it supplies pinned native-analysis inputs and is not required for module compilation. [Check requirements and expected outputs](SETUP.md).

## Sources

| Directory | Purpose | Current boundary |
| --- | --- | --- |
| [adapter](adapter) | Extract stock timeline events and replay Native writer/Most retirement against the arbiter | Separate host checks using public message formats and synthetic certificates. No live control |
| [arbiter](arbiter) | Serialized ownership state machine, operation/lease tokens, Native priority and quarantine | Host-testable core; not connected to the stock proxy or producers |
| [isotx](isotx) | Generation-checked TransportServer writer and mocked syscall tests | Requires an independently established grant; close is not proof of DMA drain |
| [local-drain](local-drain) | Corrected Most drain observer, snapshot and concurrency tests | Pinned process/ABI; local drain does not establish ownership |
| [native-writer](native-writer) | Native producer attribution, accepted-byte accounting and ARM forwarding shim | Observations are certificates to validate, not permission to transmit |
| [cm-control](cm-control) | Small INIC SCM and AID MCM peripheral models with tests | Explicit bench substitutes; not physical-device implementations |
| [observers](observers) | SAL and Screen diagnostic interposers | Target-specific research tools; no complete SGX emulation |
| [live-pipeline](live-pipeline) | Historical single-requester AA-to-stock-Most fixture and failure scenario | QNX experiment, not a completed dual-source runtime or current release builder |

The existing release video transport, MPEG-TS, AA second-display implementation and diagnostics remain under `src/`. No NAV entry is added to `profiles/`, and the STD2Plus startup/ownership guards remain in place.

## Host checks

From the repository root, with Python 3 and a C compiler:

```sh
python3 -B research/std2nav/run_host_tests.py
python3 -B tools/check_source_tree.py
```

The runner uses temporary output directories, strict warnings and AddressSanitizer/UndefinedBehaviorSanitizer. It exercises software state machines, protocol models and mocked boundaries. It does not open a real MOST endpoint, load a QNX program on the host or simulate a complete vehicle.

Linux/GCC and macOS/Clang results must be recorded separately. See the branch's GitHub Actions run for Linux results. Optional QNX compilation needs locally prepared SDK inputs: [build inputs](../../docs/en/PROJECT-build-inputs.md) and [component notes](native-writer). Neither an object build nor host tests establish QNX runtime integration.

## Continue from the existing result

The earlier MU0867 work already demonstrated the AA second channel, original stock video allocation and synthetic AA bytes through the original Most process in a QNX model. The real factory map could not be brought up because the Screen/SGX hardware path was not emulated. Repeating the initial second-display or TransportServer investigation is not the next milestone.

Complete the adapters around the preserved ownership core and collect the missing observations on a matching NAV unit. The decisive integration test remains **factory map → controlled AA/test stream → factory map**, including cancellation, disconnect, late replies and failed cleanup. Hardware encoder sharing is a separate boundary; start with a finite pre-encoded stream.

Use [TODO.md](TODO.md) for tasks suitable for a contributor without vehicle access and the later vehicle checks. Keep source selection, BAP navigation ownership, MOST allocation, writer lifetime and hardware encoder ownership distinct.
