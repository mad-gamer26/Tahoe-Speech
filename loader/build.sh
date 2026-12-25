#!/bin/sh
# builds the loader against the patched Unicorn: UC=folder of the Unicorn source (already built)
cd "$(dirname "$0")"; UC=${UC:-../work/unicorn}; L=$(ls $UC/build/*.a | grep -v 'libunicorn.a')
case "$CC" in *mingw32-gcc*) ${CC%-gcc*}-windres tahoe.rc -O coff -o tahoe.res.o && RES=tahoe.res.o;; esac   # the program's name and version, for Windows
${CC:-cc} -O2 -g -w -I$UC/include main.c kern.c mem.c native.c arm.c fetch.c snap.c win.c $RES $UC/build/libunicorn.a $L -lm -lpthread $LIBS -o ${OUT:-tahoe}
