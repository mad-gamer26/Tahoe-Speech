# Tahoe Speech

Tahoe Speech runs the speech engines of macOS Tahoe (Eloquence, Vocalizer, MacinTalk and Siri) on Windows, Linux, Android and any Mac. It comes as:

- a command-line program for every system
- an NVDA add-on for Windows
- a text-to-speech engine for Android 8 or newer (64-bit ARM)

This is an independent project. It is not made, endorsed or supported by Apple.

## Apple's files are not included

This repository holds only the loader and the programs around it. The engines and voices belong to Apple. You have to supply them yourself, from Apple's own macOS installer, and whether you may use them this way depends on Apple's licence and the law where you live. Please do not share those files, or post links to them in the issues here.

On a Mac with about 45 GB of free space, this makes the folder and a zip file of it:

    maker/make-tahoe-folder.sh --zip

It downloads the installer from Apple (18 GB), checks Apple's signature and keeps the parts that speech uses, about 1.2 GB. The files in it are Apple's own, unchanged.

- **NVDA add-on:** in NVDA's settings, open Tahoe Speech and press "Import Tahoe.zip" or "Import from link".
- **Android:** open Tahoe Speech and choose "Import Tahoe.zip" or "Import from link".
- **Command line:** run `ready/import-tahoe.sh Tahoe.zip` on a Mac or Linux. On Windows, unpack the zip and set `TAHOE_ROOT` to the Tahoe folder.

Import only files you trust: they hold programs that will run on your device.

## Using it

    ready/tahoe-mac voices
    ready/tahoe-mac speak "Reed" hello.wav "Hello there."
    ready/tahoe-mac download macintalk.en-US.Vicki.enhanced

The programs are `tahoe-mac`, `tahoe.exe`, `tahoe-linux-x64` and `tahoe-linux-arm64`. [docs/USING.txt](docs/USING.txt) explains every command and setting, and the `serve` mode for use from other programs.

A new Mac's 180 voices work straight away. The enhanced, premium and standard Siri voices can be downloaded from Apple. Neural and natural Siri voices are left out, because they are far too slow.

## Building

    ./build.sh mac        # on a Mac
    ./build.sh linux      # on Linux
    ./build.sh windows    # on Linux, with mingw-w64
    ./build.sh addon      # the NVDA add-on, after "windows"
    ./build.sh android    # needs the Android NDK
    ./build.sh app        # the Android app, after "android"

You need a C compiler, cmake, python3 and curl. The first build also downloads and builds Unicorn 2.1.4. The results go in `ready`. The app is signed with a test key unless you set `KEYSTORE` and `KEYPASS`.

`loader/guest/ttshost` is a small Mac program, included ready-made so that you can build without a Mac. `loader/guest/build.sh` builds it from the source beside it.

## How it works

- **Loader** (`loader`): loads Mac programs and Apple's shared library into memory, and answers the calls they make to the macOS kernel. It is written in C.
- **Direct running:** on Intel and AMD computers with Windows or Linux, Apple's code runs directly on the processor. This needs AVX2, FMA and BMI, and macOS 26.7.3 or 26.7.5. `native.*.sites` lists the addresses that need care in those two builds; `tools` makes that list for other builds.
- **Translation:** everywhere else the code goes through the [Unicorn Engine](https://www.unicorn-engine.org). `loader/unicorn-avx` adds AVX, AVX2, FMA and F16C to it.
- **Guest program** (`loader/guest`): runs inside the loader and asks Apple's engines to speak.
- **Folder maker** (`maker`): takes the speech files out of Apple's installer.

## Limits

- Siri voices take several seconds to start where the code is translated, such as on phones and Macs.
- Other versions of macOS Tahoe may work, but only by translation, so more slowly.
- Windows Defender has once mistaken a build of `tahoe.exe` for malware.

## Licence

GNU General Public License, version 2: see [LICENSE](LICENSE). The programs contain the Unicorn Engine, which has the same licence.

Apple, macOS and Siri are trademarks of Apple Inc. Other names belong to their owners.
