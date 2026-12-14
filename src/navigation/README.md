# Java overlay build

[Русский](README.ru.md)

The MU0879 and MU0883 profiles use one Java source recipe for
`mst2-delphi-mod.jar`. It builds from [Java sources](java/), [ASM generators](bytecode/),
[sources for retained nested classes](reproducibility/), and [archive metadata](resources/).
The JAR contains class files at version 47.0 and a manifest. The two build modes differ by the optional compass selection.

The builder records the JAR members and SHA-256 in `java-build.json`.

The profile builder chooses the mode; standalone `tools/build_java.py` defaults
to compass disabled. Heading-provider and CompassInfo serializer references are
isolated from common map startup. Missing optional classes and optional publication
linkage errors are covered by `tests/navigation/NavCompassLinkageTest.java`.

## External inputs

Supply these files from an authorized local firmware extraction and toolchain.
Input archives provide compilation types or original classes for the ASM
generators. The builder checks their SHA-256 before launching Java.

| Argument | Required input | SHA-256 |
| --- | --- | --- |
| `--oem-api` | MU0879 MIBHMI JVM class archive derived from `MIBHMI.jxe` | `e494261c2ac809b853432c2d30eb76ae09ed9ae4408ffee1448f81ac413d9b47` |
| `--jdsi` | MU0879 OEM `jdsi.jar` | `1f9da716b348dd9dc9d7551a619d4d3d4bd44c856b712a895475f035cad71c59` |
| `--dsi-api` | DSI interface archive `dsiifc.jar` | `6a18114142295fe2bd7cf0b739f40e9ce082bbbaa272eb35e2bea02d4bf92341` |
| `--j9-foundation` | OEM J9 Foundation 1.1 `classes.zip` | `3e0c8dc428002cfce9f780e26c74d84d838a08ec5a35c5b3597c261f8bba0ef5` |
| `--asm` | ASM 9.7 `asm-9.7.jar` | `adf46d5e34940bdf148ecdd26a9ee8eea94496a72034ff7141066b3eea5c4e9d` |
| `--jdk-home` | Azul Zulu `8.78.0.19`, JDK `1.8.0_412-b08`, macOS arm64 | See `JDK_PINS` in the [builder](../../tools/build_java.py) |

The `--oem-api` input is the converted class archive with the specified
digest. A raw JXE file or a different conversion has a different layout. All
profiles use the same build inputs. [MU0883 linkage](../platform/delphi/mu0883-std2plus/java/README.md)
was checked separately against its own MIBHMI.

## NavSD wake recovery

After a long HMI timer gap, the Java recovery code rechecks native and audio
readiness. If readiness is lost, it waits for acknowledgement of old-session
cleanup before restarting.
`tests/navigation/NavSourceRecoveryTest.java` covers these transitions. The
stand build with this change was checked on the host and with J9 on ARM/QNX.

The supported profiles pair this shared JAR with the corresponding MU0879 or
MU0883 startup files. Local stand artifacts belong under the Git-ignored
`inputs/stand-navsd/` directory.

## Build and verify

Run from the project directory. Keep `output` outside the source tree and use a
fresh directory for each build. This command works with external absolute paths.

```sh
python3 -B tools/build_java.py \
  --oem-api /inputs/mibhmi-0879.jar \
  --jdsi /inputs/jdsi.jar \
  --dsi-api /inputs/dsiifc.jar \
  --j9-foundation /inputs/j9-foundation/classes.zip \
  --asm /inputs/asm-9.7.jar \
  --jdk-home /toolchains/zulu-8.jdk/Contents/Home \
  --output-dir /output/java
```

The build produces `mst2-delphi-mod.jar` and `java-build.json`. The latter
records input, source and class hashes along with Python and zlib versions.
Append one `--reference /path/to/mst2-delphi-mod.jar` per release copy to compare
whole files, entry order and class/resource bytes. References are read after the
source build. A comparison mismatch returns exit code 1 and saves the receipt.
The verified build used Python 3.15.0 and zlib 1.2.12. ZIP compression differences
can change the archive hash with equal class bytes.

Run the [Java rebuild test](../../tests/navigation/test_java_rebuild.py) with an
existing writable scratch directory outside the source tree. The test creates
both build directories itself and supplies `--output-dir` to each build.

```sh
mkdir -p /output/java-test
python3 -B tests/navigation/test_java_rebuild.py --scratch /output/java-test -- \
  --oem-api /inputs/mibhmi-0879.jar \
  --jdsi /inputs/jdsi.jar \
  --dsi-api /inputs/dsiifc.jar \
  --j9-foundation /inputs/j9-foundation/classes.zip \
  --asm /inputs/asm-9.7.jar \
  --jdk-home /toolchains/zulu-8.jdk/Contents/Home
```

The test checks the J9 class version, JAR member count, byte equality of the two
builds, and the pinned release SHA-256.

## How the artifact is assembled

The current navigation and media code compiles with Java 1.3 source and target
settings against the J9 Foundation boot API. Selected older compiler outputs use
Java 1.5 settings, followed by the released version-47 retargeting. The builder
checks the supported constant-pool tags and rejects newer runtime dependencies
in retargeted classes. The trace exporter preserves its existing `finally`
subroutine code generation. Reproducibility source directories each supply
specific nested classes whose enclosing class was rebuilt independently. The
builder lists the selected classes, so compiled enclosing classes from these
directories stay out of the result.

Four generators derive eight classes from the exact OEM archive. The first
starts the NavSD hook after the OEM startup invocation. Two apply the passive
AudioSD callbacks and the LCU 50 registry observation to the dispatcher in that
order. The fourth generates six media classes. The patched OEM media types
expose the marker interfaces used during Java compilation. This classpath order
also preserves the compiler's interface-call encoding.

The source manifest and the declared ZIP member metadata reproduce the release
layout. New runtime classes also need entries in `resources/jar-layout.json`.
