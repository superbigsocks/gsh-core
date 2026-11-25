#!/bin/sh
# Tests for the macOS GSH (persistent zsh backend).
# Usage: macos/tests/integration.sh [path/to/gsh]
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
gsh=${1:-$root/build/gsh}
failures=0

check() { # name expected-substring output
    case $3 in
        *"$2"*) echo "ok   $1" ;;
        *) echo "FAIL $1: expected '$2' in:"; printf '%s\n' "$3"; failures=$((failures + 1)) ;;
    esac
}

out=$(printf '%s\n' 'x=42' 'f() { echo "func $1 $x"; }' 'f arg' | "$gsh" 2>&1)
check 'state persists between lines' 'func arg 42' "$out"

out=$(printf '%s\n' 'cd /usr' 'gsh pwd' 'gsh cd /tmp' 'pwd' | "$gsh" 2>&1)
check 'zsh cd is visible to gsh' '/usr' "$out"
check 'gsh cd is visible to zsh' '/tmp' "$out"

out=$(printf '%s\n' 'for i in 1 2' 'do echo loop$i' 'done' | "$gsh" 2>&1)
check 'continuation lines' 'loop2' "$out"

out=$(printf '%s\n' 'false' 'status' | "$gsh" 2>&1)
check 'status reports the last exit code' '1' "$out"

printf 'exit 7\n' | "$gsh" >/dev/null 2>&1
status=$?
[ "$status" -eq 7 ] && echo 'ok   exit status' || { echo "FAIL exit status: $status"; failures=$((failures + 1)); }

out=$("$gsh" -c 'echo $((6*7)); exit 4' 2>&1)
status=$?
check '-c runs through zsh' '42' "$out"
[ "$status" -eq 4 ] && echo 'ok   -c exit status' || { echo "FAIL -c exit status: $status"; failures=$((failures + 1)); }

out=$("$gsh" --backend native -c 'echo native' 2>&1)
check '--backend native' 'native' "$out"

leftover=$(ls "${TMPDIR:-/tmp}" | grep '^gsh-zsh\.' || true)
[ -z "$leftover" ] && echo 'ok   temporary files removed' || { echo "FAIL leftover: $leftover"; failures=$((failures + 1)); }

if command -v python3 >/dev/null 2>&1; then
    python3 "$root/macos/tests/interactive.py" "$gsh" || failures=$((failures + 1))
fi

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
