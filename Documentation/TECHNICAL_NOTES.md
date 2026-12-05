# Technical Notes

## Hardware selection and opt-in gates

The added paths require AMD vendor `0x1002`, Vega20 classification, and a PCI device ID in `0x66A0...0x66AF`. The early Apple-driver identity and the later SMCRadeonSensors card-zero identity must match by vendor, device ID, and registry-entry ID; ambiguous early candidates fail closed.

The implementation deliberately has no Active-Power-only `0x66AF` comparison. Radeon VII is the validated device, while the retained range is the real Vega20 selector.

Lilu's early PCI scan and VirtualSMC's card-zero registration may complete in either order. The earlier implementation interpreted a still-pending early scan as a physical-identity mismatch and latched Active Power off for that boot. The shared Tahoe/Golden Gate code now records the late identity, waits for the early identity, and only then compares vendor, device ID, and registry-entry ID. Until both identities match, no Active Power transaction is eligible. A real mismatch still disables the path for the boot. This addresses the boot-dependent missing `PG0R` observed on Tahoe without changing the boot arguments.

The four paths remain explicitly gated by:

- `-smcrv20clockpoc`
- `-smcrv20fanpoc`
- `-smcrv20smusniff`
- `-smcrv20activepwrpoc`

No gate means no new Vega20 hardware behavior.

## Lilu lifecycle and routing

### Lilu plugin bootstrap

The upstream project referenced Lilu's `plugin_start.cpp`, but did not compile it in the target's Sources phase. Consequently, the required HWLibs target callback did not enter Lilu's normal plugin lifecycle.

The publication implementation adds `plugin_start.cpp` to the Sources phase, supplies `PluginConfiguration`, and defines `LILU_CUSTOM_IOKIT_INIT=1` in the project build configurations. The resulting `pluginStart` callback registers the required `onKextLoad`/HWLibs routing through the working Lilu lifecycle.

The survey and allocator hook target `com.apple.kext.AMDRadeonX5000HWLibs`. Resolved symbols must lie within the callback image, and the audited function offsets and entry/body patterns must match before routing. There is no LC_UUID parser and no macOS build allowlist.

## Frequency

Frequency is independently enabled per exact Vega20 card. A serialized SMU mailbox transaction sends `GetDpmClockFreq` (`0x2D`) for:

- selector `0`: GFXCLK → `CG0C`
- selector `5`: UCLK → `CG0M`

Both values are staged and committed as a successful pair. The successful-pair cache lifetime is 500 ms. SMC encoding is `ui32`, four-byte big-endian whole MHz. Failure never publishes a partial pair and follows the bounded wait/backoff behavior in `SMCRSCard`.

## Fan RPM

Fan telemetry sends the read-only Vega20 `GetCurrentRpm` message (`0x3C`) with no argument. Firmware response `0x01` is required; the response register supplies whole RPM. A successful raw zero is valid. Command failure is `SmcNotReadable`, not fabricated zero.

The success cache is one second and failure backoff is five seconds. The documented machine adds `F7Ac` (`fpe2`) and `F7ID` (`fds`, `Vega20 GPU`) and extends `FNum` to eight without replacing its existing `F0...F6` fan slots.

No fan-control message or writable fan key is present.

## SMU survey observer

The survey routes `_Vega20_SendMsgToSmcWithParameter` with a strictly pass-through wrapper. It records an atomic message/argument tuple, timestamp, total calls, and selected counters, then calls Apple's original function exactly once with unchanged arguments and returns its result unchanged.

The wrapper does not initiate a command, read registers, retain Apple pointers, allocate, lock, sleep, log, or publish IORegistry properties. Service-side code publishes diagnostic snapshots outside Apple's sender context.

Active Power uses the live last-call timestamp and `0x10`/`0x11`/`0x14` counters only as a quiet-traffic observer. It is not arbitration with Apple's driver.

## Active Power

After a validated successful `_SmuVega20_Initialize`, the post-original wrapper calls `_PECI_AllocateFBMemory` once for logical size `0x5C`. Apple's allocator supplies a CPU-visible mapping and matching native AMD MC high/low address from Apple-owned reserved VRAM. The implementation does not use BAR0 offset zero, an IOMapper/IOMMU/IOVA, an independently fabricated GART mapping, or Apple's existing descriptor 6.

The service timer runs every 1000 ms. It does not sleep to create the 250 ms quiet interval; it checks the survey's last-call age and skips busy ticks. A fresh survey snapshot is rechecked after acquiring the Active-Power serialization lock.

Each attempted refresh preserves the validated sequence:

1. write a sentinel to exactly 92 destination bytes and order the writes;
2. send `0x10` with the allocator's MC high address;
3. verify response `0x01` and unchanged observed Apple traffic;
4. send `0x11` with the MC low address;
5. verify response `0x01` and unchanged traffic;
6. send one `0x14` with Table ID `6`;
7. verify response `0x01` and unchanged traffic;
8. call `OSSynchronizeIO()` and copy exactly 92 bytes;
9. verify that the sentinel changed;
10. decode little-endian `uint16_t CurrSocketPower` at `0x24`; and
11. publish values up to 511 whole watts into the owned timestamped snapshot.

Both DriverDramAddr halves are reprogrammed before every `0x14`. A busy pre-transaction interval skips the tick and preserves the previous sample. Unexpected Apple traffic after the first write, a bad response, unchanged metrics, or an implausible value terminally disables periodic Power for that boot. The cached sample expires after three seconds.

`PG0R` is a read-only `sp96` view of this owned snapshot. Its SMC read path never performs an SMU operation.

## Sleep/wake lifecycle

Dynamic Vega20 MP1 telemetry is quiesced across system sleep. The wake callback marks the shared lifecycle for revalidation but does not itself issue telemetry MP1 commands. Frequency and fan telemetry lazily revalidate MP1 readiness before resuming their existing `0x2D` and `0x3C` paths.

Periodic Power is stopped for sleep and resumes only after a live post-wake destination is validated. On the hardware-validated Radeon VII runtime, Apple reruns `_SmuVega20_Initialize` after wake, establishing a new allocator epoch. The existing `_PECI_AllocateFBMemory(0x5C)` path then acquires a fresh Apple reserved-VRAM CPU mapping and native AMD MC address; the unchanged `0x10` → `0x11` → `0x14` Table-6 transaction resumes afterward. One timer source is retained and rearmed once per wake. `PG0R` remains cache-only.

## Locking

- Frequency: Vega20 clock lock → per-card SMC mailbox lock → register lock
- Fan: Vega20 fan lock → per-card SMC mailbox lock → register lock
- Active Power: Active-Power transaction lock around the full refresh, then the per-card transaction helper holds the existing SMC mailbox lock across `0x10` → `0x11` → `0x14`, using the existing register lock for mailbox registers

This serializes this kext's own access. Apple's driver cannot participate in these private locks; survey-based collision detection remains fail-closed mitigation rather than shared arbitration.

## Historical note

Passive PMLog interception and unowned BAR0 scratch-buffer approaches were research dead ends and are not part of the publication source. The retained internal `OneShot` class/file name reflects the development history; its current implementation is the hardware-validated periodic engine and is intentionally not cosmetically refactored for 2.5.0.
