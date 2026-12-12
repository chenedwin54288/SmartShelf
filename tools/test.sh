#!/usr/bin/env bash
# No device, camera, live network or Arduino toolchain required.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d "${TMPDIR:-/tmp}/smartshelf-tests.XXXXXXXX")"
trap 'rm -rf "$tmp"' EXIT
for test in row_controller row_experiments row_photo; do
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror \
    "tests/$test.cpp" SmartShelfRow/RowController.cpp SmartShelfRow/RowStrategy.cpp SmartShelfRow/RowPhoto.cpp \
    -o "$tmp/$test"
  "$tmp/$test"
  echo "PASS $test"
done
python3 -B -m unittest discover -s tests -p 'test_*.py'
