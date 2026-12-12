#!/usr/bin/env bash
# Compile one hardware image or the camera-free Wokwi bench. Never upload.
set -euo pipefail
umask 077
cd "$(dirname "$0")/.."
root="$PWD"
target="${1:-xiao}"
fqbn='esp32:esp32:XIAO_ESP32S3:USBMode=hwcdc,CDCOnBoot=default'
args=()
case "$target" in
  xiao)
    fqbn="$fqbn,PSRAM=opi"
    output="$root/build/xiao"
    ;;
  wokwi)
    output="$root/SmartShelfWokwi/build"
    args+=(--build-property 'compiler.cpp.extra_flags=-DSMARTSHELF_BENCH=1 -DSMARTSHELF_SIMULATION=1')
    ;;
  *)
    echo "Usage: $0 [xiao|wokwi]" >&2
    exit 2
    ;;
esac
for command_name in arduino-cli unzip; do
  command -v "$command_name" >/dev/null || { echo "Missing $command_name" >&2; exit 1; }
done
tmp="$(mktemp -d "${TMPDIR:-/tmp}/smartshelf.XXXXXXXX")"
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/libraries" "$tmp/SmartShelfRow"
# Arduino stages the entire sketch directory. Pass only the needed source files.
cp SmartShelfRow/SmartShelfRow.ino SmartShelfRow/Row*.h SmartShelfRow/Row*.cpp "$tmp/SmartShelfRow/"
unzip -q libraries/HX711_Arduino_Library-0.7.5.zip -d "$tmp/libraries"
if [[ "$target" == xiao ]]; then
  unzip -q SmartShelfTrainedModel/ei-smartshelf-1.zip -d "$tmp/libraries"
  if [[ -f SmartShelfRow/secrets.h ]]; then
    cp SmartShelfRow/secrets.h "$tmp/SmartShelfRow/"
    unzip -q libraries/PubSubClient-2.8.zip -d "$tmp/libraries"
    echo 'AWS enabled. Keep all hardware build artifacts private.'
  else
    echo 'Local build. AWS disabled.'
  fi
fi
arduino-cli compile --fqbn "$fqbn" --libraries "$tmp/libraries" \
  --build-path "$tmp/build" --export-binaries=false \
  ${args[@]+"${args[@]}"} "$tmp/SmartShelfRow"
mkdir -p "$output"
if [[ "$target" == xiao ]]; then
  cp "$tmp/build/"*.bin "$tmp/build/SmartShelfRow.ino.elf" "$output/"
else
  cp "$tmp/build/SmartShelfRow.ino.merged.bin" "$tmp/build/SmartShelfRow.ino.elf" "$output/"
fi
echo "Build complete in $output"
