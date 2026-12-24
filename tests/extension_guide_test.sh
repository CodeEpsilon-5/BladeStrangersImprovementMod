#!/bin/sh
# Checks docs/extensions.md against the interface: the number at the top, that the example compiles, and that it
# has the two exports, and that links inside the guide work. Needs mingw-w64.
# Usage: extension_guide_test.sh [output DLL]
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
GUIDE=$ROOT/docs/extensions.md
O=$(mktemp -d)
trap 'rm -rf "${O:?}"' EXIT
DLL=${1:-$O/example.dll}
HEADER=$(sed -n 's/^constexpr uint32_t kBsimInterface = \(.*\);/\1/p' "$ROOT/src/shared/bsim_extension.h")
if ! grep -qE "^\*\*Interface version: $HEADER\*\*" "$GUIDE"; then
    echo "docs/extensions.md isn't for interface $HEADER" >&2
    exit 1
fi
sed -n '/^```cpp$/,/^```$/{/^```/!p}' "$GUIDE" > "$O/example.cpp"
i686-w64-mingw32-g++ -std=c++20 -O2 -Wall -Wextra -Werror -shared -static -I"$ROOT/src/shared" "$O/example.cpp" -o "$DLL"
# Links inside the guide.
grep -o '](#[a-z-]*)' "$GUIDE" | sort -u | tr -d ']()#' | while read -r link; do
    sed -n 's/^##* //p' "$GUIDE" | tr 'A-Z ' 'a-z-' | tr -cd 'a-z\n-' | grep -qx -- "$link" || { echo "No part #$link" >&2; exit 1; }
done
for name in BsimExtensionDeclaration BsimLoad; do
    i686-w64-mingw32-objdump -p "$DLL" | grep -qw "$name" || { echo "The example doesn't export $name" >&2; exit 1; }
done
echo PASS
