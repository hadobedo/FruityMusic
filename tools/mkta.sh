#!/bin/sh
# mkta.sh - write src/inet/net/trust_anchors.h: the root certificates internet radio trusts, as BearSSL trust anchors.
# Run in WSL / Linux: it builds BearSSL's brssl tool for this PC and reads the roots from the ca-certificates package.
# All of Mozilla's list: stations are on every kind of server.
set -e
cd "$(dirname "$0")/.."
D=/usr/share/ca-certificates/mozilla; O=src/inet/net/trust_anchors.h
mkdir -p build/host
[ -x build/host/brssl ] || cc -O1 -w -Ivendor/bearssl/inc -Ivendor/bearssl/src -o build/host/brssl vendor/bearssl/tools/*.c vendor/bearssl/src/*.c vendor/bearssl/src/*/*.c
{
    echo "// trust_anchors.h - the root certificates internet radio trusts (made by tools/mkta.sh: don't edit)."
    echo "// All of Mozilla's list, from ca-certificates $(dpkg-query -W -f='${Version}' ca-certificates)."
    echo '#include "bearssl.h"'
    build/host/brssl ta $D/*.crt
} > $O.tmp
mv $O.tmp $O
echo "$O: $(grep -c 'BR_KEYTYPE' $O) anchors"
