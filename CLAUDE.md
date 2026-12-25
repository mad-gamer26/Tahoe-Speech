# Tahoe Speech — contributor & agent guide

Tahoe Speech is a loader that runs the **unmodified** macOS Tahoe speech engines
(Eloquence, Vocalizer, MacinTalk, Siri) on Windows, Linux, Android and any Mac, plus an
NVDA add-on and an Android TTS engine. See README.md for what it is and how to use it.

## Apple's files are never in this repository
The engines, voices, dyld caches and `.pack` files are Apple's; users supply them from
their own macOS installer. **Never commit any of them, nor any signing key.** `.gitignore`
enforces this. The `loader/guest/native.*.sites` file and the `maker/*` block lists ARE
committed on purpose — they are small derived metadata, not Apple's code.

## Layout
- `loader/` — the C loader (`main.c`, `kern.c`, `mem.c`, `native.c`, `arm.c`, `fetch.c`, …)
  and the Apple-facing guest host `guest/ttshost.m`. `loader/build.sh` builds one binary
  against a prebuilt patched Unicorn.
- `nvda/addon/` — the NVDA add-on (Python).
- `android/` — the Android app and TTS engine (Java).
- `maker/` — `make-tahoe-folder.sh` builds the Apple folder / `Tahoe.zip` from an installer.
- `tools/` — helper scripts (sites files, dyld-cache maths).
- `unicorn.sh` — fetches Unicorn 2.1.4, applies `loader/unicorn-avx`, builds it.
- `build.sh` — top level: `build.sh mac|linux|windows|android|app|addon`; results land in `ready/`.

## Building
Use the top-level `build.sh <part>` (it calls `unicorn.sh` and `loader/build.sh` as needed):
`mac` → `ready/tahoe-mac` (universal); `linux` → `ready/tahoe-linux-{x64,arm64}`;
`windows` (mingw-w64) → `ready/tahoe.exe`; `android` (NDK) → `build/libtahoe.so`, then
`app` → `ready/TahoeSpeech.apk` (sign with your own keystore); `addon` (after `windows`)
→ `ready/tahoeSpeech-<version>.nvda-addon`.

## Conventions
- The loader runs Apple's code directly on x86-64 and arm64e hosts, and under the patched
  Unicorn elsewhere. Keep both paths in step; guard arch-specific code (`if(arm)` /
  `#ifdef __aarch64__`).
- No neural or natural Siri voices are offered; Siri "Standard"/"Standard High" are kept.
- Shipped binaries must not embed a build-machine username.

## Testing
Build a part, point `TAHOE_ROOT` at an imported Tahoe folder, then e.g.
`ready/tahoe-mac voices` or `... speak "Reed" out.wav "Hello."`.
`TAHOE_LOG=1` surfaces Apple's own log; `TAHOE_CPU=emulate` forces the Unicorn path.
