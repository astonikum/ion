#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "$0")/.." && pwd)
compiler=$1
work=$2
sdk=$3
shift 3

suffix=
case $(uname -s) in MINGW*|MSYS*|CYGWIN*) suffix=.exe ;; esac

sample=$work/std$suffix
"$compiler" build "$root/tests/fixtures/std.ion" "$sample" "$sdk" "$@"
(
    cd "$work"
    printf 'е́🌍\r\n\n' | "$sample" > actual
    printf '6\ntrue\ntrue\n7\n1.5\n5\n7\n0\neof\n' > expected
    cmp expected actual
)

project="$work/project with spaces"
mkdir -p "$project"/{app,base,left,right}/src "$project/base/src/math"
printf '\357\273\277{"name":"base","kind":"lib"}\n' > "$project/base/ion.json"
printf 'public export math; public use math.increment;\n' > "$project/base/src/lib.ion"
printf 'public export offset; public i32 increment(i32 n) { return n + offset.one() }\n' > "$project/base/src/math.ion"
printf 'public i32 one() { return 1 }\ni32 private() { return 0 }\n' > "$project/base/src/math/offset.ion"
printf '{"name":"left","kind":"lib","dependencies":{"base":{"path":"../base"}}}\n' > "$project/left/ion.json"
printf 'import base as b; public i32 value() { return b.increment(20) }\n' > "$project/left/src/lib.ion"
printf '{"name":"right","kind":"lib","dependencies":{"base":{"path":"../base"}}}\n' > "$project/right/ion.json"
printf 'import base.math as m; public i32 value() { return m.increment(20) }\n' > "$project/right/src/lib.ion"
manifest="$project/app/ion.json"
printf '{"name":"app","entry":"src/тест.ion","dependencies":{"left":{"path":"../left"},"right":{"path":"../right"}}}\n' > "$manifest"
cat > "$project/app/src/тест.ion" <<'ION'
import left
import right
import std.array
import std.io
import std.process

int pick(bool condition) {
    int value
    if (condition) { value = 20 }
    else { value = 21 }
    return value
}

int consume(move int value) { return value }

i32 main() {
    int owned = pick(false)
    if (consume(move owned) != 21 || pick(true) != 20) { return 1 }
    switch (pick(true)) {
        default: return 1
        case 20: {}
    }
    i32[2] values = {left.value(), right.value()}
    mut i32 sum = 0
    foreach (i32 value in values) { sum += value }
    for (mut i32 i = 0; i < 2; i++) { sum += 1 }
    foreach (i32 value in 0..2) { sum -= value + 1 }
    if (sum != 41) { return 1 }
    switch (array.get(process.args(), 1)) {
        case ok(arg): if (arg == "тест с пробелами") { io.println("ready") }
                      else { return 1 }
        case error(err): return 1
    }
    return 0
}
ION

app="$work/app$suffix"
"$compiler" build --profile=release "$manifest" "$app" "$sdk" "$@"
"$compiler" run "$manifest" "$app" "$sdk" "$@" -- 'тест с пробелами' > "$work/app.out"
printf 'ready\n' > "$work/app.expected"
cmp "$work/app.expected" "$work/app.out"
"$compiler" compile "$manifest" > "$work/app.ll"
"$compiler" llvm "$manifest" "$work/app-emitted.ll"
cmp "$work/app.ll" "$work/app-emitted.ll"
grep -q '^define i32 @main(' "$work/app.ll"
[[ $(grep -c '^define internal i32 @ion\.[0-9][0-9]*\.increment(' "$work/app.ll") == 1 ]]

# Expected failures must be diagnosed by the public CLI.
reject() {
    local reason=$1
    shift
    if "$compiler" "$@" > "$work/rejected" 2>&1; then
        printf 'Expected an error from ion %s\n' "$*" >&2
        exit 1
    fi
    if ! grep -Fq "$reason" "$work/rejected"; then
        printf 'Expected diagnostic: %s\n' "$reason" >&2
        cat "$work/rejected" >&2
        exit 1
    fi
}

reject 'only valid for build' run "$manifest" --profile=debug
reject 'unknown profile' build "$manifest" --profile=invalid
printf 'i32 main() { return 1u9 }\n' > "$work/bad.ion"
reject 'unsupported numeric suffix' compile "$work/bad.ion"
printf 'v int main() { return 0 }\n' > "$work/bad.ion"
"$compiler" tokens "$work/bad.ion" > "$work/tokens.out"
grep -Fx '1 v' "$work/tokens.out"
reject ':1:1: error: unknown type v' compile "$work/bad.ion"
reject 'target must be 64-bit' build --target i686-linux-gnu "$manifest"
printf 'import base.math.offset as o; public i32 value() { return o.private() }\n' > "$project/left/src/lib.ion"
reject 'unknown or private function: private' build "$manifest" "$app" "$sdk" "$@"
printf '{"name":"base","kind":"lib","dependencies":{"left":{"path":"../left"}}}\n' > "$project/base/ion.json"
reject 'package cycle' compile "$manifest"
printf '{"entry":42}\n' > "$manifest"
reject 'expected JSON string' compile "$manifest"

"$compiler" --help | grep -Fx 'Usage: ion [task] --args'
mkdir "$work/created"
"$compiler" init sample "$work/created" > "$work/init.out"
created="$work/created/sample"
grep -F '"name": "sample"' "$created/ion.json"
reject 'Cannot create directory' init sample "$work/created"
reject 'invalid project name' init ../outside "$work/created"
printf 'interactive\n' | (cd "$work/created" && "$compiler" init) > "$work/init-interactive.out"
test -f "$work/created/interactive/src/main.ion"

(
    cd "$created"
    "$compiler" build
    "$compiler" execute
    mkdir -p .ion/cache/nested
    printf 'cached\n' > .ion/cache/nested/file
    printf '{"name":"sample","tasks":{"check":["task.clean","task.run"]}}\n' > ion.json
    "$compiler" check > "$work/task.out" 2> "$work/task.log"
    grep -F 'check: clean -> build -> execute' "$work/task.log"
    tr -d '\r' < "$work/task.log" | grep -Fx 'ok  execute'
    test ! -s "$work/task.out"
    test ! -e .ion/cache
    test -f "build/ion-out$suffix"
    printf '{"name":"sample","tasks":{"a":["task.b"],"b":["task.a"]}}\n' > ion.json
    reject 'task cycle: a -> b -> a' a
)
