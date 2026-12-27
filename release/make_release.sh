#!/bin/sh
# Makes the release files: the player download, its source, the debug symbols, the release notes and versions.txt.
# Usage: release/make_release.sh <output folder> [rc.<number>]. Stops if that already has this version.
# With rc.1 and so on, they are the files of a release candidate. That only changes names and texts, not the DLLs.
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
VERSION=$(sed -n 's/.*kLoaderVersion = "\(.*\)";/\1/p' "$ROOT/src/loader/loader_version.h")
# Each has its DLL in bsim/extensions, and its version in <name>_version.h.
EXTENSIONS="rollback display drawing training recorder viewer"
version_of() {
    sed -n 's/.*k[A-Za-z]*Version = "\(.*\)";/\1/p' "$ROOT/src/extensions/$1/$1_version.h"
}
ROLLBACK=$(version_of rollback)
CANDIDATE=${2:-}
case $CANDIDATE in
    "" | rc.[1-9]*) ;;
    *) echo "$CANDIDATE isn't like rc.1" >&2; exit 1 ;;
esac
TAG=v$VERSION+v$ROLLBACK${CANDIDATE:+-$CANDIDATE}
# Without the "+" of the tag: GitHub renames files that have special characters in their name.
NAME=bsim-$VERSION-rollback-$ROLLBACK${CANDIDATE:+-$CANDIDATE}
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
cp docs/rematch.md docs/extensions.md docs/performance.md docs/replays.md docs/training.md "$SRC/docs/"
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
mkdir -p "$DL/bsim/extensions" "$SYM"
for dll in winmm.dll $(printf 'bsim/extensions/bsim_%s.dll ' $EXTENSIONS); do
    i686-w64-mingw32-objcopy --only-keep-debug "build/$dll" "$SYM/$(basename "$dll").debug"
    i686-w64-mingw32-strip -o "$DL/$dll" "build/$dll"
done
cp LICENSE-EXCEPTION.txt LICENSES.txt release/bsrollback.ini "$DL/"
cp LICENSE "$DL/LICENSE.txt"
fill_in() {
    sed "s/@VERSION@/$VERSION/g; s/@ROLLBACK@/$ROLLBACK/g; s/@NAME@/$NAME/g; s/@TAG@/$TAG/g" "$1"
}
fill_in release/README.txt > "$DL/README.txt"
# Notepad on older Windows versions needs CRLF.
sed -i 's/\r*$/\r/' "$DL"/*.txt "$DL"/*.ini
pack "$NAME"
pack "$NAME-symbols"
cd "$OUT" && sha256sum "$NAME.zip" "$NAME-source.zip" "$NAME-symbols.zip" > SHA256SUMS.txt
cat SHA256SUMS.txt

# The mod reads this file from the latest release when the game starts, to tell the player about an update. All older
# versions of the mod read it too, so its name and its format have to stay: see src/loader/released_versions.h.
{
    echo "bsim-versions 1"
    echo "winmm $VERSION"
    for name in $EXTENSIONS; do echo "$name $(version_of "$name")"; done
} > "$OUT/versions.txt"

# The log of the mod has the same hashes, so they tell which release or candidate somebody played.
hash_of() {
    sha256sum "$DL/$1" | cut -d ' ' -f 1
}
cd "$SRC"
{
    echo "| \`winmm.dll\` | $VERSION | \`$(hash_of winmm.dll)\` |"
    for name in $EXTENSIONS; do
        echo "| \`bsim_$name.dll\` | $(version_of "$name") | \`$(hash_of "bsim/extensions/bsim_$name.dll")\` |"
    done
} > "$TMP/dlls"
fill_in release/NOTES.md |
    sed -e "/^@DLLS@$/{r $TMP/dlls" -e 'd;}' |
    if [ -n "$CANDIDATE" ]; then
        sed '/^<!-- candidate/d; /^candidate -->/d'
    else
        sed '/^<!-- candidate/,/^candidate -->/d'
    fi > "$OUT/NOTES.md"
