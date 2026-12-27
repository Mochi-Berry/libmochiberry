#!/bin/sh
# Build the example end to end:
#   1. compile the native module (vendor/memcore)
#   2. install both vendor packages through TGPM
#   3. print the lockfile so the routing is visible
#
# Needs MOCHIBERRY_DIR pointing at an engine checkout with
# build_manual/libmbjs.a, and a built takegawa on PATH (or set TGPM).
set -e
cd "$(dirname "$0")"

: "${MOCHIBERRY_DIR:?set MOCHIBERRY_DIR to the MochiBerry engine checkout}"
TG="${TG:-takegawa}"

echo "== building the native module =="
sh vendor/memcore/build.sh

echo "== installing =="
rm -rf node_modules mochi_modules package-lock.json
"$TG" add file:./vendor/memcore
"$TG" add file:./vendor/leftpad

echo "== lockfile =="
"$TG" resolve
"$TG" ci

echo "== done =="
