#!/bin/sh
# Fetch the game data the FREEDOOM app runs, into vendor/ (git ignores it):
#   Freedoom 0.13.0, the free game data for the engine (https://freedoom.github.io, BSD-style licence, see
#   vendor/COPYING.txt): freedoom1.wad from the release archive, checked against its SHA-256.
# The engine source is in the repository (engine/, see engine/ORIGIN.md).
set -e
cd "$(dirname "$0")"
WAD_SHA=7323bcc168c5a45ff10749b339960e98314740a734c30d4b9f3337001f9e703d
mkdir -p vendor
if [ ! -f vendor/freedoom1.wad ]; then
    T=$(mktemp -d)
    curl -sL -o "$T/freedoom.zip" https://github.com/freedoom/freedoom/releases/download/v0.13.0/freedoom-0.13.0.zip
    unzip -q -o "$T/freedoom.zip" -d "$T"
    cp "$T/freedoom-0.13.0/freedoom1.wad" "$T/freedoom-0.13.0/COPYING.txt" vendor/
    rm -rf "$T"
fi
echo "$WAD_SHA  vendor/freedoom1.wad" | shasum -a 256 -c -
