#!/bin/bash
# unicorn.sh DIR [cmake options] : fetch Unicorn 2.1.4, add AVX to it (loader/unicorn-avx) and build it in DIR
set -e; here=$(cd "$(dirname "$0")" && pwd); d=$1; shift; [ -f "$d/build/libunicorn.a" ] && exit 0
t=$here/build/unicorn-2.1.4.tar.gz; mkdir -p "$here/build" "$d"
[ -f "$t" ] || { curl -fL --progress-bar -o "$t.part" https://github.com/unicorn-engine/unicorn/archive/refs/tags/2.1.4.tar.gz; mv "$t.part" "$t"; }
[ -f "$d/CMakeLists.txt" ] || tar -xzf "$t" -C "$d" --strip-components 1
python3 "$here/loader/unicorn-avx/patch.py" "$d"
cmake -S "$d" -B "$d/build" -DCMAKE_BUILD_TYPE=Release -DUNICORN_ARCH=x86 -DBUILD_SHARED_LIBS=OFF -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF -DCMAKE_C_FLAGS="-ffile-prefix-map=$d=unicorn" "$@"
cmake --build "$d/build" -j "${JOBS:-4}"
