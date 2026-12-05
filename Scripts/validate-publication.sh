#!/bin/bash

set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"
cd "$repo_root"

failures=0

pass() {
    printf 'PASS: %s\n' "$1"
}

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    failures=$((failures + 1))
}

require_file() {
    if [[ -f "$1" ]]; then
        pass "required file $1"
    else
        fail "missing required file $1"
    fi
}

require_text() {
    local pattern="$1"
    local file="$2"
    local description="$3"
    if /usr/bin/grep -Eq -- "$pattern" "$file"; then
        pass "$description"
    else
        fail "$description"
    fi
}

reject_text() {
    local pattern="$1"
    local path="$2"
    local description="$3"
    if /usr/bin/grep -ERn -- "$pattern" "$path" >/dev/null 2>&1; then
        fail "$description"
    else
        pass "$description"
    fi
}

required_files=(
    LICENSE
    NOTICE
    README.md
    Changelog.md
    RELEASE_NOTES/2.5.0.md
    RELEASE_NOTES/2.5.1.md
    RELEASE_NOTES/2.5.2.md
    Documentation/VALIDATION.md
    Documentation/TECHNICAL_NOTES.md
    Documentation/UPSTREAM.md
    Documentation/Images/AppleMonitorCenter-RadeonVII-GPU-Telemetry.png
    Documentation/Images/AppleMonitorCenter-RadeonVII-Overview.png
    Documentation/Images/AppleMonitorCenter-GoldenGate-GPU-Power.png
    Documentation/Images/AppleMonitorCenter-GoldenGate-MenuBar-Power.png
    Documentation/Images/AppleMonitorCenter-GoldenGate-Overview-Power.png
    Scripts/build-release.sh
    Scripts/validate-publication.sh
    .github/workflows/ci.yml
    SMCRadeonSensors.xcodeproj/project.pbxproj
    SMCRadeonSensors/Info.plist
    SMCRadeonSensors/Vega20ActivePowerOneShot.cpp
    SMCRadeonSensors/Vega20ActivePowerOneShot.hpp
    SMCRadeonSensors/Vega20SMUSurvey.cpp
    SMCRadeonSensors/Vega20SMUSurvey.hpp
)

for file in "${required_files[@]}"; do
    require_file "$file"
done

project=SMCRadeonSensors.xcodeproj/project.pbxproj
source_root=SMCRadeonSensors

for setting in CURRENT_PROJECT_VERSION MARKETING_VERSION MODULE_VERSION; do
    count="$(/usr/bin/grep -Ec "${setting} = 2\\.5\\.2;" "$project")"
    if [[ "$count" -eq 3 ]]; then
        pass "$setting is consistently 2.5.2"
    else
        fail "$setting expected three 2.5.2 definitions, found $count"
    fi
done

require_text 'PRODUCT_BUNDLE_IDENTIFIER = org\.ChefKiss\.SMCRadeonSensors;' "$project" \
    'bundle identifier remains org.ChefKiss.SMCRadeonSensors'
require_text 'ARCHS = x86_64;' "$project" 'x86_64 architecture is configured'
require_text 'plugin_start\.cpp in Sources' "$project" 'Lilu plugin_start.cpp is compiled'
require_text 'LILU_CUSTOM_IOKIT_INIT=1' "$project" 'custom Lilu IOKit bootstrap is enabled'

for argument in smcrv20clockpoc smcrv20fanpoc smcrv20smusniff smcrv20activepwrpoc; do
    if /usr/bin/grep -ERq -- "-${argument}" "$source_root"; then
        pass "boot argument -$argument is present"
    else
        fail "boot argument -$argument is missing"
    fi
done

require_text 'VEGA20_DEVICE_ID_FIRST = 0x66A0' "$source_root/AMDCommon.hpp" \
    'Vega20 first PCI device ID is 0x66A0'
require_text 'VEGA20_DEVICE_ID_LAST[[:space:]]+= 0x66AF' "$source_root/AMDCommon.hpp" \
    'Vega20 last PCI device ID is 0x66AF'
require_text 'case 0x66A0 \.\.\. 0x66AF' "$source_root/SMCRSCard.cpp" \
    'Vega20 PCI classification range is present'
require_text 'vega20IsExactDevice\(\)' "$source_root/SMCRSCard.cpp" \
    'transaction-entry Vega20 checks are present'

reject_text 'RadeonVIIDeviceID|device(ID)?[[:space:]]*(==|!=)[[:space:]]*0x66AF' "$source_root" \
    'no Active-Power exact-66AF-only gate is present'
reject_text '_osversion|version_major|LC_UUID' "$source_root" \
    'no OS/build authorization or LC_UUID parser is present'

require_text 'PPSMC_MSG_SetDriverDramAddrHigh_VEGA20 = 0x10' "$source_root/AMDCommon.hpp" \
    'DriverDramAddrHigh message is 0x10'
require_text 'PPSMC_MSG_SetDriverDramAddrLow_VEGA20[[:space:]]+= 0x11' "$source_root/AMDCommon.hpp" \
    'DriverDramAddrLow message is 0x11'
require_text 'PPSMC_MSG_TransferTableSmu2Dram_VEGA20 = 0x14' "$source_root/AMDCommon.hpp" \
    'TransferTableSmu2Dram message is 0x14'
require_text 'MetricsSize = 0x5C' "$source_root/Vega20ActivePowerOneShot.hpp" \
    'Apple Vega20 metrics size is 92 bytes'
require_text 'CurrSocketPowerOffset = 0x24' "$source_root/Vega20ActivePowerOneShot.hpp" \
    'CurrSocketPower offset is 0x24'
require_text 'RefreshIntervalMs = 1000' "$source_root/Vega20ActivePowerOneShot.hpp" \
    'Power refresh interval is 1000 ms'
require_text 'QuietIntervalMs = 250' "$source_root/Vega20ActivePowerOneShot.hpp" \
    'survey quiet interval is 250 ms'

for key in KeyTGDD KeyCGxC KeyCGxM KeyFNum KeyFxAc KeyFxID KeyPGxR; do
    if /usr/bin/grep -Rq -- "$key" "$source_root"; then
        pass "required SMC key integration $key is present"
    else
        fail "required SMC key integration $key is missing"
    fi
done

if [[ ! -e "$source_root/Vega20PassivePower.cpp" && ! -e "$source_root/Vega20PassivePower.hpp" ]]; then
    pass 'abandoned passive PMLog source is excluded'
else
    fail 'abandoned passive PMLog source is present'
fi

for junk in BUILD REPORTS SHARE Tools DiagnosticReports; do
    if [[ -e "$junk" ]]; then
        fail "publication junk path present: $junk"
    else
        pass "publication junk path absent: $junk"
    fi
done

if /usr/bin/find . -name .DS_Store -o -name '*.orig' -o -name '*~' | /usr/bin/grep -q .; then
    fail 'editor or Finder junk is present'
else
    pass 'no editor or Finder junk is present'
fi

if git grep -n -E '/Users/kgp|/Volumes/Tahoe|/Volumes/Sequoia|/Desktop/' -- . \
    ':(exclude)Scripts/validate-publication.sh' >/dev/null 2>&1; then
    fail 'tracked private/local machine path found'
else
    pass 'no tracked private/local machine paths found'
fi

require_text 'Documentation/Images/AppleMonitorCenter-GoldenGate-GPU-Power\.png' README.md \
    'README hero image path is valid'
require_text 'Documentation/Images/AppleMonitorCenter-GoldenGate-MenuBar-Power\.png' README.md \
    'README menu-bar image path is valid'
require_text 'Documentation/Images/AppleMonitorCenter-GoldenGate-Overview-Power\.png' README.md \
    'README validation image path is valid'
require_text 'https://github\.com/LorysMay/AppleMonitorCenter' README.md \
    'README links AppleMonitorCenter explicitly'
require_text 'ChatGPT and Codex assisted under continuous human direction' README.md \
    'AI-assistance disclosure is present'

license_hash="$(/usr/bin/shasum -a 256 LICENSE | /usr/bin/awk '{print $1}')"
if [[ "$license_hash" == 'c34f0e65f0ff98d295abb4707963169ee0f434d55daf99e94895a8adca8ec092' ]]; then
    pass 'upstream TSNPL 1.5 license is byte-identical'
else
    fail "unexpected LICENSE SHA-256: $license_hash"
fi

submodule_status="$(git submodule status --recursive)"
if printf '%s\n' "$submodule_status" | /usr/bin/grep -Eq '^[+-U]'; then
    fail 'submodule checkout is missing, modified, or conflicted'
else
    pass 'submodules are initialized at recorded commits'
fi

if ! git diff --check; then
    fail 'git diff --check failed'
else
    pass 'git diff --check passed'
fi

if [[ "$failures" -ne 0 ]]; then
    printf '\nPublication validation failed with %d issue(s).\n' "$failures" >&2
    exit 1
fi

printf '\nPublication validation passed. This is static/build input validation, not hardware validation.\n'
