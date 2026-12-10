#!/bin/sh
# Host test for the idle-synth sleep logic. Run from anywhere.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
CORE="$HERE/../../core"
mkdir -p /tmp/synthActivityStub
printf '#pragma once\n#define FEATURE_SYNTH\nstatic constexpr int kSynthParts = 4;\n' > /tmp/synthActivityStub/config.h
g++ -std=c++20 -Wall -I/tmp/synthActivityStub -I"$CORE/synth" "$HERE/test_synthActivity.cpp" -o /tmp/test_synthActivity
/tmp/test_synthActivity
