#!/bin/bash
# build.sh : builds ttshost, the small Mac program that the loader runs and that talks to Apple's engines, for Intel and ARM.
# Needs a Mac with Xcode's command line tools and the SDK of macOS 26 or newer. ttshost itself is in this folder ready-made, for those without a Mac.
set -e; cd "$(dirname "$0")"; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT; mkdir $w/TextToSpeech.swiftmodule
for A in x86_64 arm64; do T="-target $A-apple-macos26.0"; sed "s/x86_64-apple/$A-apple/" TextToSpeech.swiftmodule/x86_64-apple-macos.swiftinterface > $w/TextToSpeech.swiftmodule/$A-apple-macos.swiftinterface
swiftc -O -parse-as-library -module-name voicehelp $T -I "$w" -c voice.swift -o "$w/voice.o"; cc -O1 -w -fobjc-arc $T -c ttshost.m -o "$w/ttshost.o"
# a list of the names that voice.swift uses from Apple's framework, so that the linker knows where they are
U=$(nm -u "$w/voice.o" | grep 12TextToSpeech | sed 's/ //g; s/.*/"&"/' | paste -sd, -)
printf -- "--- !tapi-tbd\ntbd-version: 4\ntargets: [ $A-macos ]\ninstall-name: '/System/Library/PrivateFrameworks/TextToSpeech.framework/Versions/A/TextToSpeech'\nexports:\n  - targets: [ $A-macos ]\n    symbols: [ $U ]\n...\n" > "$w/TextToSpeech.tbd"
swiftc $T "$w/ttshost.o" "$w/voice.o" "$w/TextToSpeech.tbd" -framework Foundation -framework AVFAudio -framework AudioToolbox -framework CoreAudio -lAppleArchive -larchive -o "$w/ttshost.$A"; done
lipo -create "$w/ttshost.x86_64" "$w/ttshost.arm64" -output "${1:-ttshost}"
