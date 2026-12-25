#!/bin/bash
# build.sh: makes the Android app with the plain SDK tools. Run "build.sh android" first, then "build.sh app".
# KEYSTORE and KEYPASS name your own signing key; without them a test key is made in the folder "build".
set -e; cd "$(dirname "$0")"; K=${ANDROID_HOME:-$HOME/Library/Android/sdk}; B=$(ls -d "$K"/build-tools/* | sort -V | tail -1); J=$(ls -d "$K"/platforms/android-*/android.jar | sort -V | tail -1); O=../build/app
[ -f ../build/libtahoe.so ] || { echo "build/libtahoe.so is missing. Build it first with: build.sh android"; exit 1; }
rm -rf $O; mkdir -p $O/{res,cls,apk/lib/arm64-v8a,assets/guest}
for f in ttshost links.txt apple-root.pem siri-request.json; do cp ../loader/guest/$f $O/assets/guest/; done; cp ../nvda/addon/synthDrivers/_tahoeVoices.json $O/assets/voices.json; cp ../LICENSE $O/assets/
"$B/aapt2" compile --dir res -o $O/res.zip; "$B/aapt2" link -o $O/a.apk -I "$J" --manifest AndroidManifest.xml -A $O/assets $O/res.zip
javac -nowarn -source 11 -target 11 -classpath "$J" -d $O/cls src/speech/tahoe/*.java
"$B/d8" --release --min-api 26 --lib "$J" --output $O/apk $(find $O/cls -name '*.class'); cp ../build/libtahoe.so $O/apk/lib/arm64-v8a/
(cd $O/apk && zip -qr ../a.apk classes.dex lib); "$B/zipalign" -P 16 -f 4 $O/a.apk $O/b.apk
if [ -z "$KEYSTORE" ]; then KEYSTORE=../build/test.jks; KEYPASS=testkey; [ -f $KEYSTORE ] || keytool -genkeypair -keystore $KEYSTORE -storepass $KEYPASS -alias test -keyalg RSA -keysize 3072 -validity 20000 -dname "CN=Test"; fi
export KEYPASS; "$B/apksigner" sign --ks "$KEYSTORE" --ks-pass env:KEYPASS --out ../ready/TahoeSpeech.apk $O/b.apk; rm -f ../ready/TahoeSpeech.apk.idsig
