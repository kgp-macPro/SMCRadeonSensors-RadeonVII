# Hardware and Runtime Validation

## Validated configuration

- GPU: AMD Radeon VII
- ASIC: Vega20
- PCI identity: `1002:66AF`
- Architecture: `x86_64`
- Cooling on the validation card: water block; no active fan tachometer

The same periodic implementation was hardware-tested on:

| macOS release | Build | Result |
| --- | --- | --- |
| macOS 26.5 | `25F71` | Temperature, Frequency, Fan identity/RPM, and periodic Power validated |
| macOS 26.6 | `25G72` | Temperature, Frequency, Fan identity/RPM, and periodic Power validated |
| macOS 26.6.1 | `25G76` | Temperature, Frequency, Fan identity/RPM, and periodic Power validated |

This table records manual hardware validation, not a claim about unlisted releases.

## Direct SMC verification

The backend was verified independently of AppleMonitorCenter with read-only `smcread` enumeration and sampling.

```sh
smcread -s | grep -E 'PG0R|CG0C|CG0M|FNum|F7Ac|F7ID|TGDD'
```

| Key | Validated metadata and meaning |
| --- | --- |
| `TGDD` | `sp78`, 2 bytes, GPU temperature |
| `CG0C` | `ui32`, 4 bytes, big-endian GFXCLK in whole MHz |
| `CG0M` | `ui32`, 4 bytes, big-endian UCLK in whole MHz |
| `F7Ac` | `fpe2`, 2 bytes, actual RPM; raw zero was a valid successful reading |
| `F7ID` | `fds`, 16 bytes, descriptor containing `Vega20 GPU` |
| `FNum` | `ui8`, 1 byte; `08` on the documented system while `F0Ac...F6Ac` remained present |
| `PG0R` | `sp96`, 2 bytes, cached Vega20 `CurrSocketPower` in watts |

The water-cooled card repeatedly returned a successful `F7Ac = 0 RPM`. That test proves command acceptance, valid-zero behavior, metadata, and coexistence; it does not validate positive tachometer scaling or stock-fan dynamics.

## Load methodology

Validation used repeated idle samples, a Cinebench GPU workload, and a return-to-idle observation period.

- `CG0C` rose dynamically under GPU load and fell afterward.
- `CG0M` moved between the observed memory-clock states.
- `PG0R` rose clearly under load, fell after load, and remained continuously refreshed.
- `TGDD` responded plausibly to the workload.
- `F7Ac`/`F7ID` remained readable; `0 RPM` remained valid for the water-cooled card.
- AppleMonitorCenter's Overview history tracked the changing `PG0R` value.
- No display reset, GPU recovery, hang, panic, malformed value, or Temperature/Frequency/Fan regression was reported.

AppleMonitorCenter supplied the graphical history, while direct SMC reads independently verified the same exported keys and metadata.

## Apple HWLibs compatibility audit

The installed `AMDRadeonX5000HWLibs` binaries from `25F71`, `25G72`, and `25G76` were compared. Their relevant loadable code/data, required symbol offsets, and structural patterns were identical for:

- `_SmuVega20_Initialize`
- `_PECI_AllocateFBMemory`
- `_Vega20_SendMsgToSmcWithParameter`
- `_Vega20_CopyTableFromSMC`
- the 92-byte Table-6 metrics ABI and `CurrSocketPower` at offset `0x24`

The kext contains no OS/build-number authorization table. It validates the loaded target implementation and fails closed if the expected contract is absent.

## Scope and remaining limitations

- Only Radeon VII `1002:66AF` has been hardware-tested.
- Positive fan RPM remains untested because the validation card is water-cooled.
- The `F7` allocation worked on the documented host but is not a general cross-plugin fan-slot allocator.
- The Apple-SMU quiet-window observer reduces transaction-interleaving risk; it is not mutual exclusion with Apple's driver.
- Future Apple binaries require fresh static/runtime validation before they can be described as tested.
