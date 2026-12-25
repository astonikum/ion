#!/usr/bin/env bash
set -euo pipefail

(
    mkdir "$2/builder"
    cd "$2/builder"
    echo '{"builder":"custom build.ion"}' > ion.json
    cat > 'custom build.ion' <<'ION'
import std.process
result<int> check() {
    strings args = process.args()
    if (args.len() == 1) { return ok(0) }
    if (args.len() == 3 && try args.get(1) == "--port" && try args.get(2) == "a b") { return ok(23) }
    return ok(1)
}
int main() {
    switch (check()) {
        case ok(code): return code
        case error(err): return 1
    }
}
ION
    "$1" build
    status=0
    "$1" build --port "a b" || status=$?
    [[ $status == 23 ]]
    echo '{"builder":[]}' > ion.json
    if "$1" build 2>/dev/null; then exit 1; fi
)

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

async_sample=$work/async$suffix
"$compiler" build "$root/tests/fixtures/async.ion" "$async_sample" "$sdk" "$@"
"$async_sample" > "$work/async.actual"
printf 'main\nworker\ndetached\n' > "$work/async.expected"
cmp "$work/async.expected" "$work/async.actual"

objects=$work/objects$suffix
"$compiler" build "$root/tests/fixtures/objects.ion" "$objects" "$sdk" "$@"
"$objects"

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
    switch (process.args().get(1)) {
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

ffi="$work/c library"
mkdir -p "$ffi"/{app,wrapper,archive}/src
cat > "$ffi/archive/src/twice.c" <<'C'
#include <stdint.h>
int32_t ffi_twice(int32_t value) { return 2 * value; }
C
"$@" -c "$ffi/archive/src/twice.c" -o "$ffi/archive/twice.o"
if [[ ${1:-} == zig ]]; then
    zig ar rcs "$ffi/archive/libtwice.a" "$ffi/archive/twice.o"
else
    ar rcs "$ffi/archive/libtwice.a" "$ffi/archive/twice.o"
fi
printf '{"name":"archive","kind":"lib","c_inputs":["libtwice.a"]}\n' > "$ffi/archive/ion.json"
printf 'public extern i32 twice(i32 value) as ffi_twice;\n' > "$ffi/archive/src/lib.ion"
cat > "$ffi/wrapper/ion.json" <<'JSON'
{
  "name": "wrapper",
  "kind": "lib",
  "dependencies": {"archive": {"path": "../archive"}},
  "c_inputs": ["src/wrapper.c"],
  "c_link": ["-DFFI_OFFSET=2"]
}
JSON
cat > "$ffi/wrapper/src/wrapper.c" <<'C'
#include <stdint.h>
#include <stdlib.h>
int32_t ffi_twice(int32_t value);
int32_t ffi_parse(const char *text) { return ffi_twice((int32_t)strtol(text, NULL, 10)) + FFI_OFFSET; }
C
cat > "$ffi/wrapper/src/lib.ion" <<'ION'
import archive
public extern i32 parse(c_ptr text) as ffi_parse;
public i32 twice(i32 value) { return archive.twice(value) }
ION
printf '{"name":"ffi","dependencies":{"wrapper":{"path":"../wrapper"}}}\n' > "$ffi/app/ion.json"
cat > "$ffi/app/src/main.ion" <<'ION'
import wrapper
extern c_ptr allocate(u64 size) as malloc;
extern void free(c_ptr value);
extern i32 parse(c_ptr text) as ffi_parse;
int main() {
    c_ptr ptr = allocate(8)
    if (ptr == c_ptr()) { return 1 }
    free(ptr)
    if (wrapper.parse("20".c_str()) != 42 || parse("1".c_str()) != 4) { return 1 }
    if (wrapper.twice(3) != 6) { return 1 }
    return 0
}
ION
"$compiler" run "$ffi/app/ion.json" "$work/ffi$suffix" "$sdk" "$@"
"$compiler" compile "$ffi/app/ion.json" > "$work/ffi.ll"
[[ $(grep -c '^declare i32 @ffi_parse(ptr)' "$work/ffi.ll") == 1 ]]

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

printf 'extern string invalid();\n' > "$work/invalid-ffi.ion"
reject 'unsupported C return type' compile "$work/invalid-ffi.ion"
printf 'extern i32 a(i32 x) as ffi_symbol; extern i64 b(i32 x) as ffi_symbol;\n' > "$work/invalid-ffi.ion"
reject 'conflicting declarations for C symbol ffi_symbol' compile "$work/invalid-ffi.ion"

printf 'int main() { result<int> value; return 0 }\n' > "$work/bad.ion"
reject 'result<T> is only allowed as a return type' compile "$work/bad.ion"
printf 'result<int> f() { return ok(1) } int main() { auto value = f(); return 0 }\n' > "$work/bad.ion"
reject 'result<T> is only allowed as a return type' compile "$work/bad.ion"
printf 'int f(result<int> value) { return 0 }\n' > "$work/bad.ion"
reject 'result<T> is only allowed as a return type' compile "$work/bad.ion"
printf 'class A { result<int> value }\n' > "$work/bad.ion"
reject 'result<T> is only allowed as a return type' compile "$work/bad.ion"
printf 'result<result<int>> f() { return error("bad") }\n' > "$work/bad.ion"
reject 'result<T> is only allowed as a return type' compile "$work/bad.ion"
printf 'int main() { return ok(0) }\n' > "$work/bad.ion"
reject 'ok(...) and error(...) are only allowed in a result<T> return' compile "$work/bad.ion"
printf 'result<int> f() { return ok(try ok(1)) }\n' > "$work/bad.ion"
reject 'ok(...) and error(...) are only allowed in a result<T> return' compile "$work/bad.ion"
printf 'result<int> f() { return ok(1) } result<int> g() { return f() }\n' > "$work/bad.ion"
reject 'result<T> requires return ok(...) or return error(...)' compile "$work/bad.ion"
printf 'result<void> f() { return }\n' > "$work/bad.ion"
reject 'result<T> requires return ok(...) or return error(...)' compile "$work/bad.ion"

cat > "$work/overload_lib.ion" <<'ION'
public enum Choice { yes, no }
public struct Box { public Choice choice }
public class Base {
    int value
    public constructor(int value) { this.value = value }
    public int read() { return this.value }
}
public int pick(Choice value) { return 7 }
public int pick(int value) { return value }
int pick(bool value) { return 0 }
ION
cat > "$work/overload.ion" <<'ION'
import overload_lib as lib
use lib.pick
use lib.Box
class Derived : lib.Base {
    public constructor() { super(2) }
    public override int read() { return super.read() + 1 }
}
int main() {
    Box value = lib.Box(lib.Choice.yes)
    lib.Base counter = Derived()
    return pick(value.choice) - lib.pick(7) + counter.read() - 3
}
ION
"$compiler" build "$work/overload.ion" "$work/overload$suffix" "$sdk" "$@"
"$work/overload$suffix"
printf 'import overload_lib as lib; int main() { return lib.pick(true) }\n' > "$work/bad.ion"
reject 'no matching overload for lib.pick' compile "$work/bad.ion"
cat > "$work/lambdas.ion" <<'ION'
import overload_lib {Base, pick}
import std.io {println}

fn<int, int> make_counter(Base base) {
    mut int total = base.read()
    string retained = "ion" + "!"
    return (int amount) -> {
        total += amount
        auto read = () -> { return int(retained.byte_len()) + total + base.read() }
        return read()
    }
}

int main() {
    Base base = Base(2)
    auto counter = make_counter(base)
    if (counter(1) != 9 || counter(3) != 12) { return 1 }
    auto independent = make_counter(base)
    if (independent(1) != 9 || pick(7) != 7) { return 2 }
    auto say = () -> { println("lambda") }
    say()
    return 0
}
ION
"$compiler" build "$work/lambdas.ion" "$work/lambdas$suffix" "$sdk" "$@"
"$work/lambdas$suffix" > "$work/lambdas.actual"
printf 'lambda\n' > "$work/lambdas.expected"
cmp "$work/lambdas.expected" "$work/lambdas.actual"
printf 'import overload_lib {missing}\nint main() { return 0 }\n' > "$work/bad.ion"
reject 'unknown or private imported name: overload_lib.missing' compile "$work/bad.ion"
printf 'import overload_lib {pick}\nint main() { return pick(true) }\n' > "$work/bad.ion"
reject 'no matching overload for pick' compile "$work/bad.ion"
printf 'int main() { auto callback = (int n) -> { return n }; return callback() }\n' > "$work/bad.ion"
reject 'wrong number of lambda arguments' compile "$work/bad.ion"
printf 'int main() { auto callback = (bool first) -> { if (first) { return }; return 1 }; return 0 }\n' > "$work/bad.ion"
reject 'lambda cannot mix void and value returns' compile "$work/bad.ion"
printf 'int main() { auto callback = (bool first) -> { if (first) { return 1 } }; return 0 }\n' > "$work/bad.ion"
reject 'lambda may exit without returning a value' compile "$work/bad.ion"
printf 'int f(int x) { return x } long f(i32 x) { return 0 }\n' > "$work/bad.ion"
reject 'duplicate signature for f' compile "$work/bad.ion"
printf 'int f(i8 x) { return 1 } int f(i16 x) { return 2 } int main() { return f(1) }\n' > "$work/bad.ion"
reject 'ambiguous overload for f' compile "$work/bad.ion"
printf 'class A : B {} class B : A {}\n' > "$work/bad.ion"
reject 'cyclic or too deeply nested layout' compile "$work/bad.ion"
printf 'struct A { A self }\n' > "$work/bad.ion"
reject 'cyclic or too deeply nested layout' compile "$work/bad.ion"
printf 'int main() { auto values = arrays<int>(); async { values.push(1) }; return 0 }\n' > "$work/bad.ion"
reject 'cannot capture shared mutable value values in async' compile "$work/bad.ion"
printf 'int main() { return await 1 }\n' > "$work/bad.ion"
reject 'await expects a task' compile "$work/bad.ion"

printf 'class A { int field; public constructor() {} } int main() { return A().field }\n' > "$work/bad.ion"
reject 'inaccessible field: field' compile "$work/bad.ion"
printf 'class A {} int main() { A(); return 0 }\n' > "$work/bad.ion"
reject 'no matching overload for A constructor' compile "$work/bad.ion"
printf 'class A { int f() { return 0 } public constructor() {} } int main() { return A().f() }\n' > "$work/bad.ion"
reject 'no matching overload for f' compile "$work/bad.ion"
printf 'class A { int field; public constructor() {} } class B : A { public int read() { return this.field } }\n' > "$work/bad.ion"
reject 'inaccessible field: field' compile "$work/bad.ion"
printf 'struct A { int field } int main() { return A(1).field }\n' > "$work/bad.ion"
reject 'inaccessible field: field' compile "$work/bad.ion"
printf 'class A { private int field }\n' > "$work/bad.ion"
reject 'unknown type private' compile "$work/bad.ion"
printf 'class A { protected int field }\n' > "$work/bad.ion"
reject 'unknown type protected' compile "$work/bad.ion"
printf 'class A { public constructor() {} public int f() { return 0 } } class B : A { public override string f() { return "bad" } }\n' > "$work/bad.ion"
reject 'invalid override of f' compile "$work/bad.ion"

printf 'int main() { return "text".unknown() }\n' > "$work/bad.ion"
reject 'unknown method unknown on string' compile "$work/bad.ion"
printf 'int main() { arrays<int>().push("bad"); return 0 }\n' > "$work/bad.ion"
reject 'expected i32, found string' compile "$work/bad.ion"
printf 'int main() { maps<int>(); return 0 }\n' > "$work/bad.ion"
reject 'invalid collection constructor' compile "$work/bad.ion"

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
(
    cd "$work/created"
    git init -q template
    export ION_CACHE_DIR="$work/template-cache"
    echo '{"init":"setup.ion","builder":"setup.ion"}' > template/ion.json
    cat > template/setup.ion <<'ION'
import std.fs
import std.process
int main() {
    switch (fs.write_text("answers", process.args().join("|"))) {
        case ok(): return 0
        case error(err): return 1
    }
}
ION
    git -C template add ion.json setup.ion
    git -C template -c user.email=test@example.org -c user.name=test commit -qm template
    export GIT_CONFIG_COUNT=1 GIT_CONFIG_VALUE_0=https://github.com/example/sample.git
    export GIT_CONFIG_KEY_0="url.file://$PWD/template.insteadOf"
    "$compiler" init example/sample demo --yes -- --target 'board A'
    grep -F '|--target|board A' demo/answers
    test -z "$(git -C demo remote)"
    if "$compiler" init example/sample demo --yes 2>/dev/null; then exit 1; fi
    printf 'n\n' | "$compiler" init example/sample declined
    test -f declined/ion.json && test ! -e declined/answers
    rev=$(git -C template rev-parse HEAD)
    mkdir consumer
    printf '{"builder":{"git":"example/sample","rev":"%s"}}' "$rev" > consumer/ion.json
    mv template offline
    cd consumer
    "$compiler" build --one
    "$compiler" build --two
    grep -F '|--two' answers
    test ! -e build/ion-builder
)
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
