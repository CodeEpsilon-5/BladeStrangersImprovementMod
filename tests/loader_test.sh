#!/bin/sh
# Loads winmm.dll and its extensions the way the game does, under Wine, in a stand-in for the game.
# Usage: loader_test.sh <decrypted game.exe> <build folder> [output folder]
# Checks a normal start, a missing, locked, unloadable, broken, older and newer rollback DLL, rollback switched off,
# many extensions at once with files that must be left out, one that crashes the game while it starts, and damaged
# hitbox data, and the display settings, together with all the other extensions of this repository.
# The pictures of the menu in the output folder are for looking at.
# The build needs -DBSR_TESTS=OFF, because the probes of test builds can take a function that one of the test's extensions
# hooks. It also needs the names of its functions, so the DLLs of a release don't work: those are without them.
# Needs mingw-w64, python3, Xvfb and Wine with 32-bit programs and OpenGL.
set -e
GAME=$(realpath "$1"); BUILD=$(realpath "$2")
O=${3:-$(mktemp -d)}; mkdir -p "$O"; O=$(realpath "$O")
cd "$(dirname "$0")/loader"
CXX="i686-w64-mingw32-g++ -std=c++20 -O1 -w -shared -static"
python3 make_host.py "$GAME" "$O/game.exe"
# Where winmm.dll has the functions of ImGui that the menu is made of. The driver finds what to click on with them.
BASE=$(i686-w64-mingw32-objdump -p "$BUILD/winmm.dll" | awk '$1 == "ImageBase" { print $2 }')
i686-w64-mingw32-nm "$BUILD/winmm.dll" > "$O/functions.txt" 2>&1
menu_function() {  # <name for the driver> <the function's name in the DLL>
    ADDRESS=$(awk -v name="$2" '$3 == name { print $1 }' "$O/functions.txt")
    [ -n "$ADDRESS" ] || { echo "winmm.dll doesn't have the name of ImGui's function $2" >&2; exit 1; }
    echo "constexpr uint32_t $1 = 0x$ADDRESS - 0x$BASE;"
}
{
    echo "namespace menu {"
    menu_function kTab __ZN5ImGui12BeginTabItemEPKcPbi
    menu_function kCheckbox __ZN5ImGui8CheckboxEPKcPb
    menu_function kEntry __ZN5ImGui10SelectableEPKcbiRK6ImVec2
    menu_function kSlider __ZN5ImGui9SliderIntEPKcPiiiS1_i
    menu_function kList __ZN5ImGui10BeginComboEPKcS1_i
    menu_function kPartStart __ZN5ImGui14GetItemRectMinEv
    menu_function kPartEnd __ZN5ImGui14GetItemRectMaxEv
    menu_function kPartVisible __ZN5ImGui13IsItemVisibleEv
    menu_function kWidthBesideLabel __ZN5ImGui13CalcItemWidthEv
    echo "}"
} > "$O/menu_functions.h"
$CXX -I"$O" driver.cpp -o "$O/driver.dll" -lopengl32 -lgdi32
$CXX steam_api.cpp -o "$O/steam_api.dll"
$CXX -DINTERFACE=1000 other_interface.cpp -o "$O/newer.dll"
$CXX -DINTERFACE=1 other_interface.cpp -o "$O/older.dll"
echo "not a DLL" > "$O/broken.dll"
mkdir -p "$O/dlls"
../extension_guide_test.sh "$O/dlls/example.dll" > /dev/null
make_extension() {  # <file> <id> <gameplay> <switching> [option]
    $CXX -DID="\"$2\"" -DGAMEPLAY="$3" -DSWITCHING="$4" $5 test_extension.cpp -o "$O/$1"
}
make_extension dlls/Alpha.dll alpha kUnchanged kAnytime
make_extension dlls/copy.dll alpha kUnchanged kAnytime
make_extension dlls/beta.dll beta kUnchanged kRestart
make_extension dlls/changes.dll changes kChanged kAnytime
make_extension dlls/false_rollback.dll rollback kUnchanged kAnytime
make_extension dlls/trainer.dll trainer kOffline kAnytime '-DFUNCTION=kUpdateDevice -DLIST=&Choose'
make_extension dlls/stuck.dll stuck kOffline kAnytime "-DSTUCK -DFUNCTION=kJoystickRefresh"
# Names that don't fit their setting.
make_extension dlls/wrong_count.dll wrongcount kUnchanged kAnytime '-DNAMES={"list",kNames,2}'
make_extension dlls/wrong_key.dll wrongkey kUnchanged kAnytime '-DNAMES={"other",kNames,3}'
make_extension dlls/wrong_twice.dll twice kUnchanged kAnytime '-DNAMES={"list",kNames,3},{"list",kNames,3}'
# A list without a function.
make_extension dlls/wrong_list.dll wronglist kUnchanged kAnytime -DLIST=nullptr
make_extension crash.dll crash kUnchanged kAnytime -DCRASH
cp "$O/steam_api.dll" "$O/dlls/other.dll"
echo "notes" > "$O/dlls/readme.txt"
# The headers of a 64-bit DLL.
python3 - "$O/dlls/Alpha.dll" "$O/dlls/long.dll" << 'END'
import struct, sys
data = bytearray(open(sys.argv[1], "rb").read())
nt = struct.unpack_from("<I", data, 0x3C)[0]
struct.pack_into("<H", data, nt + 4, 0x8664)
struct.pack_into("<H", data, nt + 24, 0x20B)
open(sys.argv[2], "wb").write(data)
END
PREFIX=${WINEPREFIX:-$O/wine}
# Without the rest of the environment, because Wine 9 crashes if it is very long.
# Without Wine's debugger, which can hang after a crash.
wine_run() {
    env -i PATH="$PATH" HOME="$HOME" WINEDEBUG=-all WINEDLLOVERRIDES="winmm=n,b;mscoree,mshtml,winedbg.exe=" \
        WINEPREFIX="$PREFIX" CASE="$CASE" timeout 120 xvfb-run -a -s "-screen 0 ${SCREEN}x24" wine "$@"
}
FAILED=0
for CASE in normal missing blocked refused broken older newer off many crash crashed loading display; do
    D=$O/$CASE
    E=$D/bsim/extensions
    SCREEN=1280x720; [ "$CASE" != display ] || SCREEN=1920x1080
    [ "$CASE" != crashed ] || cp -r "$O/crash" "$D"  # the start after the crash
    mkdir -p "$E"
    cp "$O/game.exe" "$O/driver.dll" "$O/steam_api.dll" "$BUILD/winmm.dll" "$D/"
    [ "$CASE" = crashed ] || printf '[netplay]\nmax_rollback=5\n[menu]\ncheck_updates=0\n' > "$D/bsrollback.ini"
    ROLLBACK=$BUILD/bsim/extensions/bsim_rollback.dll
    case $CASE in
        normal) cp "$ROLLBACK" "$E/" ;;
        off) cp "$ROLLBACK" "$E/"; printf '[general]\nstate=0\n' >> "$D/bsrollback.ini" ;;
        missing) cp "$ROLLBACK" "$D/bsim/" ;;
        display) cp "$BUILD"/bsim/extensions/*.dll "$E/"
            printf '[extension.display]\nsize=2\nsharp=1\n' >> "$D/bsrollback.ini" ;;
        many) cp "$ROLLBACK" "$O"/dlls/* "$E/" ;;
        crash) cp "$ROLLBACK" "$O/crash.dll" "$E/" ;;
        crashed) ;;
        blocked|loading) cp "$ROLLBACK" "$E/" ;;
        # A valid extension that Windows can't load: it needs a DLL that isn't there.
        refused) sed 's/KERNEL32\.dll/KERNELXX.dll/' "$ROLLBACK" > "$E/bsim_rollback.dll" ;;
        *) cp "$O/$CASE.dll" "$E/bsim_rollback.dll" ;;
    esac
    echo "$CASE:"
    if [ "$CASE" = crash ]; then
        # The next case checks that the game starts again.
        if (cd "$D" && wine_run game.exe) > /dev/null 2>&1 || ! grep -q "crash: loaded" "$D/bsrollback.log"; then
            echo "  FAILED: this should have crashed"; FAILED=1
        else
            echo "  PASS"
        fi
        continue
    fi
    if [ "$CASE" = loading ]; then
        # Loads hitboxes, and then crashes. The log says which of them changed since then.
        (cd "$D" && wine_run game.exe) || true
        sed '1,/CRASH: access violation (write 0x2)/d' "$D/bsrollback.log" > "$D/after_crash"
        if grep -q "  cut.rbox at .*: same as when it was loaded" "$D/after_crash" &&
            grep -q "  c.rbox at .*: CHANGED after it was loaded" "$D/after_crash" &&
            grep -q "  second.rbox at .*: same as when it was loaded" "$D/after_crash" &&
            ! grep -q "good_fighter.rbox\|first.rbox" "$D/after_crash"; then
            echo "  PASS"
        else
            echo "  FAILED"; FAILED=1
        fi
        continue
    fi
    (cd "$D" && wine_run game.exe) || { echo "  FAILED"; FAILED=1; }
    # The log has the hash of every DLL that could be loaded, also if it wasn't.
    (cd "$D" && sha256sum winmm.dll; [ "$CASE" = off ] || [ "$CASE" = blocked ] || find bsim/extensions -name "*.dll" -exec sha256sum {} +) |
        while read -r hash dll; do
            grep -q "$(basename "$dll"): SHA-256 $hash" "$D/bsrollback.log" || echo "$dll"
        done > "$D/wrong_hashes"
    [ ! -s "$D/wrong_hashes" ] || { echo "  FAILED: the log has another SHA-256 for"; cat "$D/wrong_hashes"; FAILED=1; }
done
exit $FAILED
