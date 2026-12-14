#!/bin/sh
set -eu
DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$DIR/../.." && pwd)

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"$ROOT/ext/ESP8266SdFatWrapper/src" \
    "$DIR/test_extent_map.cpp" \
    -o /tmp/test_extent_map
/tmp/test_extent_map
