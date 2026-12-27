#!/bin/sh
# Checks src/loader/download.cpp under Wine: a real download from GitHub, with its redirects, and a local server that
# misbehaves. Needs mingw-w64, Wine with 32-bit programs, python3, openssl and the network.
# The certificate of the local server is made here and trusted only in this test's own Wine folder.
set -eu
cd "$(dirname "$0")"
O=$(mktemp -d)
SERVER=
trap '[ -z "$SERVER" ] || kill "$SERVER"; rm -rf "${O:?}"' EXIT
i686-w64-mingw32-g++ -std=c++20 -O1 -Wall -static -I../src/loader -I../src/shared download_test.cpp ../src/loader/download.cpp \
    -o "$O/download.exe" -lcrypt32
# Without the rest of the environment, because Wine 9 crashes if it is very long. Wine takes its proxy from http_proxy.
PROXY=${https_proxy:-${HTTPS_PROXY:-}}
wine_run() {
    env -i PATH="$PATH" HOME="$HOME" WINEPREFIX="$O/wine" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" \
        http_proxy="$PROXY" timeout 90 "$@"
}
wine_run wineboot -i > /dev/null 2>&1
FAILED=0
get() { wine_run wine "$O/download.exe" "$@" > "$O/out" 2> "$O/err"; }
good() {  # <what> <text that the file has> <arguments>
    what=$1; text=$2; shift 2
    if get "$@" && grep -q "$text" "$O/out"; then echo "PASS: $what"; else echo "FAILED: $what"; cat "$O/err" "$O/out"; FAILED=1; fi
}
refused() {  # <what> <text of the log> <arguments>
    what=$1; text=$2; shift 2
    if ! get "$@" && [ ! -s "$O/out" ] && grep -q "$text" "$O/err"; then
        echo "PASS: $what ($(grep download: "$O/err" | tr -d '\r'))"
    else
        echo "FAILED: $what"; cat "$O/err" "$O/out"; FAILED=1
    fi
}

REPO=/CodeEpsilon-5/BladeStrangersImprovementMod/releases/latest/download
good "a file of the latest release, through GitHub's redirects" "bsim-.*-source.zip" github.com 443 $REPO/SHA256SUMS.txt 4096
refused "a file that isn't there" "status 404" github.com 443 $REPO/not-there.txt 4096

PROXY=  # not for the local server
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -addext "subjectAltName=DNS:localhost" \
    -keyout "$O/key.pem" -out "$O/cert.pem" 2> /dev/null
python3 download_test_server.py "$O/cert.pem" "$O/key.pem" "$O/ports" &
SERVER=$!
i=0
while [ ! -s "$O/ports" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
read -r TLS PLAIN < "$O/ports"
refused "a certificate that nobody trusts" "sending failed" localhost "$TLS" /good 4096
refused "a server without HTTPS" "failed" localhost "$PLAIN" /good 4096

# From here on, the test trusts the server.
openssl x509 -in "$O/cert.pem" -outform DER -out "$O/cert.der"
CERT=Z:$O/cert.der
good "the same server once it is trusted" "^good$" localhost "$TLS" /good 4096 "$CERT"
good "a redirect to another HTTPS address" "^good$" localhost "$TLS" /redirect 4096 "$CERT"
refused "a certificate for another name" "failed" 127.0.0.1 "$TLS" /good 4096 "$CERT"
refused "a redirect to HTTP" "failed" localhost "$TLS" /downgrade 4096 "$CERT"
refused "a redirect to a file on this PC" "failed\|status 404" localhost "$TLS" /local 4096 "$CERT"
refused "endless redirects" "failed" localhost "$TLS" /loop 4096 "$CERT"
refused "an error page" "status 500" localhost "$TLS" /error 4096 "$CERT"
refused "a file that is one byte too big" "too big" localhost "$TLS" /good 4 "$CERT"
refused "a file without an end" "too big" localhost "$TLS" /endless 4096 "$CERT"
refused "a file that comes one byte at a time" "too slow" localhost "$TLS" /slow 4096 "$CERT"
if grep -q "^GET /good" "$O/ports.plain" 2> /dev/null; then echo "FAILED: something was asked without HTTPS"; FAILED=1; fi
exit $FAILED
