# Upstream and Source Provenance

## Exact baseline

This repository preserves the real Git ancestry of [ChefKissInc/SMCRadeonSensors](https://github.com/ChefKissInc/SMCRadeonSensors).

- Upstream baseline commit: `4bd3195f70d1510d6cdc26f7cead8ed860ba9b99`
- Upstream branch at construction: `master`
- Nearest release tag in its ancestry: `2.4.0` (the baseline is 17 upstream commits later)
- Upstream remote: `https://github.com/ChefKissInc/SMCRadeonSensors.git`

No synthetic upstream-import commit was created. Publication commits begin directly on that exact upstream commit.

## Pinned dependencies

The upstream submodule model is preserved:

- Lilu: `0515f40b7f2a096adc85e832a4c6104fbd07f936`
- MacKernelSDK: `7af1933c27aefcbdf4809ee44478829aad30f9c1`
- VirtualSMC: `b15991dd87e36a102bf159ea56490e3126245590`

## Imported runtime implementation

The publication implementation was curated from the final hardware-validated research tree rather than copying its BUILD/REPORTS workspace. The following live source files carry the Radeon VII/Vega20 implementation:

- `SMCRadeonSensors/AMDCommon.hpp`
- `SMCRadeonSensors/KeyImplementations.cpp`
- `SMCRadeonSensors/KeyImplementations.hpp`
- `SMCRadeonSensors/SMCRSCard.cpp`
- `SMCRadeonSensors/SMCRSCard.hpp`
- `SMCRadeonSensors/SMCRadeonSensors.cpp`
- `SMCRadeonSensors/SMCRadeonSensors.hpp`
- `SMCRadeonSensors/Vega20ActivePowerOneShot.cpp`
- `SMCRadeonSensors/Vega20ActivePowerOneShot.hpp`
- `SMCRadeonSensors/Vega20SMUSurvey.cpp`
- `SMCRadeonSensors/Vega20SMUSurvey.hpp`
- `SMCRadeonSensors.xcodeproj/project.pbxproj`

`plugin_start.cpp` remains supplied by the pinned Lilu submodule and is compiled by the project. `LILU_CUSTOM_IOKIT_INIT=1` and the working `PluginConfiguration` lifecycle are retained.

The publication changes version metadata from 2.4.0 to 2.5.0 and removes only the abandoned passive PMLog source/wiring from the compiled product. The validated Frequency, Fan, survey observer, Active Power allocator/transaction/cache, and hardware selection remain unchanged from the frozen research candidate.

## Intentionally excluded research material

- passive PMLog interception implementation and diagnostics
- manual one-shot trigger helper and one-shot-only tooling
- research reports, raw captures, command/build logs, patches, and handoff files
- experimental kext bundles, ZIPs, local BUILD directories, and release staging trees
- local machine paths and private runtime diagnostics

The survey observer is retained because periodic Active Power requires its live quiet-age and transaction-counter snapshot.

## Attribution

The upstream copyright and source-file license notices remain intact. The upstream `LICENSE` is preserved verbatim. This repository's [NOTICE](../NOTICE) and README identify the derivative modifications and preserve upstream/platform credits.
