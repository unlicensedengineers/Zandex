#!/bin/sh
# The target runner of tools/build-rustc-zandex.sh: x.py's test steps hand it
# each test binary built for x86_64-unknown-zandex, which it keeps (in
# $STD_TESTS, default ~/rust-zandex/std-tests) instead of running, for
# tools/rust-zandex/run-std-tests.sh to run inside Zandex.
d="${STD_TESTS:-$HOME/rust-zandex/std-tests}"
mkdir -p "$d"
cp -f "$1" "$d/"
echo "collected $(basename "$1")"
