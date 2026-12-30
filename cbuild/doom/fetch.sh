#!/bin/sh
# Fetch what the FREEDOOM app is built from, into vendor/ (git ignores it):
#   - doomgeneric, the GPL-2 engine source arranged for porting (https://github.com/ozkl/doomgeneric), at the commit
#     this port was written against;
#   - Freedoom 0.13.0, the free game data for that engine (https://freedoom.github.io, BSD-style licence, see
#     vendor/COPYING.txt): freedoom1.wad, checked against its SHA-256.
set -e
cd "$(dirname "$0")"
ENGINE_COMMIT=e257a09527062bfb986b6e5e0780839b6cbd5b71
WAD_SHA=7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d
mkdir -p vendor
if [ ! -d vendor/doomgeneric/doomgeneric ]; then
    git clone https://github.com/ozkl/doomgeneric.git vendor/doomgeneric
    git -C vendor/doomgeneric checkout -q $ENGINE_COMMIT
fi
if [ ! -f vendor/freedoom1.wad ]; then
    T=$(mktemp -d)
    curl -sL -o "$T/freedoom.zip" https://github.com/freedoom/freedoom/releases/download/v0.13.0/freedoom-0.13.0.zip
    unzip -q -o "$T/freedoom.zip" -d "$T"
    cp "$T/freedoom-0.13.0/freedoom1.wad" "$T/freedoom-0.13.0/COPYING.txt" vendor/
    rm -rf "$T"
fi
echo "$WAD_SHA  vendor/freedoom1.wad" | shasum -a 256 -c -
