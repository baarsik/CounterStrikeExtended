#!/bin/sh
# Runs the import against a 20 MB volume. usage: no_space.sh <game_data_tests> <work directory>
set -e
mkdir -p "$2"
rm -f "$2/small.dmg"
hdiutil create -quiet -size 20m -fs APFS -volname CseImportTest "$2/small.dmg"
mount="$2/volume"
mkdir -p "$mount"
hdiutil attach -quiet -nobrowse -mountpoint "$mount" "$2/small.dmg"
trap 'hdiutil detach -quiet -force "$mount"' EXIT
"$1" "$2/fixture" "$mount"
