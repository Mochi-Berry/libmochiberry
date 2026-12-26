#!/bin/sh
ZIG="${ZIG:-/home/hatch/workspace/berrycrp/zig-x86_64-linux-0.17.1/zig}"
exec "$ZIG" c++ -target aarch64-macos "$@"
