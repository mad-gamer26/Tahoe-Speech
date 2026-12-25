#!/bin/sh
# builds the loader against the patched Unicorn: UC=folder of the Unicorn source, already built (see ../build.sh)
set -e; cd "$(dirname "$0")"; L=$(ls "$UC"/build/*.a | grep -v 'libunicorn\.a'); RES=; PT=-lpthread; case "$CC" in *android*) PT=;; esac
case "$CC" in *mingw32-gcc*) ${CC%-gcc*}-windres tahoe.rc -O coff -o ../build/tahoe.res.o; RES=../build/tahoe.res.o;; esac   # the program's name and version, for Windows
${CC:-cc} -O2 -g -w -I"$UC/include" main.c kern.c mem.c native.c fetch.c snap.c win.c $RES "$UC/build/libunicorn.a" $L -lm $PT $LIBS -o "${OUT:-tahoe}"
