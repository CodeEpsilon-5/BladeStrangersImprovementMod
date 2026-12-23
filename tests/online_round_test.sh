#!/bin/sh
# Builds and runs the online round test. Needs a build folder, for GekkoNet's source.
# Any argument makes it print what the mod would log.
set -e
cd "$(dirname "$0")/.."
G=build/_deps/gekkonet-src/GekkoLib
O=$(mktemp -d)
F="-std=c++20 -O1 -g -w -I$G/include -I$G/include/private -I$G/thirdparty -I$G/thirdparty/zpp -DGEKKONET_NO_ASIO -DGEKKONET_STATIC"
g++ -Itests/stub -Isrc/shared -Isrc/extensions/rollback $F -DWHO=0 -Dbsr=bsr_0 -c tests/online_round_pc.cpp -o "$O/0.o"
g++ -Itests/stub -Isrc/shared -Isrc/extensions/rollback $F -DWHO=1 -Dbsr=bsr_1 -c tests/online_round_pc.cpp -o "$O/1.o"
g++ $F tests/online_round_test.cpp "$O/0.o" "$O/1.o" $G/src/*.cpp -o "$O/test"
"$O/test" "$@"
rm -r "$O"
