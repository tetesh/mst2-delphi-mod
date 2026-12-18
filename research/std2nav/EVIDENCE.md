# Historical evidence and its limits

These are preserved results from the MU0867 experiments of December 3–4, 2026. They are not new executions from this branch. The current branch's reproducible host checks cover the imported source modules only. There was no physical installation or AA image on a NAV AID in these results.

| Experiment | Observation | Boundary |
| --- | --- | --- |
| AA interface comparison | All 13 checked AndroidAuto instruction windows matched MU0867 and the investigated MU0879 images; libautoreceiver matched by SHA-256 | Exact compared files only; not all AndroidAuto code or all NAV software |
| Second-channel QNX test | Original MU0867 AndroidAuto registered the video/input services, performed START/STOP and accepted 100 synthetic callbacks with 100 ACKs; the existing codec produced 30 decodable 1010×376 frames | Synthetic phone/queue input; not a real phone or AID |
| Original stock transport | Stock CS/CM and Most acquired a video resource and sent 479400 input bytes through MediaLB; 30 H.264 frames decoded | INIC/network/AID were explicit peripheral models on a QNX base, not a complete factory MU0867 boot |
| Three-generation drain test | Three A/B/A streams of 479400 bytes each arrived without cross-generation contamination | QNX49 used the corrected mutex observer; original QNX38 had failed with old bytes leaking into the next generation |
| Integrated AA fixture | START/STOP, 48 synthetic callbacks, credits returned; AA → codec → isoTX → original Most produced 530536 exact bytes, decoding as 48 AA frames and three placeholders | local-drain-02 used the observer before the two race fixes. It proves that particular transfer, not acceptance of the corrected integrated pipeline |
| Later integrated epoch fixture | local-drain-epoch-01 delivered 620024 accepted bytes byte-for-byte, 48 AA frames and three placeholders, with connection-epoch/mutex observer DSO 466f07f5…; epoch-50 delivered 1438200 A/B/A bytes with the same DSO | This is later than local-drain-02. It predates the final constructor cleanup changes involving fstat/lstat/unlink; that final revision's startup/failure branches remain unverified in a targeted QNX replay. Still single requester, synthetic phone, software VE and modeled peripheral/AID output |
| Native navigation startup | SystemManager power exchange allowed NavigationServer to register FPK handlers | Did not create a complete stock map view |
| Graphics attempts | DSS mapping and clock-domain models advanced to SGXInit failing with “Unable to validate device DDK version” | SGX hardware commands were not emulated; software-composition attempts did not produce Screen |
| Ownership arbiter | Serialized C core had sanitized host scenarios/static analysis and a QNX ARM object build | Fixture certificates, no connection to OEM proxy/controller/writer/Most |
| Native writer observer | Host accounting/ambiguity cases and a QNX smoke test preserved forwarding; a nonmatching caller remained ineligible | Did not observe a real rendered OEM map stream |

The archived reports identify original components and substitutes separately. A QNX kernel from another retained base, selected original MU0867 processes, synthetic phone input, software VE and modeled INIC/AID must not be described as a complete original MU0867/vehicle test.

## Findings carried forward

- A real runtime source arbiter is still needed around the tested core. Keep the factory navigation block as owner instead of starting another LCU50.
- Local drain and native producer accounting are different observations. Both require process/generation correlation before closing or switching.
- Factory Java transfers the map between the centre display and AID, and the native AA focus policy can stop factory guidance. Those policy observations do not prove resource release.
- Normal NAV initialization already exists on the target class. The Plus early VIP RAM preparation was not applied in these NAV tests.
- A completed factory map → AA → factory map cycle, hardware VE on MU0867 and a physical AID picture remain unverified.

Use [TODO.md](TODO.md) to continue from these results. The legacy fixture's model success is not a reason to install the supported STD2Plus release package on NAV.

## Checks repeated when preparing this branch

All seven isolated host suites passed with Apple Clang, AddressSanitizer, UndefinedBehaviorSanitizer and strict warnings. QNX ARMv7 cross-builds succeeded for the arbiter object, both observer shared objects and the native-writer smoke executable. They were audited as target objects; no new QNX guest or vehicle run was performed. The toolchain emitted a GNU-stack link warning on the native-writer build. The Most comparison checker reproduced all seven unique normalized windows and rejected a changed input even with Python optimization enabled. These fresh checks do not replace the historical runtime or pending physical results.

## Input preparation and build workflow

The developer entry point was checked with the original retained MU0867 STD2Nav EXTBIN_APPS.bin (283184035 bytes, SHA-256 0863c680b742c58702ba337e6412b2ae629604bd7fd625cf37acf7928ad40df8). All seven selected native files matched their size/SHA-256 pins. The new tool was not run against the original complete outer 7z update; 7z/zip wrapping was separately tested with generated envelopes containing those exact retained inputs. Do not equate these two tests. A complete original MU0879 update archive (3980846270 bytes) was also parsed and correctly rejected as the wrong pinned MU set, while preserving the previous prepared configuration. This checks a real full-update envelope without claiming a positive full MU0867 outer-archive run.

The 23 SDK core-file pins were verified locally, prepare/check/build completed, and the four resulting ARM objects matched the earlier module build bytes. The SDK and OEM inputs stayed outside public sources. Host tests additionally exercise mismatches, unsupported ZIP compression, corrupted deflate, 7z limits, path traversal, symlinks, existing-output preservation and optional OEM independence. No QNX output was executed on the host. See [SETUP.md](SETUP.md) for the actual commands and distinction between module compilation and a full NAV package.
