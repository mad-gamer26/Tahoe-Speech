#!/bin/bash
# pack.sh: put the Windows loader into the add-on and make the add-on file. Run "build.sh windows" first, then "build.sh addon".
set -e; cd "$(dirname "$0")"; [ -f ../ready/tahoe.exe ] || { echo "ready/tahoe.exe is missing. Build it first with: build.sh windows"; exit 1; }
rm -rf ../build/addon; cp -R addon ../build/addon; cd ../build/addon; mkdir -p loader/guest; cp ../../ready/tahoe.exe loader/; cp ../../loader/guest/{ttshost,native.*.sites,links.txt,apple-root.pem,siri-request.json} loader/guest/; cp ../../LICENSE loader/GPL-2.0.txt
find . -name __pycache__ -prune -exec rm -rf {} + ; find . -name .DS_Store -delete; v=$(sed -n 's/^version = //p' manifest.ini); rm -f ../../ready/tahoeSpeech-$v.nvda-addon; python3 -m zipfile -c ../../ready/tahoeSpeech-$v.nvda-addon *
