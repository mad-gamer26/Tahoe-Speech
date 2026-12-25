#!/bin/bash
# build.sh : builds ttshost, the small Mac program that the loader runs and that talks to Apple's engines.
# Needs a Mac with Xcode's command line tools and the SDK of macOS 26 or newer. ttshost itself is in this folder ready-made, for those without a Mac.
set -e; cd "$(dirname "$0")"; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT; T="-target x86_64-apple-macos26.0"
swiftc -O -parse-as-library -module-name voicehelp $T -I . -c voice.swift -o "$w/voice.o"; cc -O1 -w -fobjc-arc $T -c ttshost.m -o "$w/ttshost.o"
# a list of the names that voice.swift uses from Apple's framework, so that the linker knows where they are
U=$(nm -u "$w/voice.o" | grep 12TextToSpeech | sed 's/ //g; s/.*/"&"/' | paste -sd, -)
printf -- "--- !tapi-tbd\ntbd-version: 4\ntargets: [ x86_64-macos ]\ninstall-name: '/System/Library/PrivateFrameworks/TextToSpeech.framework/Versions/A/TextToSpeech'\nexports:\n  - targets: [ x86_64-macos ]\n    symbols: [ $U ]\n...\n" > "$w/TextToSpeech.tbd"
swiftc $T "$w/ttshost.o" "$w/voice.o" "$w/TextToSpeech.tbd" -framework Foundation -framework AVFAudio -framework AudioToolbox -framework CoreAudio -lAppleArchive -larchive -o "${1:-ttshost}"
