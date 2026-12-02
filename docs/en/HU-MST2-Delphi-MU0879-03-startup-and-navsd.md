# Delphi MU0879: startup, VIP and NavSD

## Two execution contexts

The HU application side runs QNX: HMI/Java, AndroidAuto, Most, ClusterServices and the project's video components execute here. VIP is a separate factory execution context with its own firmware and vehicle-service handlers. AP → VIP communication stays inside the HU; it is not proof of delivery to the cluster.

NavSD is a particular navigation service within this system. A functioning compass, audio service or other feature does not establish NavSD readiness: they have separate data and conditions. Service state and a visible Navigation menu are also different observations.

## Startup files

| Element | Role |
|---|---|
| `/ffs/etc/rc` | Early system startup; the mod invokes its early helper here before normal services |
| `/ffs/sbin/navsd-cold-early` | Checks the expected context and performs this profile's NavSD RAM preparation |
| `/ffs/sbin/navsd-cold-state/` | Preparation state and saved parent script for coordinated restoration/rearming |
| `/ffs/etc/procman_core.cfg` | Service startup configuration, including HMI, Most, ConnectMCP and ClusterServices |
| `/extbin/apps/hmi/HMI/runHMI.sh` | JVM options and loading the project JAR through the boot classpath |
| `mst2-delphi-mod.jar` | Application NavSD, map selection, guidance handling and Java media integration |
| `SystemManager` | Factory integrity checks; the mod does not replace it |

This table describes file responsibilities, not a strict readiness order for parallel services. A started process may still be unable to answer other participants.

## Meaning of the RAM helper

The working profile prepares the factory VIP context in RAM. It does not replace the stored VIP firmware, emulate VIP or reflash AID. Preparation depends on the exact software's code/addresses; another MU requires separate validation.

Success here does not prove that every other HU needs the same mechanism. Conversely, another JAR/library combination starting NavSD on another variant does not prove this profile can omit its helper without checking the complete combination.

## Readiness and map selection

Our NavSD passes application HMI stages, checks AudioSD, announces FunctionList and polls NavSD state. Readiness requires `Get_BapState` with `LCU=50`, state `1`, followed by acknowledgement of application HMI initialization.

A FunctionList ACK acknowledges the list exchange; it does not prove native-service startup. `50/0` means the required readiness is absent at that moment and does not distinguish every possible failure cause.

Accepted MOST-map selection publishes `ActiveRgType=3`, BAP NavSD `LSG 0x32`, `FID 0x27`. This declares the selected source. Displaying video additionally requires resource negotiation, MAP/Connect and a MOST stream. The [protocol article](AID-5NA920790D-03-protocol-and-map-startup.md) separates Java, AP/VIP, CAN and MOST evidence.

## Cold startup and recovery

HU, AID and phone start independently. A phone is not required for the placeholder screen. A complete AID shutdown can invalidate the previous video session, requiring retirement and fresh negotiation. Changing a viewing tab and restarting the cluster are different events.

The runtime implements waiting, bounded queues, response-to-session ownership checks and resource recovery. A stale response must not retire a new connection. The [compatibility matrix](PROJECT-compatibility-matrix.md) records physical recovery results and limits; stand substitutions do not test every real power sequence.

## Integrity and removal

Early scripts, procman and runHMI participate in the factory integrity contract. MU0879 sizes and CRC32 are preserved as described [separately](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md). SystemManager checking remains enabled.

Full removal first restores original startup connections, then removes dependent components after reboot. The restoration source is the actual backup before first installation, not a universal stock copy.
