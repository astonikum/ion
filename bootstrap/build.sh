#!/usr/bin/env bash
set -euo pipefail

if (( $# < 1 )); then
    echo "usage: $0 OUTPUT_DIRECTORY [CC ...]" >&2
    exit 2
fi
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
output=$1
shift

suffix=
libraries=(-lm -pthread)
case $(uname -s) in
    MINGW*|MSYS*|CYGWIN*)
        suffix=.exe
        libraries=(-lshell32)
        if (( $# == 0 )); then set -- zig cc; fi
        ;;
esac
if (( $# == 0 )); then set -- clang; fi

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
cp -R "$root/ion_std" "$root/compiler" "$sdk/"
cp "$root/bootstrap/README.md" "$sdk/"

seed=$work/ion-seed$suffix
stage1=$work/stage1$suffix
ion=$sdk/ion$suffix
manifest=$root/ion.json
"$@" -std=gnu11 -O2 -c "$root/ion_std/runtime.c" -o "$sdk/runtime.o"
"$@" -std=gnu11 "$root/bootstrap/seed.c" "$sdk/runtime.o" "${libraries[@]}" -o "$seed"
"$seed" "$manifest" > "$work/seed.ll"
"$@" -Wno-override-module "$work/seed.ll" "$sdk/runtime.o" "${libraries[@]}" -o "$stage1"
"$stage1" bootstrap "$manifest" "$ion" "$sdk" "$@"

"$stage1" compile "$manifest" > "$work/stage1.ll"
"$ion" llvm "$manifest" "$work/stage2.ll"
grep -q '^define i32 @main(' "$work/stage2.ll"
cmp "$work/seed.ll" "$work/stage1.ll"
cmp "$work/stage1.ll" "$work/stage2.ll"

bash "$root/tests/native.sh" "$ion" "$work" "$sdk" "$@"
mv -- "$sdk" "$output"
