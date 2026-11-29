#!/bin/sh
set -eu

ZIG="${1:-zig}"

"$ZIG" cc \
  -target x86_64-linux-gnu \
  -Os -mavx2 -msse4.2 -mcrc32 -std=c11 \
  -fPIC -shared -nostdlib -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-plt -fno-asynchronous-unwind-tables \
  -fno-ident -fvisibility=hidden -w \
  -Wno-unknown-attributes -Wno-unused-label \
  -Wl,--gc-sections,-z,now,-s -DOUT_CAP=524544 \
  -DUSE_MAP_SHARED -DUSE_INPUT_LAZY -DUSE_INPUT_WILLNEED \
  -DUSE_MMAP_WORKSPACE -DUSE_OUTPUT_FALLOCATE -DUSE_EMIT16 \
  src/leviet_native.c -o d.node

sha256sum d.node
