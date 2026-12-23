#!/bin/sh
# Installs what make_release.sh needs on Ubuntu 24.04. The compiler and its libraries have fixed versions,
# because other versions would give a different winmm.dll.
set -eu
SUDO=
[ "$(id -u)" = 0 ] || SUDO=sudo
GCC=13.2.0-6ubuntu1+26.1
$SUDO apt-get update -qq
$SUDO apt-get install -y -qq --no-install-recommends --allow-downgrades \
    gcc-mingw-w64-base="$GCC" \
    gcc-mingw-w64-i686-win32="$GCC" \
    gcc-mingw-w64-i686-win32-runtime="$GCC" \
    g++-mingw-w64-i686-win32="$GCC" \
    binutils-mingw-w64-i686=2.41.90.20240122-1ubuntu1+11.4 \
    mingw-w64-common=11.0.1-3build1 \
    mingw-w64-i686-dev=11.0.1-3build1 \
    cmake git ninja-build unzip zip
i686-w64-mingw32-g++ --version
