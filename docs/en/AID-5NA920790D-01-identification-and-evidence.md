# AID instrument cluster 5NA 920 790 D

These instructions apply to the Volkswagen Active Info Display (AID) instrument cluster with part number `5NA 920 790 D`, software version `1701`, and hardware revision `508`. Read the identification from control module 17 and compare all three values before changing the coding.

| What to check | Tested configuration |
|---|---|
| Diagnostic module | `17` — `Dashboard` (instrument cluster) |
| Part number | `5NA 920 790 D` (`5NA920790D` without spaces) |
| Software version (SW) | `1701` |
| Hardware revision (HW) | `508` |
| ASAM family in the recorded identification | `EV_DashBoardVDDMQBA0` |
| Head unit used for testing | Delphi MST2 STD2Plus, `MST2_EU_VW_P0879D` / `MU0879` |

Use the part number, software version, and hardware revision when choosing coding or video settings, even if the cluster is described as “AID” or “10.25-inch AID”. Bench findings for `KI_5E0920790A` with software `1703` apply to a separate donor cluster.

## What each type of evidence shows

| Check | What it establishes |
|---|---|
| Observation on the physical `5NA920790D` | What actually appeared on the cluster. For example, the Compass menu appeared after enabling the setting in module 17. Seeing the image on the cluster verifies that video was displayed. |
| Logs recorded in the car | What a particular component recorded. If the head-unit sender accepted a send request, delivery and display still need separate checks. |
| CarScanner backup and operation history | The values the app saved before the change and in the write operation. Read the module again to determine its current coding. |
| Static analysis | A condition or branch present in a specific software version. An execution trace shows whether the branch ran. |
| Bench test running original code | How the code under test behaved with the supplied inputs. A test of original `SW1703` code establishes behavior for that version under the conditions tested. |
| Bench test with substitutions | How the code under test behaved with an explicit input or a replacement component. For example, if the harness injected an activation event, the test starts at that event. |

The initial CarScanner screen showed the bit cleared, and the operation history recorded a change to that bit alone. The vehicle test report records the new byte value and the appearance of the Compass menu. A full, independent module read after the write was not documented.

- [Enable Compass in CarScanner](AID-5NA920790D-02-coding-carscanner.md)
- [Head-unit communication and map startup](AID-5NA920790D-03-protocol-and-map-startup.md)
- [Video stream and Android Auto layout](AID-5NA920790D-04-video-and-aa-layout.md)
