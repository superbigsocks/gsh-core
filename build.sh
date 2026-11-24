#!/bin/sh
# Builds the macOS frontend (build/gsh, backed by zsh) and the standalone
# frontend (build/gsh-standalone). Pass --test to also run the tests.
set -eu
root=$(cd "$(dirname "$0")" && pwd)
build="$root/build"
cc=${CC:-cc}
flags="-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -I$root/core/include"
mkdir -p "$build/obj"
objects=""
for source in "$root"/core/src/*.c; do
    object="$build/obj/$(basename "$source" .c).o"
    $cc $flags -c "$source" -o "$object"
    objects="$objects $object"
done
$cc $flags $objects "$root/standalone/src/main.c" -o "$build/gsh-standalone"
if [ "$(uname -s)" = Darwin ]; then
    $cc $flags -I"$root/macos/src" $objects "$root/macos/src/main.c" "$root/macos/src/zsh_backend.c" \
        -o "$build/gsh"
fi

if [ "${1:-}" = --test ]; then
    $cc $flags "$build/obj/core.o" "$root/core/tests/test_core.c" -o "$build/gsh-tests"
    $cc $flags $objects "$root/core/tests/test_shell.c" -o "$build/gsh-shell-tests"
    "$build/gsh-tests"
    "$build/gsh-shell-tests"
    "$root/standalone/tests/integration.sh" "$build/gsh-standalone"
    if [ -x "$build/gsh" ]; then "$root/macos/tests/integration.sh" "$build/gsh"; fi
fi
echo "Built in $build"
