# Enable Compass on the 5NA 920 790 D AID with CarScanner

On the `5NA920790D` with `SW1701` and `HW508`, the **Compass** menu appeared after setting **byte 10, bit 6** in the long coding of **module 17 — Dashboard**. Bytes and bits are numbered from zero. This is the 11th byte of the coding string, and the bit mask is `0x40`.

| Setting | Value |
|---|---|
| CarScanner operation | **Navigation: Display compass and navigation on the dashboard**. The Russian UI used for the test displayed **«Навигация: отображение компаса и навигации на панели приборов»**. |
| Value to enable | **Enabled** (shown as **«Включено»** in the tested UI) |
| Expected change for comparison | `new_byte = old_byte OR 0x40` |
| Example from the tested car | `0x37` (`00110111`) → `0x77` (`01110111`). Only bit 6 changed. |

The `0x77` value follows from the original byte `0x37`. Preserve the other bits of your byte and the rest of the coding string. Check applicability separately for other operations in module 17 and for clusters with different hardware or software.

## Steps in CarScanner

1. With the car parked, connect CarScanner through a diagnostic adapter using a VAG/MQB profile. Read the part number, software version, and hardware revision of module `17`. If they differ, verify that the coding applies to your cluster before proceeding. [Identification of the tested cluster](AID-5NA920790D-01-identification-and-evidence.md)
2. Read the long coding from module `17`. Use the app's backup function for this module and save the original coding string separately. Check the `0x40` mask in the 11th pair of hex digits. If `byte AND 0x40 = 0x40`, the bit is already set. Skip to the menu check in step 5.
3. Find **Navigation: Display compass and navigation on the dashboard** in the coding operations. Its location can vary with the app interface. Proceed once CarScanner has read the coding from module `17` and shows this operation. If the setting is disabled, select **Enabled** and confirm the operation.
4. Read the long coding from module `17` again. If the bit was previously clear, only the byte at index `10` should have changed. The XOR of the old and new values at that index should be `0x40`. If the write reports an error or the readback differs unexpectedly, start by comparing the readback with the backup.
5. Check the menu on the instrument cluster. The tested car displayed **Compass** (**«Компас»**). If the bit is set and the item is missing, save the readback and module identification for troubleshooting. [What to check next](AID-5NA920790D-05-troubleshooting.md)

To undo the change, use the same operation to restore its original setting and read module `17` again. If bit 6 was originally clear, clear only that bit. Before restoring a full backup, check for any later edits to the rest of the coding.

## What the setting establishes

Before the operation, CarScanner displayed byte `0x37`. The app's operation history recorded a change from `0x37` to `0x77`, with bit 6 as the only difference. The vehicle test report records `0x77` and the appearance of Compass. A full, independent module read after the write was not documented. The backup's `0x37` value reflects the state before activation.

| Related items | How they relate to this setting |
|---|---|
| Navigation: Navigation type | A separate CarScanner operation with options `Radio`, `Type 1`, `Type 2`, and `Type 3`. To enable Compass, use the operation shown in the first table. |
| Module `5F` settings and Navigation SWaP/FEC | These concern the head unit and its functions. The permission for the Compass menu covered here is in module `17`. |
| Heading, route guidance, and the map image | The menu establishes access to the Compass section. Live heading, route data, and visible video frames require their respective data sources and separate checks. |

The effect of this bit on video startup was not measured in isolation. [Head-unit communication and map startup conditions](AID-5NA920790D-03-protocol-and-map-startup.md)
