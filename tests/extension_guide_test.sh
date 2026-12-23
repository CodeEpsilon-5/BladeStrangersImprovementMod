#!/bin/sh
# Checks docs/extensions.md against the interface: the number at the top, that the example compiles, and that it
# exports the two functions. Needs mingw-w64.
# Usage: extension_guide_test.sh [output DLL] [id for the example]
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
GUIDE=$ROOT/docs/extensions.md
O=$(mktemp -d)
trap 'rm -rf "${O:?}"' EXIT
DLL=${1:-$O/example.dll}
HEADER=$(sed -n 's/^constexpr uint32_t kBsimInterface = \(.*\);/\1/p' "$ROOT/src/shared/bsim_extension.h")
if ! grep -qxF "**Interface version: $HEADER**" "$GUIDE"; then
    echo "docs/extensions.md isn't for interface $HEADER" >&2
    exit 1
fi
sed -n '/^```cpp$/,/^```$/{/^```/!p}' "$GUIDE" | sed "s/id = \"example\"/id = \"${2:-example}\"/" > "$O/example.cpp"
i686-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -Werror -shared -static -I"$ROOT/src/shared" "$O/example.cpp" -o "$DLL"
for name in BsimInterface BsimLoad; do
    i686-w64-mingw32-objdump -p "$DLL" | grep -qw "$name" || { echo "The example doesn't export $name" >&2; exit 1; }
done
echo PASS
