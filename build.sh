#!/bin/bash
# 交叉编译：给 armv7 Android 一个静态 musl 二进制，零依赖，塞进盒子就能跑
# 需要 zig（pip install ziglang 即可，无需 NDK）
set -e
cd "$(dirname "$0")"
ZIG=${ZIG:-zig}
command -v $ZIG >/dev/null || ZIG=$(python3 -c "import ziglang,os;print(os.path.join(os.path.dirname(ziglang.__file__),'zig'))")
mkdir -p bin
$ZIG cc -target arm-linux-musleabihf -mcpu=generic+v7a -static -Os -s -o bin/printd src/printd.c
$ZIG cc -target arm-linux-musleabihf -mcpu=generic+v7a -static -Os -s -o bin/usbprobe src/usbprobe.c
ls -l bin/
