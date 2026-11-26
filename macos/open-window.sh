#!/bin/sh
set -eu

if [ "$#" -ne 0 ]; then
    echo "Usage: $0" >&2
    exit 2
fi

root=$(cd "$(dirname "$0")/.." && pwd)
gsh="$root/build/gsh"
if [ ! -x "$gsh" ]; then
    echo "GSH not found at $gsh; run ./build.sh from the repository root first." >&2
    exit 1
fi

osascript - "$gsh" <<'APPLESCRIPT'
on run argv
    tell application "Terminal"
        do script "exec " & quoted form of (item 1 of argv)
        activate
    end tell
end run
APPLESCRIPT
