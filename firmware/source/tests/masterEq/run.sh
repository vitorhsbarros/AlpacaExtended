#!/bin/sh
# Builds and runs the master EQ and Bus Comp host tests with the system C++ compiler.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../core/libs/Audio"
out=$(mktemp -d)
c++ -std=c++17 -O2 -Wall -Wextra -I"$src" "$here/test_masterEq.cpp" "$src/masterEqDsp.cpp" "$src/masterDrive.cpp" -o "$out/test_masterEq"
"$out/test_masterEq"
c++ -std=c++17 -O2 -Wall -Wextra -I"$src" "$here/test_busComp.cpp" "$src/busComp.cpp" "$src/masterDrive.cpp" -o "$out/test_busComp"
"$out/test_busComp"
c++ -std=c++17 -O2 -Wall -Wextra -I"$src" "$here/test_stereo.cpp" "$src/masterStereo.cpp" -o "$out/test_stereo"
"$out/test_stereo"
