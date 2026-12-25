#!/bin/bash
# build.sh mac|linux|windows|android|addon|app : builds one part; the results go in the folder "ready"
#   mac      on a Mac with Xcode's command line tools and cmake: ready/tahoe-mac, for Apple silicon and Intel
#   linux    on Linux, with gcc and cmake: ready/tahoe-linux-x64 or tahoe-linux-arm64, for the processor it runs on
#   windows  on Linux, with mingw-w64 and cmake: ready/tahoe.exe
#   android  the loader for Android phones; needs the Android NDK: build/libtahoe.so
#   app      the Android app, after "android"; needs the Android SDK and Java: ready/TahoeSpeech.apk
#   addon    the NVDA add-on, after "windows": ready/tahoeSpeech-VERSION.nvda-addon
# JOBS=N sets how many files are compiled at once (4).
set -e; cd "$(dirname "$0")"; here=$PWD; mkdir -p build ready/guest
cp loader/guest/{ttshost,native.*.sites,links.txt,apple-root.pem,siri-request.json} ready/guest/; cp loader/import-tahoe.sh LICENSE ready/; cp docs/USING.txt ready/README.txt
case $1 in
mac)
  for a in arm64 x86_64; do u=$here/build/unicorn-mac-$a; printf '#!/bin/sh\nexec cc -arch %s -mmacosx-version-min=11.0 "$@"\n' $a > build/cc-$a; chmod +x build/cc-$a
    ./unicorn.sh "$u" -DCMAKE_C_COMPILER="$here/build/cc-$a" -DCMAKE_OSX_ARCHITECTURES=$a -DCMAKE_SYSTEM_NAME=Darwin -DCMAKE_SYSTEM_PROCESSOR=$a
    CC="$here/build/cc-$a" UC=$u OUT=../build/tahoe-$a sh loader/build.sh; done
  lipo -create build/tahoe-arm64 build/tahoe-x86_64 -output ready/tahoe-mac; strip -x ready/tahoe-mac 2>/dev/null || true; codesign -s - -f ready/tahoe-mac;;
linux)
  case $(uname -m) in x86_64) n=x64;; aarch64|arm64) n=arm64;; *) echo "No support for this processor."; exit 1;; esac
  ./unicorn.sh "$here/build/unicorn-linux"; UC=$here/build/unicorn-linux LIBS=-static OUT=../ready/tahoe-linux-$n sh loader/build.sh; strip ready/tahoe-linux-$n;;
windows)
  X=x86_64-w64-mingw32; C=$X-gcc; command -v $X-gcc-posix >/dev/null && C=$X-gcc-posix
  ./unicorn.sh "$here/build/unicorn-windows" -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=AMD64 -DCMAKE_C_COMPILER=$C -DCMAKE_RC_COMPILER=$X-windres
  CC=$C UC=$here/build/unicorn-windows LIBS="-static -lws2_32 -lshell32 -ladvapi32" OUT=../ready/tahoe.exe sh loader/build.sh; $X-strip ready/tahoe.exe;;
android)
  N=${ANDROID_NDK_HOME:-$(ls -d "${ANDROID_HOME:-$HOME/Library/Android/sdk}"/ndk/* 2>/dev/null | tail -1)}; [ -d "$N" ] || { echo "Set ANDROID_NDK_HOME to the Android NDK."; exit 1; }
  u=$here/build/unicorn-android; ./unicorn.sh "$u" -DCMAKE_TOOLCHAIN_FILE="$N/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-26 -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON
  B=$(echo "$N"/toolchains/llvm/prebuilt/*/bin)
  CC="$B/aarch64-linux-android26-clang -fPIE -pie -Wl,-z,max-page-size=16384" UC=$u OUT=../build/libtahoe.so sh loader/build.sh; "$B/llvm-strip" build/libtahoe.so;;
app) bash android/build.sh;;
addon) bash nvda/pack.sh;;
*) sed -n '2,9s/^# \{0,1\}//p' build.sh; exit 1;;
esac
ls -l ready
