#!/bin/bash

set -euo pipefail

script_dir="$(cd "$(dirname "$0")" && pwd)"
repo_root="$(cd "$script_dir/.." && pwd)"
output_dir="${1:-$repo_root/build/Release}"
object_root="${TMPDIR:-/tmp}/SMCRadeonSensors-RadeonVII-Objects"
symbol_root="${TMPDIR:-/tmp}/SMCRadeonSensors-RadeonVII-Symbols"
xcodebuild_bin="${XCODEBUILD_BIN:-/Applications/Xcode.app/Contents/Developer/usr/bin/xcodebuild}"

cd "$repo_root"
"$script_dir/validate-publication.sh"

"$xcodebuild_bin" \
    -project SMCRadeonSensors.xcodeproj \
    -configuration Release \
    -arch x86_64 \
    SYMROOT="$symbol_root" \
    OBJROOT="$object_root" \
    CONFIGURATION_BUILD_DIR="$output_dir" \
    CODE_SIGNING_ALLOWED=NO \
    CODE_SIGNING_REQUIRED=NO \
    clean build

kext="$output_dir/SMCRadeonSensors.kext"
executable="$kext/Contents/MacOS/SMCRadeonSensors"
plist="$kext/Contents/Info.plist"

[[ -d "$kext" ]]
[[ -f "$executable" ]]
/usr/bin/file "$executable" | /usr/bin/grep -q 'x86_64'
/usr/bin/plutil -lint "$plist"

identifier="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$plist")"
short_version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$plist")"
build_version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$plist")"

[[ "$identifier" == 'org.ChefKiss.SMCRadeonSensors' ]]
[[ "$short_version" == '2.5.2' ]]
[[ "$build_version" == '2.5.2' ]]

printf '\nUnsigned x86_64 Release build succeeded: %s\n' "$kext"
printf 'This build result is not a substitute for manual Radeon VII hardware validation.\n'
