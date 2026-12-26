#!/bin/sh
# Builds the Creator 5 binary without the Ingenic toolchain: pip install ziglang==0.17.1
# Static, with musl. The stack size is the one of glibc's threads: /api/plugins needs more than musl's default.
set -eu
cd "$(dirname "$0")"
python3 -m ziglang cc -target mipsel-linux-musleabihf -mcpu=mips32r2+nan2008+fp64 -Os -std=gnu99 -Wall -Wextra -static -s \
    -Wl,--gc-sections -Wl,-z,stack-size=8388608 -ffunction-sections -fdata-sections -pthread -o ../bin/api-server-native src/*.c
