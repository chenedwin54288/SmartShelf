#!/usr/bin/env bash
# No device, camera, live network or Arduino toolchain required.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d "${TMPDIR:-/tmp}/smartshelf-tests.XXXXXXXX")"
trap 'rm -rf "$tmp"' EXIT
for test in row_controller row_experiments row_photo row_selection; do
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror \
    "tests/$test.cpp" SmartShelfRow/RowController.cpp SmartShelfRow/RowStrategy.cpp SmartShelfRow/RowPhoto.cpp \
    -o "$tmp/$test"
  "$tmp/$test"
  echo "PASS $test"
done
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -Itests/boot \
  tests/row_startup.cpp SmartShelfRow/RowMode.cpp -o "$tmp/row_startup"
"$tmp/row_startup"
echo "PASS row_startup"
python3 -B -m unittest discover -s tests -p 'test_*.py'
