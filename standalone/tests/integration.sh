#!/bin/sh
# Script-mode tests for the standalone GSH (native built-ins only).
# Usage: standalone/tests/integration.sh [path/to/gsh-standalone]
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
gsh=${1:-$root/build/gsh-standalone}
work=$(cd "$(mktemp -d "${TMPDIR:-/tmp}/gsh-standalone.XXXXXX")" && pwd -P)
trap 'rm -rf "$work"' EXIT
failures=0

check() { # name expected-substring output
    case $3 in
        *"$2"*) echo "ok   $1" ;;
        *) echo "FAIL $1: expected '$2' in:"; printf '%s\n' "$3"; failures=$((failures + 1)) ;;
    esac
}

run() { (cd "$work" && printf '%s\n' "$@" | "$gsh" 2>&1); }

out=$(run 'mkdir -p a/b/c' 'touch a/b/c/file.txt' 'ls a/b/c')
check 'mkdir -p, touch and ls' 'file.txt' "$out"

out=$(run 'cp -r a copy' 'ls copy/b/c' 'cp a/b/c/file.txt copy/b/c/file.txt')
check 'cp -r copies trees' 'file.txt' "$out"
check 'cp refuses to overwrite' 'refusing to overwrite' "$out"

out=$(run 'mv copy moved' 'ls' 'rm -r moved' 'ls')
check 'mv renames' 'moved' "$out"

out=$(run 'cd a' 'pwd' 'cd -' 'pwd')
check 'cd and cd -' "$work" "$out"

out=$(run 'alias gsh_greet=echo' 'gsh_greet hello world' 'unalias gsh_greet' 'gsh_greet again')
check 'aliases expand' 'hello world' "$out"
check 'unalias removes' 'command not found' "$out"

out=$(run 'touch .hidden' 'alias ls="ls -a"' 'ls')
check 'self-referencing alias' '.hidden' "$out"

out=$(run 'rm -r /' 'rm -r ..' 'status')
check 'refuses removing the root' 'refus' "$out"

out=$(run 'no-such-program-gsh')
check 'reports unknown commands' 'command not found' "$out"

out=$(run 'll')
check 'built-in ll alias' 'a/' "$out"

(cd "$work" && printf 'exit 3\n' | "$gsh" >/dev/null 2>&1)
status=$?
[ "$status" -eq 3 ] && echo 'ok   exit status' || { echo "FAIL exit status: $status"; failures=$((failures + 1)); }

out=$("$gsh" -c 'echo one-shot' 2>&1)
check '-c runs one command' 'one-shot' "$out"

echo "$failures failure(s)"
[ "$failures" -eq 0 ]
