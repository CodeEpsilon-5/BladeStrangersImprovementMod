#!/bin/sh
# Builds and runs the spectator stream test. Usage: spectators_test.sh <decrypted game.exe> [v]
# Needs g++ with 32-bit support (g++-multilib).
set -e
GAME=$(realpath "$1"); shift
cd "$(dirname "$0")/.."
O=$(mktemp -d)
g++ -m32 -std=c++20 -O1 -g -w -fpie -pie -Itests/stub tests/spectators_test.cpp src/spectators.cpp -o "$O/test"
"$O/test" "$GAME" "$@"
rm -r "$O"
