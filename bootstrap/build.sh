#!/usr/bin/env bash
set -euo pipefail

if (( $# < 1 )); then
    echo "usage: $0 OUTPUT_DIRECTORY [CXX ...] < generated-compiler.cpp" >&2
    exit 2
fi
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
output=$1
shift
if (( $# == 0 )); then
    set -- clang++
fi
parent=$(cd -- "$(dirname -- "$output")" && pwd)
output=$parent/$(basename -- "$output")
if [[ -e "$output" || -L "$output" ]]; then
    echo "output already exists: $output" >&2
    exit 1
fi

work=$(mktemp -d "$parent/.ion-build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
sdk=$work/sdk
mkdir "$sdk"
cp -R "$root/bootstrap/sdk" "$sdk/sdk"
cp "$root/bootstrap/ion_bootstrap.hpp" "$root/bootstrap/README.md" "$sdk/"

suffix=""
link=""
if [[ "$(uname -s)" == MINGW* || "$(uname -s)" == MSYS* ]]; then
    suffix=.exe
    link=-lshell32
fi
stage1=$work/stage1$suffix
ion=$sdk/ion$suffix
manifest=$root/ion.json
"$@" -x c -std=gnu11 -c "$root/ion_std/runtime.c" -o "$sdk/runtime.o"
"$@" -std=c++17 -fwrapv -Werror=return-type -I "$sdk" -x c++ - -x none "$sdk/runtime.o" ${link:+"$link"} -o "$stage1"
"$stage1" bootstrap "$manifest" "$ion" "$sdk" "$@"

for stage in "$stage1" "$ion"; do
    "$stage" compile "$manifest" > "$stage.cpp"
    "$stage" llvm "$manifest" "$stage.ll" "$sdk" "$@"
done
cmp "$stage1.cpp" "$ion.cpp"
cmp "$stage1.ll" "$ion.ll"
rm "$ion.cpp" "$ion.ll"

fixture=$root/tests/fixtures/std.ion
sample=$work/std$suffix
"$ion" build "$fixture" "$sample" "$sdk" "$@"
(
    cd "$work"
    printf 'е́🌍\r\n\n' | "$sample" > actual
    printf '6\ntrue\ntrue\n7\n1.5\n5\n7\n0\neof\n' > expected
    cmp expected actual
)
mv -- "$sdk" "$output"
