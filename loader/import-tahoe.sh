#!/bin/sh
# import-tahoe.sh Tahoe.zip-or-link [FOLDER] : puts Apple's files in place for the loader, on Linux or a Mac.
# FOLDER is "original" beside this folder unless you name another.
set -e
here=$(cd "$(dirname "$0")" && pwd); z=$1; to=${2:-$(dirname "$here")/original}
case $z in http://*|https://*) link=$z; z=$to.zip.part;; *) link=; [ -f "$z" ] || { echo "Use: import-tahoe.sh Tahoe.zip, or a link to the file"; exit 1; };; esac
command -v unzip >/dev/null || { echo "This needs the program unzip."; exit 1; }
[ -e "$to" ] && { echo "There is already a folder $to. Move it away first."; exit 1; }
if [ -n "$link" ]; then command -v curl >/dev/null || { echo "This needs the program curl."; exit 1; }; mkdir -p "$(dirname "$to")"
  [ "$(cat "$z.link" 2>/dev/null)" = "$link" ] || rm -f "$z"; echo "$link" > "$z.link"; echo "Downloading"; r=
  curl -fL --connect-timeout 20 -C - --progress-bar -o "$z" "$link" || r=$?; [ -z "$r" ] || unzip -tqq "$z" >/dev/null 2>&1 || { case $r in 22|3|5|6|7) echo "The link could not be opened."; exit 1;; esac; echo "The download did not finish. Run the same command again to go on from there."; exit 1; }
  [ "$(head -c 2 "$z")" = PK ] || { rm -f "$z" "$z.link"; echo "This link does not lead to a zip file. It has to be a direct link to the file."; exit 1; }
fi
echo "Unpacking"; rm -rf "$to.new"; mkdir -p "$to.new"; trap 'rm -rf "$to.new"' EXIT
unzip -q "$z" -d "$to.new" || { echo "This is not a zip file, or it is damaged."; exit 1; }; new=$to.new/Tahoe
[ -f "$new/usr/lib/dyld" ] || { echo "This zip file does not hold the Tahoe folder."; exit 1; }
tab=$(printf '\t'); while IFS="$tab" read -r a b; do mkdir -p "$new$(dirname "$a")"; [ -e "$new$a" ] || [ -L "$new$a" ] || ln -s "$b" "$new$a"; done < "$here/guest/links.txt"
mv "$new" "$to"; [ -z "$link" ] || rm -f "$z" "$z.link"; echo "Done. Apple's files are in $to"
