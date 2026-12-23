#!/bin/sh
# Loads winmm.dll and bsim_rollback.dll the way the game does, under Wine, in a stand-in for the game.
# Usage: loader_test.sh <decrypted game.exe> <build folder> [output folder]
# Checks a normal start, a missing, broken, older and newer rollback DLL, rollback switched off, and the example of
# docs/extensions.md in place of the rollback. The pictures of the menu in the output folder are for looking at. Needs mingw-w64, python3, Xvfb and Wine with 32-bit
# programs and OpenGL.
set -e
GAME=$(realpath "$1"); BUILD=$(realpath "$2")
O=${3:-$(mktemp -d)}; mkdir -p "$O"; O=$(realpath "$O")
cd "$(dirname "$0")/loader"
CXX="i686-w64-mingw32-g++ -std=c++20 -O1 -w -shared -static"
python3 make_host.py "$GAME" "$O/game.exe"
$CXX driver.cpp -o "$O/driver.dll" -lopengl32 -lgdi32
$CXX steam_api.cpp -o "$O/steam_api.dll"
$CXX -DINTERFACE=1000 other_interface.cpp -o "$O/newer.dll"
$CXX -DINTERFACE=0 other_interface.cpp -o "$O/older.dll"
../extension_guide_test.sh "$O/guide.dll" rollback > /dev/null  # the only id that winmm.dll loads
echo "not a DLL" > "$O/broken.dll"
PREFIX=${WINEPREFIX:-$O/wine}
# Without the rest of the environment, because Wine 9 crashes if it is very long.
wine_run() {
    env -i PATH="$PATH" HOME="$HOME" WINEDEBUG=-all WINEDLLOVERRIDES="winmm=n,b;mscoree,mshtml=" \
        WINEPREFIX="$PREFIX" CASE="$CASE" timeout 120 xvfb-run -a -s "-screen 0 1280x720x24" wine "$@"
}
FAILED=0
for CASE in normal missing broken older newer off guide; do
    D=$O/$CASE
    mkdir -p "$D/bsim"
    cp "$O/game.exe" "$O/driver.dll" "$O/steam_api.dll" "$BUILD/winmm.dll" "$D/"
    printf '[netplay]\nmax_rollback=5\n' > "$D/bsrollback.ini"
    case $CASE in
        normal) cp "$BUILD/bsim/bsim_rollback.dll" "$D/bsim/" ;;
        off) cp "$BUILD/bsim/bsim_rollback.dll" "$D/bsim/"; printf '[general]\nstate=0\n' >> "$D/bsrollback.ini" ;;
        missing) ;;
        *) cp "$O/$CASE.dll" "$D/bsim/bsim_rollback.dll" ;;
    esac
    echo "$CASE:"
    (cd "$D" && wine_run game.exe) || { echo "  FAILED"; FAILED=1; }
    for dll in winmm.dll bsim/bsim_rollback.dll; do
        # Nothing is loaded in these cases, so there is nothing to log.
        case $CASE,$dll in missing,bsim/* | broken,bsim/* | off,bsim/*) continue ;; esac
        HASH=$(sha256sum "$D/$dll" | cut -d' ' -f1)
        grep -q "$(basename "$dll"): SHA-256 $HASH" "$D/bsrollback.log" ||
            { echo "  FAILED: the log has another SHA-256 for $dll"; FAILED=1; }
    done
done
exit $FAILED
