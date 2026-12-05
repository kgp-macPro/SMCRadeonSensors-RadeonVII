# SMCRadeonSensors-RadeonVII

Independent SMCRadeonSensors-derived project extending AMD Radeon VII telemetry on macOS Tahoe and macOS 27 Golden Gate.

![AppleMonitorCenter showing live Radeon VII temperature, frequency, 24 W power, and power history on Golden Gate](Documentation/Images/AppleMonitorCenter-GoldenGate-GPU-Power.png)

## Overview

SMCRadeonSensors-RadeonVII is an independent derivative of [ChefKissInc/SMCRadeonSensors](https://github.com/ChefKissInc/SMCRadeonSensors). It remains a VirtualSMC plug-in named `SMCRadeonSensors.kext`, preserving the upstream AMD temperature implementation while adding opt-in Vega20 clock, fan-RPM, SMU-traffic-observer, and active power telemetry.

The project also restores the Lilu plugin bootstrap required for reliable Apple HWLibs target routing.

Version 2.5.2 adds Golden Gate support developed for the [HAO-X299 macOS 27 project](https://github.com/kgp-macPro/HAO-X299). It also fixes a pre-existing Tahoe startup race: the early Lilu PCI scan and later VirtualSMC card registration could finish in either order. The earlier code treated an unfinished early scan as a physical GPU mismatch and disabled `PG0R` for that boot. The shared code now waits for both identities and requires a verified match before any GPU power transaction. A genuine mismatch still disables the power path.

The same source and the same four telemetry boot arguments serve Tahoe and Golden Gate. The source-equivalent 2.5.1 test binary was boot-tested on a physical Radeon VII under Golden Gate. Version 2.5.2 changes its version metadata; hardware regression testing of the packaged 2.5.2 binary on Tahoe and Golden Gate remains pending. See the [2.5.2 Release Notes](RELEASE_NOTES/2.5.2.md).

## Features

| SMC key | Telemetry | Type and representation | Origin |
| --- | --- | --- | --- |
| `TGDD` | GPU temperature | `sp78`, °C | Existing upstream functionality |
| `CG0C` | Vega20 GFXCLK | `ui32`, 4-byte big-endian whole MHz | Added by this project |
| `CG0M` | Vega20 UCLK | `ui32`, 4-byte big-endian whole MHz | Added by this project |
| `F7Ac` | Vega20 actual fan RPM | `fpe2`; a successful `0 RPM` is valid | Added by this project |
| `F7ID` | GPU fan descriptor | `{fds`, 16 bytes; currently `Vega20 GPU` | Added by this project |
| `FNum` | Fan-count integration | `ui8`; extends the documented validation system to fan slot 7 | Added by this project |
| `PG0R` | Vega20 SMU `CurrSocketPower` | `sp96`, whole watts | Added by this project |

The upstream project also retains its existing temperature and supported-family power behavior. The new Vega20 paths are independently gated and inactive unless their explicit boot arguments are present.

## Hardware support

This project is developed and hardware-validated on AMD Radeon VII (Vega20, `1002:66AF`). The implemented telemetry paths use Vega20-specific Apple SMU/HWLibs interfaces and may also be applicable to other Vega20-based GPUs. Those devices have not been hardware-validated by this project and are therefore not currently claimed as supported.

The code retains AMD vendor `0x1002` selection and the Vega20 PCI range `0x66A0...0x66AF`. It does not contain a Radeon-VII-only Active Power restriction.

## macOS validation

Earlier Tahoe releases of this implementation were hardware-validated on:

- macOS 26.5, build `25F71`
- macOS 26.6, build `25G72`
- macOS 26.6.1, build `25G76`

The source-equivalent 2.5.1 candidate was physically validated on Radeon VII / Intel X299 under macOS 27.2.1 Golden Gate, build `26B131` (Darwin 27.2.0). The complete EFI and the four test-enabled kexts were checked after reboot: SMCRadeonSensors, SMCProcessor, SMCSuperIO and FeatureUnlock. The latter is not an SMC sensor. The separate [SMCProcessor](https://github.com/acidanthera/VirtualSMC/tree/master/Sensors/SMCProcessor) and [SMCSuperIO](https://github.com/acidanthera/VirtualSMC/tree/master/Sensors/SMCSuperIO) plug-ins are supplied by upstream VirtualSMC, not by this release. A direct SMC read returned `PG0R = 23 W`, and the Radeon sensor reported 226 successful periodic power updates with no terminal error or transaction collisions. AppleMonitorCenter displayed changing GPU power alongside frequency and temperature. The water-cooled test card correctly reported `0 RPM`.

![AppleMonitorCenter menu showing live Radeon VII GPU power and frequency on Golden Gate](Documentation/Images/AppleMonitorCenter-GoldenGate-MenuBar-Power.png)

![AppleMonitorCenter overview showing CPU and Radeon VII GPU power on Golden Gate](Documentation/Images/AppleMonitorCenter-GoldenGate-Overview-Power.png)

The Golden Gate `AMDRadeonX5000HWLibs` executable in this build is byte-identical to the pinned Tahoe `25G342` donor. The kext still checks the loaded driver's symbols and instruction patterns before routing its optional power hooks. No exact build number, UUID, or SHA allowlist decides whether telemetry is enabled. A future Tahoe or Golden Gate build with a changed Apple driver can safely decline the power path; it is not automatically claimed as validated.

See [Validation](Documentation/VALIDATION.md) for the test scope.

## Requirements

- An Intel (`x86_64`) Hackintosh running a validated macOS Tahoe or Golden Gate build
- [Lilu](https://github.com/acidanthera/Lilu) 1.2.0 or newer
- [VirtualSMC](https://github.com/acidanthera/VirtualSMC) 1.0.0 or newer
- AMD Radeon VII for the hardware-validated configuration
- OpenCore configuration appropriate for the host

The kext does not require an IOMapper/IOMMU mapping for its Vega20 metrics destination; it uses Apple's Vega20 reserved-VRAM allocator and the allocator-provided native AMD MC address.

## Installation

1. Preserve a working OpenCore/EFI backup and the currently deployed kext.
2. Replace the ordinary upstream `SMCRadeonSensors.kext` in `EFI/OC/Kexts` with this project's `SMCRadeonSensors.kext`.
3. Keep only one `org.ChefKiss.SMCRadeonSensors` entry in `config.plist`; do not load upstream SMCRadeonSensors and this fork simultaneously.
4. Add only the explicitly desired boot arguments. Full Radeon VII telemetry in 2.5.2 uses the same four arguments on Tahoe and Golden Gate.
5. Reboot through the operator's normal OpenCore deployment procedure and verify the loaded identifier/version before testing.

This repository does not automate EFI deployment.

## Boot arguments

The explicit experimental opt-in gates are retained in 2.5.2.

| Boot argument | Function |
| --- | --- |
| `-smcrv20clockpoc` | Enables Vega20 `CG0C`/`CG0M` frequency telemetry |
| `-smcrv20fanpoc` | Enables Vega20 `F7Ac`/`F7ID` and `FNum` integration |
| `-smcrv20smusniff` | Enables the pass-through Apple SMU traffic observer required by Active Power |
| `-smcrv20activepwrpoc` | Enables periodic Vega20 `PG0R` power telemetry; also requires `-smcrv20smusniff` |

Full validated telemetry:

```text
-smcrv20clockpoc -smcrv20fanpoc -smcrv20smusniff -smcrv20activepwrpoc
```

Without these arguments, the added Frequency, Fan, Survey, and Active Power paths remain inactive and ordinary upstream SMCRadeonSensors behavior is unchanged.

## Radeon VII Power telemetry

The Power path is a cached periodic producer; reading `PG0R` never initiates hardware activity.

After each successful Apple Vega20 initialization epoch, the kext makes one allocation through Apple's reserved-VRAM allocator and retains the returned CPU mapping plus native AMD MC high/low address for that epoch. After wake, Apple's reinitialization supplies a fresh live allocator context and the kext acquires a fresh destination before resuming periodic Power. Once per 1000 ms refresh attempt, after a non-blocking 250 ms Apple-SMU quiet-age check, it:

1. programs `SetDriverDramAddrHigh` (`0x10`);
2. programs `SetDriverDramAddrLow` (`0x11`);
3. requests one `TransferTableSmu2Dram` (`0x14`) for Table 6;
4. copies exactly Apple's 92-byte Vega20 metrics structure;
5. reads little-endian `CurrSocketPower` at offset `0x24` as whole watts; and
6. publishes the fresh cached value as `PG0R`/`sp96`.

Both DriverDramAddr halves are programmed before every transfer. Survey observation reduces collision risk but is not arbitration with Apple's driver. A firmware error, detected transaction collision, or invalid metrics sample disables periodic Power for that boot and makes stale Power unreadable.

## Runtime validation

The Golden Gate screenshots above show the live `PG0R` result in the GPU panel, menu bar, and overview. Earlier Tahoe validation remains documented in [Validation](Documentation/VALIDATION.md).

Hardware validation used an Idle → Cinebench GPU → Idle sequence. Under load, GFXCLK rose, UCLK responded, `PG0R` increased dynamically, and temperature increased. After the workload ended, Power and GFXCLK returned toward idle. Temperature, Frequency, Fan, and Power remained available together.

The validation Radeon VII is water-cooled, so its successful fan result is `0 RPM`. That is a valid tachometer result, not an acquisition failure. Positive or changing fan RPM has not been validated on this card.

## Monitoring applications

The kext exports SMC telemetry through VirtualSMC independently of any frontend. [AppleMonitorCenter](https://github.com/LorysMay/AppleMonitorCenter), maintained and provided by LorysMay, was the primary graphical monitoring frontend used during Radeon VII validation. `smcread` was used separately for direct SMC metadata/value verification:

```sh
smcread -s | grep -E 'PG0R|CG0C|CG0M|FNum|F7Ac|F7ID|TGDD'
```

AppleMonitorCenter is not bundled with SMCRadeonSensors-RadeonVII and is not a runtime dependency of the kext.

## Limitations / experimental status

- Radeon VII is the only GPU hardware-validated by KGP.
- Other devices in the Vega20 PCI range remain experimental and unvalidated.
- The implementation uses private Apple Vega20 interfaces that may change.
- All four explicit boot arguments are still required for full telemetry.
- The source-equivalent 2.5.1 candidate was physically validated on Golden Gate build `26B131`. The packaged 2.5.2 binary still needs a hardware regression test. Earlier Tahoe builds were validated with prior releases.
- `F7` is installation-specific fan-slot integration; other systems must verify that existing fan providers have not already claimed that slot.
- The SMU survey is an observer, not a shared lock with Apple's AMD driver.

## Building

Clone recursively to obtain the pinned Lilu, MacKernelSDK, and VirtualSMC submodules. The validated build environment uses Xcode 26.x with the macOS SDK and command-line tools.

```sh
git clone --recursive https://github.com/kgp-macPro/SMCRadeonSensors-RadeonVII.git
cd SMCRadeonSensors-RadeonVII
./Scripts/validate-publication.sh
./Scripts/build-release.sh
```

The product remains `SMCRadeonSensors.kext`, bundle identifier `org.ChefKiss.SMCRadeonSensors`, architecture `x86_64`.

## Credits / attribution

### Project contributors

**[KGP / kgp-macPro](https://github.com/kgp-macPro)** — Project lead; original Radeon VII telemetry gap identification; experimental design; hardware, operating-system, and multi-build runtime validation; evidence collection; technical review; and publication.

**[LorysMay](https://github.com/LorysMay)** — Project collaborator; contributed the Vega20 SMU message-sniffer/full-survey work and the active SMU metrics-transfer direction used during the Power investigation; provided independent technical cross-checking, implementation feedback, and continuous AppleMonitorCenter adaptation in support of Radeon VII telemetry validation.

**ChatGPT by [OpenAI](https://github.com/openai)** — Technical research and reasoning partner for evidence analysis, hypothesis refinement, experiment planning, runtime-result interpretation, safety boundaries, and documentation development.

**[OpenAI Codex CLI](https://github.com/openai/codex)** — Repository and source analysis, implementation, static validation, automated testing, build verification, release packaging, Git-history construction, and publication auditing.

### Upstream / platform attribution

**[ChefKissInc](https://github.com/ChefKissInc) / [SMCRadeonSensors](https://github.com/ChefKissInc/SMCRadeonSensors)** — Upstream project and codebase from which this independent project is derived. Its Git ancestry, copyright notices, license, and existing credits are preserved.

**[Apple](https://github.com/apple)** — macOS and the native AMD Radeon/Vega20 driver and SMU implementations studied and used as runtime contracts by this project.

**Linux / AMDGPU contributors** — Temperature and AMD hardware behavior references credited by upstream.

**[Acidanthera](https://github.com/acidanthera)** — Lilu, [VirtualSMC](https://github.com/acidanthera/VirtualSMC), and MacKernelSDK. VirtualSMC's own credits identify **[vit9696](https://github.com/vit9696)** for the software, **[07151129](https://github.com/07151129)** for co-development, and **[joedmru](https://github.com/joedmru)** for Super I/O support in SMCSuperIO. The SMCProcessor and SMCSuperIO upstream plug-ins were used in the Golden Gate AMC test and are not included in this Radeon sensor release.

**[AMD](https://github.com/amd)** — Radeon hardware and published hardware interfaces.

**[Aluveitie](https://github.com/aluveitie/RadeonSensor)** and **[FakeSMC3 contributors](https://github.com/CloverHackyColor/FakeSMC3_with_plugins)** — Earlier Radeon sensor work acknowledged by upstream.

LorysMay's experimental Power implementation is not represented as identical to the final implementation. His work established the sniffer/full-survey and active `0x10`/`0x11`/`0x14` metrics-transfer direction. The final KGP-project path additionally uses the audited Apple Table-6 allocation flow, Apple-owned reserved VRAM, allocator-returned CPU/native AMD MC addresses, periodic transaction/cache integration, persistent diagnostics, and multi-build hardware validation.

ChatGPT and Codex assisted under continuous human direction, testing, review, and final editorial control. Their inclusion does not imply endorsement of this independent project by OpenAI.

See [Upstream and provenance](Documentation/UPSTREAM.md) and [NOTICE](NOTICE).

## License

This derivative remains licensed under the upstream **Thou Shalt Not Profit License version 1.5**. The license text is preserved without modification in [LICENSE](LICENSE). No relicensing is intended; see the license itself for its terms.
