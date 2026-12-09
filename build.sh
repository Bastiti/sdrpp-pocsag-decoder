#!/bin/bash
# Builds the offline decoder and the tests (the SDR++ module itself is built with CMake, see README).
set -e
cd "$(dirname "$0")"
mkdir -p build
g++ -O2 -std=c++17 -Wall -Wextra -Icore cli/pocsag_cli.cpp core/pocsag.cpp -o build/pocsag_cli
g++ -O2 -std=c++17 -Wall -Wextra -Icore tests/test_pocsag.cpp core/pocsag.cpp -o build/test_pocsag
echo "built build/pocsag_cli and build/test_pocsag"
