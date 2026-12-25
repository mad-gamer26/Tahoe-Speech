#!/bin/bash
# make-tahoe-folder.sh [--links] [--full] [--zip] [InstallAssistant.pkg | big Tahoe folder]
# Makes the "Tahoe" folder for Tahoe Speech from Apple's own macOS installer: the speech files of a brand-new Mac,
# unchanged. Runs on a Mac and needs nothing but macOS. Without a file name it first downloads macOS Tahoe 26.7.5
# from Apple (18 GB). Needs about 45 GB of free space while it works. The result is about 1.2 GB: of Apple's
# 5.8 GB engine library, only the parts that speech uses are kept.
# Given a complete Tahoe folder made earlier, it makes the small one from that, and leaves the big one alone.
# --links  also make the folder's Mac shortcuts. The loader needs them on a Mac or Linux; Windows and Android do not.
# --full   keep the whole engine library (6.5 GB)
# --zip    also make Tahoe.zip, for the Android app
set -e -o pipefail
URL='https://swcdn.apple.com/content/downloads/56/25/142-76409-A_12GDBACTIY/h1z8je5npxmtjlll9qr3pnc4gsm5b6dnmf/InstallAssistant.pkg'
here=$(cd "$(dirname "$0")" && pwd); out="$PWD/Tahoe"; say() { echo "$*"; }
[ -e "$out" ] && { say "There is already a Tahoe folder here. Move it away first."; exit 1; }
w="$PWD/Tahoe work files"; mkdir "$w"
done_() { for m in "$w/cryptex" "$w/cryptex-arm" "$w/support"; do [ -d "$m" ] && hdiutil detach -quiet "$m" 2>/dev/null; done; rm -rf "$w"; }
trap done_ EXIT
mount_() { mkdir -p "$2"; hdiutil attach -quiet -readonly -nobrowse -noautoopen -noverify -mountpoint "$2" "$1" 2>/dev/null; }
links= full= zipit=; while :; do case $1 in --links) links=1;; --full) full=1;; --zip) zipit=1;; --*) say "Unknown option: $1"; exit 1;; *) break;; esac; shift; done
pack_arch() { # RAW BLOCKS PACK DYLDDIR : if this architecture's raw library is present and not yet packed, keep only the blocks speech uses
  local raw=$1 bl=$2 pk=$3 d=$4 r=0
  [ -f "$d/dyld_shared_cache_$raw" ] || return 0; [ -f "$d/$pk" ] && return 0
  say "Keeping the parts of the $raw engine library that speech uses"; "$here/pack" "$d" "$here/$bl" "$w/pack.$raw" || r=$?
  case $r in 0) rm "$d"/dyld_shared_cache_$raw*; mv "$w/pack.$raw" "$d/$pk";; 3) say "This is another version of macOS than the $raw block list expects, so that whole library is kept.";; *) exit 1;; esac; }
finish() { # FOLDER : keep the parts of the engine library that speech uses, add the shortcuts, and put the folder in place
  local d=$1/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld
  # Pack both architectures the folder holds: Intel first (its raw files go away, so the packer then sees only the ARM ones), then ARM.
  if [ -z "$full" ]; then pack_arch x86_64h speech-blocks.txt speech-library.pack "$d"; pack_arch arm64e speech-blocks-arm.txt speech-library-arm.pack "$d"; fi
  if [ -n "$links" ]; then while IFS=$'\t' read -r a b; do mkdir -p "$1$(dirname "$a")"; [ -L "$1$a" ] || ln -s "$b" "$1$a"; done < "$here/links.txt"; fi
  mkdir "$w/plain"; COPYFILE_DISABLE=1 tar -C "$1" -cf - . | tar -C "$w/plain" --nopreserveHFSCompression -xf -; rm -rf "$1" # macOS keeps some files compressed, and some other systems then copy them as empty
  mv "$w/plain" "$out"; v=$(plutil -extract ProductVersion raw "$out/System/Library/CoreServices/SystemVersion.plist")
  if [ -n "$zipit" ]; then say "Making Tahoe.zip"; (cd "$(dirname "$out")" && rm -f Tahoe.zip && find Tahoe -type f ! -name .DS_Store | zip -q -6 -@ Tahoe.zip); fi
  say "Done. The Tahoe folder holds the speech files of macOS $v and takes $(find "$out" -type f -exec stat -f %z {} + | awk '{s+=$1} END {printf "%d", s/1e6}') MB. For NVDA, copy it into NVDA's configuration folder."; }
pkg=$1
if [ -d "$pkg" ]; then [ -f "$pkg/usr/lib/dyld" ] || { say "This is not a Tahoe folder."; exit 1; }; say "Copying the folder"; mkdir "$w/new"; (cd "$pkg" && find . -type f ! -name .DS_Store | sed 's/^..//') | sort > "$w/have"; sort "$here/files.txt" > "$w/want"
  comm -12 "$w/have" "$w/want" > "$w/copy"; sed -n '/^System.Library.Speech.*/p;/dyld_shared_cache_x86_64h/p;/dyld_shared_cache_arm64e/p;/speech-library.pack/p;/speech-library-arm.pack/p' "$w/have" >> "$w/copy"; sort -u "$w/copy" | (cd "$pkg" && cpio -pdm --quiet "$w/new" 2>/dev/null); finish "$w/new"; exit; fi
if [ -z "$pkg" ]; then pkg="$PWD/InstallAssistant.pkg"; say "Downloading macOS Tahoe from Apple. This is 18 GB."; curl -fL -C - --progress-bar -o "$pkg" "$URL"; fi
pkg=$(cd "$(dirname "$pkg")" && pwd)/$(basename "$pkg")
say "Checking Apple's signature"; pkgutil --check-signature "$pkg" | grep -q 'signed Apple Software' || { say "This file is not signed by Apple."; exit 1; }
say "Opening the installer"; (cd "$w" && xar -xf "$pkg" SharedSupport.dmg); mount_ "$w/SharedSupport.dmg" "$w/support"
zip=$(find "$w/support" -name '*.zip' -size +4G | head -1); [ -n "$zip" ] || { say "No system was found in this installer."; exit 1; }
cd "$w"; P=AssetData/payloadv2; unzip -Z1 "$zip" "$P/payload.*" | grep -E 'payload\.[0-9]+$' > parts
say "Unpacking the engine library"; unzip -qjo "$zip" $P/links.txt $P/image_patches/cryptex-system-x86_64
"$here/imagepatch" cryptex-system-x86_64 cryptex.dmg >/dev/null; rm cryptex-system-x86_64; mount_ cryptex.dmg "$w/cryptex"
# the same installer also holds the ARM (Apple Silicon) library, so Tahoe Speech works on Apple Silicon Macs, Android phones and ARM Linux as well
if unzip -qjo "$zip" $P/image_patches/cryptex-system-arm64e 2>/dev/null; then "$here/imagepatch" cryptex-system-arm64e cryptex-arm.dmg >/dev/null; rm cryptex-system-arm64e; mount_ cryptex-arm.dmg "$w/cryptex-arm"; else say "This installer has no ARM library; making an Intel-only folder."; fi
# Apple stores equal files once: "=" names the one that is stored, "+" the others
awk -F'\n' 'NR==FNR{need[$0]=1;next} /^=/{l=substr($0,2);next} /^\+/{f=substr($0,2); if(f in need) print l "\t" f}' "$here/files.txt" links.txt > copies
{ cat "$here/files.txt"; cut -f1 copies; } | sort -u > wanted
say "Unpacking the voices"; mkdir all; export zip w
xargs -P4 -n1 bash -c 'n=$(basename "$0"); mkdir "t.$n"; unzip -p "$zip" "$0" | aa extract -d "t.$n" -include-path-list wanted' < parts
for d in t.payload.*; do cp -Rc "$d/" all/; rm -rf "$d"; done
while IFS=$'\t' read -r a b; do mkdir -p "all/$(dirname "$b")"; cp -cp "all/$a" "all/$b"; done < copies
lost=0; mkdir new; while read -r f; do t=${f/System\/Library\/Templates\/Data\/System\/Library\/Speech/System/Library/Speech}
  if [ -f "all/$f" ]; then mkdir -p "new/$(dirname "$t")"; mv "all/$f" "new/$t"; else lost=$((lost+1)); say "Not in this version of macOS: $f"; fi; done < "$here/files.txt"
d=new/System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld; mkdir -p "$d"; say "Copying the engine library"; cp cryptex/System/Library/dyld/dyld_shared_cache_x86_64h* "$d/"
[ -d "$w/cryptex-arm" ] && cp "$w"/cryptex-arm/System/Library/dyld/dyld_shared_cache_arm64e* "$d/"
finish "$w/new"; [ $lost = 0 ] || say "$lost files were not found."
