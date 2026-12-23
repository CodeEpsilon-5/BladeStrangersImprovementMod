#!/bin/sh
# Makes the release files: the player download, its source and the debug symbols.
# Usage: release/make_release.sh <output folder>. Stops if that already has this version.
# The mod is built from the unpacked source package itself, without the network, so that the two match.
# With the compiler from install_toolchain.sh, the same source always gives identical files.
# Needs mingw-w64, cmake, ninja, git and zip.
set -eu
umask 022
export LC_ALL=C TZ=UTC
export SOURCE_DATE_EPOCH=0  # or strip writes the current time into the DLLs
ROOT=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"
OUT=$(cd "$1" && pwd)
VERSION=$(sed -n 's/.*kLoaderVersion = "\(.*\)";/\1/p' "$ROOT/src/loader_version.h")
ROLLBACK=$(sed -n 's/.*kRollbackVersion = "\(.*\)";/\1/p' "$ROOT/src/rollback_version.h")
# The tag is v$VERSION+v$ROLLBACK, but GitHub may rename files that have a "+" in their name.
NAME=bsim-$VERSION-rollback-$ROLLBACK
if [ -e "$OUT/$NAME.zip" ] || [ -e "$OUT/$NAME-source.zip" ] || [ -e "$OUT/$NAME-symbols.zip" ]; then
    echo "$OUT already has files of $NAME" >&2
    exit 1
fi
TMP=$(mktemp -d)
trap 'rm -rf "${TMP:?}"' EXIT

# Zips a folder in $TMP, with the same order, dates and permissions every time.
pack() {
    cd "$TMP"
    find "$1" -exec touch -d 2026-01-01T00:00:00Z {} +
    chmod -R u=rwX,go=rX "$1"
    find "$1" -type f | sort | zip -q -X -@ "$OUT/$1.zip"
}

TOOLCHAIN=cmake/mingw-i686.cmake
SRC=$TMP/$NAME-source
mkdir "$SRC"

# Our own files. The rest are notes and tools for studying game.exe, which the build doesn't need.
cd "$ROOT"
cp -r CMakeLists.txt LICENSE LICENSE-EXCEPTION.txt LICENSES.txt README.md AGENTS.md CLAUDE.md bsrollback.ini \
    .gitignore .clang-tidy .github cheat-table cmake release src tests "$SRC/"
mkdir "$SRC/docs" "$SRC/tools"
cp docs/rematch.md "$SRC/docs/"
cp tools/gen_winmm_proxy.py tools/winmm_exports.txt tools/lint.py "$SRC/tools/"

# The libraries at the pinned versions, only the parts that are built. In a source package they are
# already in third_party.
LIBS=$ROOT/third_party
if [ ! -d "$LIBS" ]; then
    cmake -G Ninja -S "$ROOT" -B "$TMP/fetch" -DCMAKE_TOOLCHAIN_FILE="$ROOT/$TOOLCHAIN" > /dev/null
    LIBS=$TMP/libs
    mkdir "$LIBS"
    for lib in minhook gekkonet imgui; do mv "$TMP/fetch/_deps/$lib-src" "$LIBS/$lib"; done
fi
T=$SRC/third_party
mkdir -p "$T/minhook" "$T/gekkonet" "$T/imgui/backends"
(cd "$LIBS/minhook" && cp -r CMakeLists.txt LICENSE.txt cmake include src "$T/minhook/")
(cd "$LIBS/gekkonet" && cp -r CMakeLists.txt LICENSE "$T/gekkonet/" && mkdir -p "$T/gekkonet/GekkoLib/thirdparty" &&
    cd GekkoLib && cp -r CMakeLists.txt include src "$T/gekkonet/GekkoLib/" &&
    cp -r thirdparty/zpp "$T/gekkonet/GekkoLib/thirdparty/")
(cd "$LIBS/imgui" && cp LICENSE.txt ./*.cpp ./*.h "$T/imgui/" &&
    cp backends/imgui_impl_opengl3.cpp backends/imgui_impl_opengl3.h backends/imgui_impl_opengl3_loader.h \
        "$T/imgui/backends/")
pack "$NAME-source"

cd "$SRC"
cmake -G Ninja -B build -DCMAKE_TOOLCHAIN_FILE=$TOOLCHAIN -DCMAKE_BUILD_TYPE=Release -DBSR_TESTS=OFF \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    -DCMAKE_C_FLAGS="-g -ffile-prefix-map=$SRC=." -DCMAKE_CXX_FLAGS="-g -ffile-prefix-map=$SRC=." > /dev/null
cmake --build build > "$TMP/build.log" 2>&1 || { cat "$TMP/build.log"; exit 1; }
grep -A5 "warning:" "$TMP/build.log" || true

DL=$TMP/$NAME
SYM=$TMP/$NAME-symbols
mkdir -p "$DL/bsim" "$SYM"
for dll in winmm.dll bsim/bsim_rollback.dll; do
    i686-w64-mingw32-objcopy --only-keep-debug "build/$dll" "$SYM/$(basename "$dll").debug"
    i686-w64-mingw32-strip -o "$DL/$dll" "build/$dll"
done
cp LICENSE-EXCEPTION.txt LICENSES.txt release/bsrollback.ini "$DL/"
cp LICENSE "$DL/LICENSE.txt"
sed "s/@VERSION@/$VERSION/g; s/@ROLLBACK@/$ROLLBACK/g; s/@NAME@/$NAME/g" release/README.txt > "$DL/README.txt"
# Notepad on older Windows versions needs CRLF.
sed -i 's/\r*$/\r/' "$DL"/*.txt "$DL"/*.ini
pack "$NAME"
pack "$NAME-symbols"
cd "$OUT" && sha256sum "$NAME.zip" "$NAME-source.zip" "$NAME-symbols.zip" > SHA256SUMS.txt
cat SHA256SUMS.txt
