"""ION compiler for 64-bit LLVM targets. Run python ion.py input.ion -o output.ll."""
import argparse
import json
import ion_std
from collections import deque
from dataclasses import dataclass
from pathlib import Path
import re
import sys
import struct
import math


class Error(ValueError):
    pass


NUMERIC = {f'{prefix}{bits}' for prefix in 'iu' for bits in (8, 16, 32, 64)} | {'f32', 'f64'}
NUMBER = r'[0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?(?:[iuf][0-9]+)?'
TOKEN = re.compile(r'"(?:[^"\\\r\n]|\\[^\r\n])*"|\s+|//[^\n]*|/\*[\s\S]*?\*/|[A-Za-z_]\w*|' + NUMBER + r'|\.\.|\+\+|--|\+=|-=|==|!=|<=|>=|&&|\|\||.', re.ASCII)
KEYWORDS = NUMERIC | set('string strings result try mut move auto if else return void bool true false while for foreach in switch case default break continue public export import as use'.split())


SCALARS = NUMERIC | {'bool', 'string'}
COLLECTION_TYPES = set(ion_std.COLLECTION_TYPES)


class Parser:
    def __init__(self, source):
        self.tokens = []
        line = 1
        for match in TOKEN.finditer(source):
            word = match[0]
            if not (word.isspace() or word.startswith(('//', '/*'))):
                self.tokens.append((word, line))
            line += word.count('\n')
        self.tokens.append(('<end>', line))
        self.pos = 0

    @property
    def word(self):
        return self.tokens[self.pos][0]

    def error(self, message):
        raise Error(f"line {self.tokens[self.pos][1]}: {message}")

    def take(self, word):
        if self.word != word:
            return False
        self.pos += 1
        return True

    def need(self, word):
        if not self.take(word):
            self.error(f"expected {word}, found {self.word}")

    def terminator(self):
        if self.take(';') or self.word in ('}', '<end>'):
            return
        if self.tokens[self.pos][1] == self.tokens[self.pos - 1][1]:
            self.error('expected ; or newline')

    def name(self):
        word = self.word
        if word in KEYWORDS or not re.fullmatch(r'[A-Za-z_]\w*', word, re.ASCII):
            self.error(f"expected identifier, found {word}")
        self.pos += 1
        return word

    def qualified(self):
        parts = [self.name()]
        while self.take('.'):
            parts.append(self.name())
        return '.'.join(parts)

    def signatures(self):
        funcs = {}
        self.exports, self.imports, self.uses, self.public = {}, {}, {}, set()
        names = set()
        while self.word != '<end>':
            public = self.take('public')
            directive = self.word
            if directive in ('export', 'import', 'use'):
                self.pos += 1
                if directive == 'export':
                    name = self.name()
                    self.exports[name] = public
                elif directive == 'import':
                    if public:
                        self.error('use public use to expose an imported function')
                    path = self.qualified()
                    name = self.name() if self.take('as') else path.split('.')[-1]
                    self.imports[name] = path
                else:
                    path = self.qualified()
                    name = self.name() if self.take('as') else path.split('.')[-1]
                    self.uses[name] = path
                self.terminator()
                if name in names:
                    self.error(f'duplicate module binding {name}')
                names.add(name)
                if public:
                    self.public.add(name)
                continue
            result = None if self.take('void') else self.typed()
            name = self.name()
            if name in names:
                self.error(f"duplicate function {name}")
            names.add(name)
            if public:
                self.public.add(name)
            self.need('(')
            params = {}
            if not self.take(')'):
                while True:
                    required = self.take('move')
                    mutable = self.typed()
                    arg = self.name()
                    if arg in params:
                        self.error(f"duplicate parameter {arg}")
                    params[arg] = (required, mutable)
                    if self.take(')'):
                        break
                    self.need(',')
            funcs[name] = (result, params, self.pos)
            self.need('{')
            depth = 1
            while depth:
                if self.word == '<end>':
                    self.error('unterminated function')
                depth += (self.word == '{') - (self.word == '}')
                self.pos += 1
        return funcs

    def type_args(self):
        kinds = []
        while True:
            if self.word not in SCALARS:
                self.error('expected a scalar type argument')
            kinds.append(self.word)
            self.pos += 1
            if self.take('>'):
                return kinds
            self.need(',')

    def collection_kind(self, module, kinds):
        if len(kinds) != (2 if module == 'map' else 1):
            self.error(f'{module} expects {"two" if module == "map" else "one"} type arguments')
        if module == 'map' and kinds[0] in ('f32', 'f64'):
            self.error('map key must be a string, integer or bool')
        return f'{module}s<{",".join(kinds)}>'

    def array_length(self):
        word = self.word
        if not word.isdecimal():
            self.error('expected fixed array length')
        count = word.lstrip('0') or '0'
        if len(count) > 10 or int(count) > 2**31 - 1:
            self.error('fixed array length is out of range')
        self.pos += 1
        self.need(']')
        return int(count)

    def typed(self):
        mutable = self.take('mut')
        kind = self.word
        if self.take('result'):
            self.need('<')
            if self.word == 'mut':
                self.error('apply mut to the result binding')
            if self.take('void'):
                inner = 'void'
            else:
                payload = self.typed()
                if payload.count is not None:
                    self.error('result payload must be a scalar')
                inner = payload.kind
            self.need('>')
            return Type(f'result<{inner}>', mutable)
        if kind not in SCALARS | COLLECTION_TYPES | {'strings'}:
            self.error('expected type')
        self.pos += 1
        if kind in COLLECTION_TYPES:
            self.need('<')
            kind = self.collection_kind(ion_std.COLLECTION_TYPES[kind], self.type_args())
        count = self.array_length() if self.take('[') else None
        return Type(kind, mutable, count)

    def starts_declaration(self):
        return (self.word in SCALARS | {'auto', 'mut', 'strings', 'result'} or
                self.word in COLLECTION_TYPES and self.tokens[self.pos + 1][0] == '<')


@dataclass(frozen=True)
class Type:
    kind: str = 'i32'
    mutable: bool = False
    count: int | None = None

    def __post_init__(self):
        if self.kind == 'strings':
            object.__setattr__(self, 'kind', 'arrays<string>')

    @property
    def collection(self):
        return self.kind.split('<', 1)[0] in COLLECTION_TYPES

    @property
    def llvm(self):
        return self.scalar if self.count is None else f'[{self.count} x {self.scalar}]'

    @property
    def scalar(self):
        if self.inner is not None:
            payload = '' if self.inner == 'void' else ', ' + Type(self.inner).scalar
            return '{ptr, ptr' + payload + '}'
        if self.kind == 'error':
            return '{ptr, ptr}'
        if self.kind == 'string' or self.collection:
            return 'ptr'
        return {'bool': 'i32', 'f32': 'float', 'f64': 'double'}.get(self.kind, 'i' + self.kind[1:])

    @property
    def inner(self):
        return self.kind[7:-1] if self.kind.startswith('result<') else None

    @property
    def refs(self):
        if self.inner is not None:
            return 2 + Type(self.inner).refs
        return 2 if self.kind == 'error' else int(self.kind == 'string' or self.collection)

    @property
    def size(self):
        return f'ptrtoint (ptr getelementptr ({self.scalar}, ptr null, i64 1) to i64)'

    @property
    def floating(self):
        return self.kind.startswith('f')


INT = Type()
BOOL = Type('bool')


@dataclass
class Value:
    ir: str
    type: Type | None
    owned: bool = False
    source: str | None = None
    literal_text: str | None = None


RUNTIME = """declare ptr @malloc(i64)
declare void @free(ptr)
declare void @llvm.trap()

define internal ptr @storage(ptr %old, i64 %size) {
entry:
  %empty = icmp eq ptr %old, null
  br i1 %empty, label %allocate, label %reuse
reuse:
  ret ptr %old
allocate:
  %new = call ptr @malloc(i64 %size)
  %failed = icmp eq ptr %new, null
  br i1 %failed, label %oom, label %done
oom:
  call void @llvm.trap()
  unreachable
done:
  ret ptr %new
}
"""


class Compiler(Parser):
    def emit(self, code):
        self.lines.append('  ' + code)

    def fresh(self):
        self.serial += 1
        return f'v{self.serial}'

    def temp(self, op):
        name = '%' + self.fresh()
        self.emit(f'{name} = {op}')
        return name

    def stack(self, kind):
        name = '%' + self.fresh()
        self.allocas.append(f'  {name} = alloca {kind}')
        return name

    def label(self, name):
        self.current = name
        self.lines.append(name + ':')
        self.events[name] = []
        self.edges[name] = []

    def jump(self, dest):
        self.edges[self.current].append(dest)
        self.emit(f'br label %{dest}')
        self.current = None

    def branch(self, pred, yes, no):
        self.edges[self.current].extend((yes, no))
        if pred in ('true', 'false'):
            self.impossible.add((self.current, no if pred == 'true' else yes))
        self.emit(f'br i1 {pred}, label %{yes}, label %{no}')
        self.current = None

    def event(self, slot, op, name=''):
        self.events[self.current].append((slot, op, name, self.tokens[self.pos][1]))

    def analyze(self):
        # A join accumulates all possible states, including later loop iterations.
        inputs = {'entry': {}}
        queue = deque(inputs)
        while queue:
            block = queue.popleft()
            state = inputs[block].copy()
            for slot, op, name, line in self.events[block]:
                if op in ('read', 'first'):
                    expected = 'live' if op == 'read' else 'new'
                    if state.get(slot) != {expected}:
                        reason = 'may not own initialized data' if op == 'read' else 'is immutable'
                        raise Error(f'line {line}: {name} {reason}')
                else:
                    state[slot] = {op}
            for dest in self.edges[block]:
                if (block, dest) in self.impossible:
                    continue
                if dest not in inputs:
                    inputs[dest] = state.copy()
                else:
                    joined = {**inputs[dest], **state}
                    for slot in inputs[dest].keys() & state.keys():
                        joined[slot] = inputs[dest][slot] | state[slot]
                    if joined == inputs[dest]:
                        continue
                    inputs[dest] = joined
                queue.append(dest)
        return inputs

    def declare(self, name, typ):
        if name in self.scopes[-1]:
            self.error(f'duplicate variable {name}')
        slot = self.stack('ptr')
        self.emit(f'store ptr null, ptr {slot}')
        self.scopes[-1][name] = (slot, typ)
        self.event(slot, 'new')
        return slot

    def lookup(self, name):
        for scope in reversed(self.scopes):
            if name in scope:
                return scope[name]
        self.error(f'unknown variable {name}')

    def pointer(self, slot):
        return self.temp(f'load ptr, ptr {slot}')

    def refs(self, cell, typ, mode):
        if typ.refs:
            count = 1 if typ.count is None else typ.count
            self.emit(f'call void @ion_refs(ptr {cell}, i64 {count}, i64 {typ.size}, i64 {typ.refs}, i32 {mode})')

    def dispose(self, cell, typ):
        self.refs(cell, typ, 2)
        self.emit(f'call void @free(ptr {cell})')

    def cleanup(self, depth):
        for scope in reversed(self.scopes[depth:]):
            for slot, typ in scope.values():
                self.dispose(self.pointer(slot), typ)

    def leave(self):
        if self.current:
            self.cleanup(len(self.scopes)-1)
        self.scopes.pop()

    def raw(self, v):
        if v.type is None:
            self.error('expected a value, found void')
        if not v.owned:
            return v.ir
        self.refs(v.ir, v.type, 0)
        result = self.temp(f'load {v.type.llvm}, ptr {v.ir}')
        self.dispose(v.ir, v.type)
        return result

    def pred(self, v):
        if not v.type or v.type.count is not None or v.type.kind not in NUMERIC | {'bool'}:
            self.error('expected a scalar condition')
        value = self.raw(v)
        if value.lstrip('-').isdecimal():
            return 'false' if int(value) == 0 else 'true'
        if v.type.floating:
            return self.temp(f'fcmp une {v.type.scalar} {value}, 0.0')
        return self.temp(f'icmp ne {v.type.scalar} {value}, 0')

    def compatible(self, typ, v):
        if typ.inner is not None and typ.count is None and v.type and v.type.kind == 'error' and v.type.count is None:
            v.ir = self.failure_value(self.raw(v), typ)
            v.type, v.owned, v.source = typ, False, None
        if v.literal_text is not None and v.type.inner is not None and typ.inner in NUMERIC and typ.count is None:
            payload = self.numeric_constant(v.literal_text, typ.inner)
            v.ir = self.temp(f'insertvalue {typ.scalar} zeroinitializer, {Type(typ.inner).scalar} {payload}, 2')
            v.type, v.literal_text = typ, None
        if v.literal_text is not None and v.type.inner is None and typ.kind in NUMERIC and typ.count is None:
            v.ir, v.type = self.numeric_constant(v.literal_text, typ.kind), Type(typ.kind)
        if not v.type or (v.type.kind, v.type.count) != (typ.kind, typ.count):
            self.error('incompatible value type')

    def transfer(self, v, typ, old='null'):
        self.compatible(typ, v)
        if v.owned:
            if typ.mutable != v.type.mutable:
                self.error('move changes mutability')
            self.dispose(old, typ)
            return v.ir
        size = '1' if typ.count == 0 else f'ptrtoint (ptr getelementptr ({typ.llvm}, ptr null, i64 1) to i64)'
        self.refs(old, typ, 2)
        p = self.temp(f'call ptr @storage(ptr {old}, i64 {size})')
        self.emit(f'store {typ.llvm} {v.ir}, ptr {p}')
        self.refs(p, typ, 1)
        return p

    def assign(self, slot, typ, v):
        if v.source == slot:
            self.error('self move')
        p = self.transfer(v, typ, self.pointer(slot))
        self.emit(f'store ptr {p}, ptr {slot}')
        self.event(slot, 'live')

    def call(self, name, kinds=None):
        if self.resolve_call:
            try:
                symbol, signature = self.resolve_call(name)
            except Error as err:
                self.error(str(err))
            if symbol.startswith('std.'):
                return self.std_call(symbol, kinds)
            if symbol not in self.local_symbols:
                self.externals[symbol] = signature
        else:
            if name not in self.funcs:
                self.error(f'unknown function {name}')
            symbol, signature = name, self.funcs[name]
        if kinds is not None:
            self.error('type arguments require a standard collection constructor')
        result, params, _ = signature
        args = []
        if result is not None:
            out = self.stack('ptr')
            args.append(f'ptr {out}')
        pending = []
        for index, (required, typ) in enumerate(params.values()):
            if index:
                self.need(',')
            v = self.expr()
            if required and v.source is None:
                self.error('argument requires explicit move')
            cell = self.transfer(v, typ)
            args.append('ptr ' + cell)
            # Later arguments may return early through try.
            if index + 1 < len(params):
                key = '$arg' + self.fresh()
                slot = self.declare(key, typ)
                self.emit(f'store ptr {cell}, ptr {slot}')
                pending.append(key)
        self.need(')')
        for key in pending:
            del self.scopes[-1][key]
        self.emit(f"call void @ion.{symbol}({', '.join(args)})")
        return Value(self.pointer(out), result, True) if result else Value('', None)

    def string_literal(self, data):
        if data not in self.globals:
            name = f'@.text.{len(self.globals)}'
            n = len(data)
            encoded = ''.join(f'\\{c:02X}' for c in data)
            self.globals[data] = (f'{name} = private constant {{i64, i64, [{n+1} x i8]}} '
                                  f'{{i64 0, i64 {n}, [{n+1} x i8] c"{encoded}\\00"}}')
        symbol = self.globals[data].split(' ', 1)[0]
        return Value(symbol, Type('string'))

    def arguments(self):
        args = []
        if not self.take(')'):
            while True:
                v = self.expr()
                if not v.type:
                    self.error('expected argument value')
                args.append(Value(self.raw(v), v.type, literal_text=v.literal_text))
                if self.take(')'):
                    break
                self.need(',')
        return args

    def constructor(self):
        name = self.word
        self.pos += 1
        self.need('(')
        args = self.arguments()
        if name == 'ok':
            if len(args) > 1 or (args and args[0].type.count is not None):
                self.error('ok expects zero arguments or one scalar')
            inner = args[0].type.kind if args else 'void'
            typ = Type(f'result<{inner}>')
            ir = 'zeroinitializer'
            if args:
                ir = self.temp(f'insertvalue {typ.scalar} {ir}, {args[0].type.scalar} {args[0].ir}, 2')
            return Value(ir, typ, literal_text=args[0].literal_text if args and args[0].type.kind in NUMERIC else None)
        if len(args) == 1 and args[0].type.kind == 'error':
            return args[0]
        if len(args) == 1:
            args.insert(0, self.string_literal(b'error'))
        if len(args) != 2 or any(v.type.kind != 'string' or v.type.count is not None for v in args):
            self.error('error expects a message or a code and message')
        typ = Type('error')
        pair = self.temp(f'insertvalue {typ.scalar} zeroinitializer, ptr {args[0].ir}, 0')
        return Value(self.temp(f'insertvalue {typ.scalar} {pair}, ptr {args[1].ir}, 1'), typ)

    def failure_value(self, err, typ):
        result = 'zeroinitializer'
        for i in (0, 1):
            field = self.temp(f'extractvalue {{ptr, ptr}} {err}, {i}')
            result = self.temp(f'insertvalue {typ.scalar} {result}, ptr {field}, {i}')
        return result

    def error_fields(self, typ, value):
        pair = 'zeroinitializer'
        for i in (0, 1):
            field = self.temp(f'extractvalue {typ.scalar} {value}, {i}')
            pair = self.temp(f'insertvalue {{ptr, ptr}} {pair}, ptr {field}, {i}')
        return Value(pair, Type('error'))

    def try_value(self, v):
        if not self.result or self.result.inner is None:
            self.error('try requires a result-returning function')
        if not v.type or v.type.inner is None or v.type.count is not None:
            self.error('try requires a result value')
        raw = self.raw(v)
        code = self.temp(f'extractvalue {v.type.scalar} {raw}, 0')
        failed = self.temp(f'icmp ne ptr {code}, null')
        fail, ok = self.fresh(), self.fresh()
        self.branch(failed, fail, ok)
        self.label(fail)
        p = self.transfer(self.error_fields(v.type, raw), self.result)
        self.emit(f'store ptr {p}, ptr %out')
        self.cleanup(0)
        self.emit('call void @ion_reset(ptr %mark)')
        self.emit('ret void')
        self.label(ok)
        if v.type.inner == 'void':
            return Value('', None)
        return Value(self.temp(f'extractvalue {v.type.scalar} {raw}, 2'), Type(v.type.inner))

    def std_call(self, symbol, kinds):
        _, module, name = symbol.split('.')
        args = self.arguments()
        if module in ion_std.COLLECTION_MODULES:
            return self.collection_call(module, name, args, kinds)
        if kinds is not None:
            self.error('type arguments require a standard collection constructor')
        if symbol in ion_std.NATIVE_CALLS:
            native, params, result = ion_std.NATIVE_CALLS[symbol]
            if len(args) != len(params):
                self.error(f'{symbol} expects {len(params)} arguments')
            operands = []
            for v, kind in zip(args, params):
                self.compatible(Type(kind), v)
                operands.append(f'{Type(kind).scalar} {v.ir}')
            typ = Type(result) if result else None
            if typ and typ.inner:
                slot = self.stack(typ.scalar)
                operands.insert(0, f'ptr {slot}')
            direct = typ and not typ.inner
            call = f'call {typ.scalar if direct else "void"} @{native}({", ".join(operands)})'
            if direct:
                return Value(self.temp(call), typ)
            self.emit(call)
            if typ:
                return Value(self.temp(f'load {typ.scalar}, ptr {slot}'), typ)
            return Value('', None)
        arity = {'min': 2, 'max': 2, 'clamp': 3, **ion_std.MATH_FUNCTIONS}.get(name, 1)
        if module == 'math' and name in ion_std.MATH_CONSTANTS:
            if args:
                self.error(f'{symbol} expects no arguments')
            return Value(self.numeric_constant(ion_std.MATH_CONSTANTS[name], 'f64'), Type('f64'))
        if len(args) != arity or any(v.type.count is not None for v in args):
            self.error(f'{symbol} expects {arity} scalar arguments')
        v = args[0]
        typ = Type(v.type.kind)
        t, value = typ.scalar, v.ir
        if module == 'io':
            if typ.kind == 'string':
                self.emit(f'call void @ion_print_text(ptr {value})')
            elif typ.kind == 'bool':
                self.emit(f'call void @ion_print_bool(i32 {value})')
            elif typ.floating:
                if t == 'float':
                    value = self.temp(f'fpext float {value} to double')
                self.emit(f'call void @ion_print_f(double {value}, i32 {9 if t == "float" else 17})')
            elif typ.kind in NUMERIC:
                signed = typ.kind.startswith('i')
                if t != 'i64':
                    ext = 'sext' if signed else 'zext'
                    value = self.temp(f'{ext} {t} {value} to i64')
                self.emit(f'call void @ion_print_{typ.kind[0]}(i64 {value})')
            else:
                self.error(f'{symbol} expects string, number or bool')
            if name == 'println':
                self.emit('call void @ion_newline()')
            return Value('', None)
        anchor = next((arg for arg in args if arg.literal_text is None), v)
        if all(arg.literal_text is not None for arg in args):
            anchor = next((arg for arg in args if arg.type.floating), anchor)
        typ = Type(anchor.type.kind)
        t = typ.scalar
        if typ.kind not in NUMERIC:
            self.error(f'{symbol} expects numbers')
        for arg in args:
            self.compatible(typ, arg)
        value = v.ir
        if name in ('min', 'max', 'clamp'):
            pred = 'olt' if typ.floating else ('ult' if typ.kind.startswith('u') else 'slt')
            cmp = 'fcmp' if typ.floating else 'icmp'

            def select(a, b, maximum):
                bit = self.temp(f'{cmp} {pred} {t} {a}, {b}')
                if maximum:
                    a, b = b, a
                return self.temp(f'select i1 {bit}, {t} {a}, {t} {b}')

            result = select(value, args[1].ir, name != 'min')
            if name == 'clamp':
                result = select(result, args[2].ir, False)
            return Value(result, typ)
        if name == 'abs' and not typ.floating:
            if typ.kind.startswith('u'):
                return v
            neg = self.temp(f'sub {t} 0, {value}')
            bit = self.temp(f'icmp slt {t} {value}, 0')
            return Value(self.temp(f'select i1 {bit}, {t} {neg}, {t} {value}'), typ)
        if not typ.floating:
            self.error(f'{symbol} expects f32 or f64')
        if name in ion_std.MATH_PREDICATES:
            if t == 'float':
                value = self.temp(f'fpext float {value} to double')
            return Value(self.temp(f'call i32 @ion_math_{name}(double {value})'), BOOL)
        native = ('llvm.fabs.' + typ.kind if name == 'abs' else name + ('f' if t == 'float' else ''))
        self.intrinsics.add(f'declare {t} @{native}({", ".join([t] * arity)})')
        operands = ', '.join(f'{t} {arg.ir}' for arg in args)
        return Value(self.temp(f'call {t} @{native}({operands})'), typ)

    @staticmethod
    def cell_tag(kind):
        return {'i': 1, 'f': 3, 's': 4}.get(kind[0], 2)

    def pack_cell(self, value):
        t, ir = value.type.scalar, value.ir
        if t == 'ptr':
            return self.temp(f'ptrtoint ptr {ir} to i64')
        if value.type.floating:
            if t == 'float':
                ir = self.temp(f'fpext float {ir} to double')
            return self.temp(f'bitcast double {ir} to i64')
        if t != 'i64':
            ext = 'sext' if value.type.kind.startswith('i') else 'zext'
            return self.temp(f'{ext} {t} {ir} to i64')
        return ir

    def unpack_cell(self, raw, typ):
        t = typ.scalar
        if t == 'ptr':
            return self.temp(f'inttoptr i64 {raw} to ptr')
        if typ.floating:
            ir = self.temp(f'bitcast i64 {raw} to double')
            return self.temp(f'fptrunc double {ir} to float') if t == 'float' else ir
        return self.temp(f'trunc i64 {raw} to {t}') if t != 'i64' else raw

    def collection_call(self, module, name, args, kinds):
        symbol = f'std.{module}.{name}'
        if name == 'new':
            if args:
                self.error(f'{symbol} expects no value arguments')
            if kinds is None:
                if module == 'map':
                    self.error(f'{symbol} requires key and value types')
                kinds = ['string']
            typ = Type(self.collection_kind(module, kinds))
            key = self.cell_tag(kinds[0]) if module == 'map' else 0
            value = self.cell_tag(kinds[-1])
            return Value(self.temp(f'call ptr @ion_collection_new(i32 {key}, i32 {value})'), typ)
        if kinds is not None:
            self.error('type arguments belong on collection constructors')
        if module == 'array' and name == 'len' and len(args) == 1 and args[0].type.count is not None:
            return Value(str(args[0].type.count), Type('u64'))
        if (not args or args[0].type.count is not None or
                not args[0].type.kind.startswith(module + 's<')):
            self.error(f'{symbol} expects a {module} collection')
        kinds = args[0].type.kind.split('<', 1)[1][:-1].split(',')
        key, value = kinds[0], kinds[-1]
        first = '$' + key if module == 'map' else 'u64'
        spec = {
            'len': ('collection_len', (), 'u64'),
            'clear': ('collection_clear', (), None),
            'get': (module + '_get' if module == 'map' else 'collection_get', (first,), value),
            'set': (module + '_set' if module == 'map' else 'collection_set', (first, '$' + value), None if module == 'map' else 'void'),
            'has': ('map_has', (first,), 'bool'),
            'insert': ('collection_insert', ('u64', '$' + value), 'void'),
            'remove': ('map_remove', (first,), 'bool') if module == 'map' else
                      ('collection_remove', ('u64',), value),
            'push': ('collection_push', ('$' + value,), None),
            'pop': ('collection_pop', (), value),
            'peek': ('collection_peek', (), value),
            'join': ('array_join', ('string',), 'string'),
        }
        native, params, result = spec[name]
        if len(args) != len(params) + 1:
            self.error(f'{symbol} expects {len(params) + 1} arguments')
        if name == 'join' and value != 'string':
            self.error('std.array.join expects an array of strings')
        operands = [f'ptr {args[0].ir}']
        for param, arg in zip(params, args[1:]):
            typ = Type(param.removeprefix('$'))
            self.compatible(typ, arg)
            operands.append('i64 ' + self.pack_cell(arg) if param.startswith('$') else f'{typ.scalar} {arg.ir}')
        if name in ('push', 'pop', 'peek'):
            operands.append(f'i32 {int(module == "heap")}')
        reads_value = name in ('get', 'pop', 'peek') or name == 'remove' and module == 'array'
        if reads_value or result == 'void':
            typ = Type(f'result<{result}>')
            layout = '{ptr, ptr, i64}' if result != 'void' else typ.scalar
            slot = self.stack(layout)
            self.emit(f'call void @ion_{native}(ptr {slot}, {", ".join(operands)})')
            raw = self.temp(f'load {layout}, ptr {slot}')
            if layout == typ.scalar:
                return Value(raw, typ)
            code = self.temp(f'extractvalue {layout} {raw}, 0')
            message = self.temp(f'extractvalue {layout} {raw}, 1')
            packed = self.temp(f'extractvalue {layout} {raw}, 2')
            payload = Type(result)
            data = self.unpack_cell(packed, payload)
            pair = self.temp(f'insertvalue {typ.scalar} zeroinitializer, ptr {code}, 0')
            pair = self.temp(f'insertvalue {typ.scalar} {pair}, ptr {message}, 1')
            return Value(self.temp(f'insertvalue {typ.scalar} {pair}, {payload.scalar} {data}, 2'), typ)
        typ = Type(result) if result else None
        call = f'call {typ.scalar if typ else "void"} @ion_{native}({", ".join(operands)})'
        if typ:
            return Value(self.temp(call), typ)
        self.emit(call)
        return Value('', None)

    def call_types(self):
        if self.word == '<' and self.tokens[self.pos + 1][0] in SCALARS:
            self.pos += 1
            return self.type_args()
        return None

    def guard(self, invalid):
        fail, ok = self.fresh(), self.fresh()
        self.branch(invalid, fail, ok)
        self.label(fail)
        self.emit('call void @llvm.trap()')
        self.emit('unreachable')
        self.label(ok)

    def element(self, name, slot, typ):
        if typ.count is None:
            self.error('index requires an array')
        v = self.expr()
        if not v.type or v.type.count is not None or not v.type.kind.startswith(('i', 'u')):
            self.error('array index requires an integer')
        index = self.raw(v)
        if v.type.scalar != 'i64':
            extend = 'sext' if v.type.kind.startswith('i') else 'zext'
            index = self.temp(f'{extend} {v.type.scalar} {index} to i64')
        self.need(']')
        self.event(slot, 'read', name)
        self.guard(self.temp(f'icmp uge i64 {index}, {typ.count}'))
        return self.temp(f'getelementptr {typ.scalar}, ptr {self.pointer(slot)}, i64 {index}')

    def literal(self, negative=False):
        if not self.word.isdecimal():
            self.error('expected integer literal')
        value = int(self.word) * (-1 if negative else 1)
        if not -2147483648 <= value <= 2147483647:
            self.error('literal outside i32 range')
        self.pos += 1
        return str(value)

    def numeric_constant(self, text, kind):
        if kind.startswith('f'):
            try:
                value = float(text)
                if kind == 'f32':
                    value = struct.unpack('f', struct.pack('f', value))[0]
                if not math.isfinite(value):
                    raise OverflowError
            except OverflowError:
                self.error(f'literal outside {kind} range')
            return '0x' + struct.pack('>d', value).hex()
        if not text.lstrip('-').isdecimal():
            self.error(f'expected integer literal for {kind}')
        value = int(text)
        bits = int(kind[1:])
        signed = kind.startswith('i')
        if not -(1 << (bits - 1)) * signed <= value < 1 << (bits - signed):
            self.error(f'literal outside {kind} range')
        return str(value)

    def atom(self):
        if self.word.startswith('"'):
            try:
                data = json.loads(self.word).encode('utf-8')
            except (ValueError, UnicodeError):
                self.error('invalid UTF-8 string literal or escape')
            self.pos += 1
            return self.string_literal(data)
        if self.take('try'):
            return self.try_value(self.atom())
        if self.word in ('ok', 'error') and self.tokens[self.pos + 1][0] == '(':
            return self.constructor()
        if self.take('('):
            v = self.expr()
            self.need(')')
            return v
        if self.take('!'):
            pred = self.pred(self.atom())
            bit = self.temp(f'xor i1 {pred}, true')
            return Value(self.temp(f'zext i1 {bit} to i32'), BOOL)
        negative = self.take('-')
        if '0' <= self.word[0] <= '9':
            text, suffix = re.fullmatch(r'(.+?)([iuf][0-9]+)?', self.word).groups()
            self.pos += 1
            text = ('-' if negative else '') + text
            kind = suffix or ('f64' if any(c in text for c in '.eE') else 'i32')
            if suffix is None and kind == 'i32':
                value = int(text)
                if not -(2**31) <= value < 2**31:
                    kind = 'i64' if value < 2**63 else 'u64'
            if kind not in NUMERIC:
                self.error(f'unknown numeric suffix {kind}')
            return Value(self.numeric_constant(text, kind), Type(kind),
                         literal_text=None if suffix else text)
        if negative:
            v = self.atom()
            if not v.type or v.type.count is not None or v.type.kind not in NUMERIC:
                self.error('expected numeric operand')
            op = f'fneg {v.type.scalar}' if v.type.floating else f'sub {v.type.scalar} 0,'
            return Value(self.temp(f'{op} {self.raw(v)}'), Type(v.type.kind))
        if self.take('true'):
            return Value('1', BOOL)
        if self.take('false'):
            return Value('0', BOOL)
        moved = self.take('move')
        name = self.qualified()
        kinds = self.call_types() if not moved else None
        if kinds is not None or not moved and self.word == '(':
            self.need('(')
            return self.call(name, kinds)
        base, _, field = name.partition('.')
        slot, typ = self.lookup(base)
        if field:
            if typ.kind != 'error' or typ.count is not None or field not in ('code', 'message') or moved:
                self.error('invalid error field access')
            self.event(slot, 'read', base)
            cell = self.pointer(slot)
            self.refs(cell, typ, 0)
            err = self.temp(f'load {typ.llvm}, ptr {cell}')
            return Value(self.temp(f'extractvalue {typ.llvm} {err}, {int(field == "message")}'), Type('string'))
        if self.take('['):
            if moved:
                self.error('cannot move an individual array element')
            addr = self.element(name, slot, typ)
            self.refs(addr, Type(typ.kind), 0)
            return Value(self.temp(f'load {typ.scalar}, ptr {addr}'), Type(typ.kind, typ.mutable))
        self.event(slot, 'read', name)
        p = self.pointer(slot)
        if moved:
            self.event(slot, 'moved')
            self.emit(f'store ptr null, ptr {slot}')
            return Value(p, typ, True, slot)
        self.refs(p, typ, 0)
        return Value(self.temp(f'load {typ.llvm}, ptr {p}'), typ)

    precedence = {'||':1, '&&':2, '==':3, '!=':3, '<':4, '<=':4, '>':4, '>=':4,
                  '+':5, '-':5, '*':6, '/':6, '%':6}

    def expr(self, minimum=1):
        left = self.atom()
        while self.precedence.get(self.word, 0) >= minimum:
            op = self.word
            self.pos += 1
            level = self.precedence[op] + 1
            if op in ('&&', '||'):
                pred = self.pred(left)
                start = self.current
                rhs, end = self.fresh(), self.fresh()
                conjunction = op == '&&'
                self.branch(pred, rhs if conjunction else end, end if conjunction else rhs)
                self.label(rhs)
                other = self.pred(self.expr(level))
                last = self.current
                self.jump(end)
                self.label(end)
                bit = self.temp(f'phi i1 [{int(not conjunction)}, %{start}], [{other}, %{last}]')
                left = Value(self.temp(f'zext i1 {bit} to i32'), BOOL)
                continue
            if left.owned:
                left = Value(self.raw(left), left.type)
            right = self.expr(level)
            if not left.type or left.type.count is not None:
                self.error('expected scalar operands')
            if (left.literal_text is not None and right.type and
                    (right.literal_text is None or right.type.floating and not left.type.floating)):
                self.compatible(right.type, left)
            self.compatible(left.type, right)
            typ = Type(left.type.kind)
            if typ.kind == 'string':
                a, b = self.raw(left), self.raw(right)
                if op == '+':
                    left = Value(self.temp(f'call ptr @ion_concat(ptr {a}, ptr {b})'), typ)
                elif op in ('==', '!=', '<', '>', '<=', '>='):
                    order = self.temp(f'call i32 @ion_compare(ptr {a}, ptr {b})')
                    pred = {'==':'eq', '!=':'ne', '<':'slt', '>':'sgt', '<=':'sle', '>=':'sge'}[op]
                    bit = self.temp(f'icmp {pred} i32 {order}, 0')
                    left = Value(self.temp(f'zext i1 {bit} to i32'), BOOL)
                else:
                    self.error('unsupported string operator')
                continue
            if typ.refs:
                self.error('unsupported result or error operator')
            if typ.kind == 'bool' and op not in ('==', '!='):
                self.error('expected numeric operands')
            t = typ.scalar
            a, b = self.raw(left), self.raw(right)
            comparisons = {'==':'eq', '!=':'ne', '<':'lt', '<=':'le', '>':'gt', '>=':'ge'}
            signed = typ.kind.startswith('i')
            if op in comparisons:
                pred = comparisons[op]
                if typ.floating:
                    instruction = 'fcmp ' + ('u' if op == '!=' else 'o') + pred
                else:
                    prefix = '' if op in ('==', '!=') else ('s' if signed else 'u')
                    instruction = 'icmp ' + prefix + pred
                bit = self.temp(f'{instruction} {t} {a}, {b}')
                left = Value(self.temp(f'zext i1 {bit} to i32'), BOOL)
                continue
            opcode = {'+':'add', '-':'sub', '*':'mul', '/':'div', '%':'rem'}[op]
            if typ.floating:
                opcode = 'f' + opcode
            elif op in ('/', '%'):
                opcode = ('s' if signed else 'u') + opcode
                invalid = self.temp(f'icmp eq {t} {b}, 0')
                if signed:
                    neg_one = self.temp(f'icmp eq {t} {b}, -1')
                    if op == '/':
                        lower_bound = -(1 << (int(t[1:]) - 1))
                        smallest = self.temp(f'icmp eq {t} {a}, {lower_bound}')
                        overflow = self.temp(f'and i1 {smallest}, {neg_one}')
                        invalid = self.temp(f'or i1 {invalid}, {overflow}')
                    else:
                        b = self.temp(f'select i1 {neg_one}, {t} 1, {t} {b}')
                self.guard(invalid)
            left = Value(self.temp(f'{opcode} {t} {a}, {b}'), typ)
        return left

    def declaration(self):
        inferred = self.take('auto')
        typ = None if inferred else self.typed()
        name = self.name()
        if inferred:
            self.need('=')
            v = self.expr()
            if v.type is None:
                self.error('cannot infer type from void')
            self.assign(self.declare(name, v.type), v.type, v)
            return
        if self.take('['):
            if typ.count is not None:
                self.error('expected one fixed array length')
            typ = Type(typ.kind, typ.mutable, self.array_length())
        slot = self.declare(name, typ)
        if not self.take('='):
            return
        if typ.count is not None and self.take('{'):
            aggregate = 'zeroinitializer'
            for i in range(typ.count):
                if i:
                    self.need(',')
                v = self.expr()
                self.compatible(Type(typ.kind), v)
                aggregate = self.temp(f'insertvalue {typ.llvm} {aggregate}, {typ.scalar} {self.raw(v)}, {i}')
            self.need('}')
            v = Value(aggregate, typ)
        else:
            v = self.expr()
        self.assign(slot, typ, v)

    def action(self):
        name = self.qualified()
        kinds = self.call_types()
        if kinds is not None or self.word == '(':
            self.need('(')
            result = self.call(name, kinds)
            if result.owned:
                self.dispose(result.ir, result.type)
            return
        slot, typ = self.lookup(name)
        addr = self.element(name, slot, typ) if self.take('[') else None
        if addr and not typ.mutable:
            self.error(f'{name} is immutable')
        if self.take('='):
            if not typ.mutable:
                self.event(slot, 'first', name)
            v = self.expr()
            if addr:
                self.compatible(Type(typ.kind), v)
                self.event(slot, 'read', name)
                raw = self.raw(v)
                self.refs(addr, Type(typ.kind), 2)
                self.emit(f'store {typ.scalar} {raw}, ptr {addr}')
                self.refs(addr, Type(typ.kind), 1)
            else:
                self.assign(slot, typ, v)
            return
        op = self.word
        if op not in ('++', '--', '+=', '-='):
            self.error('expected assignment or update')
        self.pos += 1
        if not typ.mutable:
            self.error(f'{name} is immutable')
        if typ.kind not in NUMERIC or (typ.count is not None and not addr):
            self.error('update requires a numeric scalar')
        self.event(slot, 'read', name)
        dest = addr or self.pointer(slot)
        left = self.temp(f'load {typ.scalar}, ptr {dest}')
        right = '1.0' if typ.floating else '1'
        if op in ('+=', '-='):
            v = self.expr()
            self.compatible(Type(typ.kind), v)
            right = self.raw(v)
        opcode = 'add' if op.startswith('+') else 'sub'
        if typ.floating:
            opcode = 'f' + opcode
        result = self.temp(f'{opcode} {typ.scalar} {left}, {right}')
        # A RHS may consume this very binding. Recheck before writing the cell.
        self.event(slot, 'read', name)
        self.emit(f'store {typ.scalar} {result}, ptr {dest}')

    def block(self, nested=True):
        self.need('{')
        if nested:
            self.scopes.append({})
        while not self.take('}'):
            if self.current is None:
                self.error('unreachable statement')
            self.statement()
        if nested:
            self.leave()

    def join(self, dest):
        if self.current:
            self.jump(dest)

    def open_join(self, dest):
        if any(dest in edges for edges in self.edges.values()):
            self.label(dest)
        else:
            self.current = None

    def conditional(self):
        self.need('(')
        cond = self.pred(self.expr())
        self.need(')')
        yes, no, end = (self.fresh() for _ in range(3))
        self.branch(cond, yes, no)
        self.label(yes)
        self.block()
        self.join(end)
        self.label(no)
        if self.take('else'):
            if self.take('if'):
                self.conditional()
            else:
                self.block()
        self.join(end)
        self.open_join(end)

    def loop(self, mode):
        self.need('(')
        self.scopes.append({})
        head, body, step, end = (self.fresh() for _ in range(4))
        if mode == 'for':
            if self.starts_declaration():
                self.declaration()
            elif self.word != ';':
                self.action()
            self.need(';')
        if mode == 'foreach':
            typ = self.typed()
            name = self.name()
            self.need('in')
            array = None
            if self.tokens[self.pos+1][0] == ')' and self.word not in KEYWORDS:
                source = self.name()
                slot, array = self.lookup(source)
                if array.count is None or array.kind != typ.kind:
                    self.error('foreach array element type mismatch')
                self.event(slot, 'read', source)
                first, limit = '0', str(array.count)
            else:
                if not typ.kind.startswith(('i', 'u')):
                    self.error('range requires an integer')
                start = self.expr()
                self.compatible(typ, start)
                first = self.raw(start)
                self.need('..')
                stop = self.expr()
                self.compatible(typ, stop)
                limit = self.raw(stop)
            counter_type = 'i32' if array else typ.scalar
            comparison = 'ult' if not array and typ.kind.startswith('u') else 'slt'
            counter = self.stack(counter_type)
            self.emit(f'store {counter_type} {first}, ptr {counter}')
        self.jump(head)
        self.label(head)
        self.emit('call void @ion_reset(ptr %mark)')
        if mode == 'foreach':
            index = self.temp(f'load {counter_type}, ptr {counter}')
            self.branch(self.temp(f'icmp {comparison} {counter_type} {index}, {limit}'), body, end)
        elif mode == 'for' and self.word == ';':
            self.jump(body)
        else:
            self.branch(self.pred(self.expr()), body, end)
        if mode == 'for':
            self.need(';')
            self.label(step)
            if self.word != ')':
                self.action()
            self.jump(head)
        self.need(')')
        self.label(body)
        depth = len(self.scopes)
        self.controls.append((end, head if mode == 'while' else step, depth))
        self.scopes.append({})
        if mode == 'foreach':
            item = index
            if array:
                self.event(slot, 'read', source)
                ptr = self.temp(f'getelementptr {typ.scalar}, ptr {self.pointer(slot)}, i32 {index}')
                item = self.temp(f'load {typ.scalar}, ptr {ptr}')
            self.assign(self.declare(name, typ), typ, Value(item, typ))
        self.block(False)
        self.leave()
        self.controls.pop()
        self.join(head if mode == 'while' else step)
        if mode == 'foreach':
            self.label(step)
            nxt = self.temp(f'add {counter_type} {index}, 1')
            self.emit(f'store {counter_type} {nxt}, ptr {counter}')
            self.jump(head)
        self.open_join(end)
        self.leave()

    def switch(self):
        self.need('(')
        v = self.expr()
        if not v.type or v.type.count is not None:
            self.error('switch requires a scalar')
        if v.type.inner is None and v.type.kind not in (NUMERIC - {'f32','f64'}) | {'bool'}:
            self.error('switch requires an integer or bool')
        value = self.raw(v)
        self.need(')')
        self.need('{')
        result_type = v.type.inner is not None
        selector, selector_type = value, v.type.scalar
        if result_type:
            code = self.temp(f'extractvalue {v.type.scalar} {value}, 0')
            selector = self.temp(f'icmp ne ptr {code}, null')
            selector_type = 'i1'
        dispatch, end = self.fresh(), self.fresh()
        self.jump(dispatch)
        cases = {}
        default = None
        self.controls.append((end, None, len(self.scopes)))
        while not self.take('}'):
            dest = self.fresh()
            binding = None
            if self.take('case'):
                if result_type:
                    if self.word not in ('ok', 'error'):
                        self.error('expected ok or error pattern')
                    key = '1' if self.word == 'error' else '0'
                    self.pos += 1
                    self.need('(')
                    if key == '1' or v.type.inner != 'void':
                        binding = self.name()
                    self.need(')')
                elif v.type.kind == 'bool':
                    if self.word not in ('true', 'false'):
                        self.error('expected bool case')
                    key = str(int(self.word == 'true'))
                    self.pos += 1
                else:
                    sign = '-' if self.take('-') else ''
                    key = self.numeric_constant(sign + self.word, v.type.kind)
                    self.pos += 1
                if key in cases:
                    self.error('duplicate case')
                cases[key] = dest
            else:
                self.need('default')
                if default:
                    self.error('duplicate default')
                default = dest
            self.need(':')
            self.label(dest)
            self.scopes.append({})
            if binding:
                if key == '1':
                    item = self.error_fields(v.type, value)
                else:
                    item = Value(self.temp(f'extractvalue {v.type.scalar} {value}, 2'), Type(v.type.inner))
                self.assign(self.declare(binding, item.type), item.type, item)
            while self.word not in ('case', 'default', '}'):
                if not self.current:
                    self.error('unreachable statement')
                self.statement()
            self.leave()
            self.join(end)
        self.controls.pop()
        self.label(dispatch)
        fallback = default or (cases['0'] if result_type and len(cases) == 2 else end)
        entries = ' '.join(f'{selector_type} {key}, label %{dest}' for key, dest in cases.items())
        self.emit(f'switch {selector_type} {selector}, label %{fallback} [ {entries} ]')
        self.edges[dispatch] = [fallback, *cases.values()]
        self.open_join(end)

    def statement(self):
        self.emit('call void @ion_reset(ptr %mark)')
        if self.word == 'try':
            v = self.atom()
            if v.owned:
                self.dispose(v.ir, v.type)
            self.terminator()
            return
        if self.word == '{':
            self.block()
        elif self.take('if'):
            self.conditional()
        elif self.word in ('while', 'for', 'foreach'):
            mode = self.word
            self.pos += 1
            self.loop(mode)
        elif self.take('switch'):
            self.switch()
        elif self.word in ('break', 'continue'):
            keyword = self.word
            self.pos += 1
            self.terminator()
            for end, step, depth in reversed(self.controls):
                dest = end if keyword == 'break' else step
                if dest:
                    self.cleanup(depth)
                    self.jump(dest)
                    return
            self.error(f'{keyword} outside applicable control structure')
        elif self.take('return'):
            if self.result is not None:
                p = self.transfer(self.expr(), self.result)
                self.emit(f'store ptr {p}, ptr %out')
            self.terminator()
            self.cleanup(0)
            self.emit('call void @ion_reset(ptr %mark)')
            self.emit('ret void')
            self.current = None
        else:
            if self.starts_declaration():
                self.declaration()
            else:
                self.action()
            self.terminator()

    def compile(self, *, functions=None, prefix='', resolve=None, executable=True):
        self.funcs = self.signatures() if functions is None else functions
        if resolve is None and (self.imports or self.exports or self.uses):
            self.error('module directives require an ion build project')
        self.resolve_call = resolve
        self.local_symbols = {prefix + name for name in self.funcs}
        self.externals = {}
        self.globals = {}
        self.intrinsics = set()
        self.lines = [RUNTIME, ion_std.DECLARATIONS]
        for name, (self.result, params, self.pos) in self.funcs.items():
            self.serial = 0
            self.events, self.edges = {}, {}
            self.impossible = set()
            self.allocas, self.controls = [], []
            self.scopes = [{}]
            args = ['ptr %out'] if self.result is not None else []
            args.extend(f'ptr %arg{i}' for i in range(len(params)))
            self.lines.append(f"define void @ion.{prefix}{name}({', '.join(args)}) {{")
            self.label('entry')
            at = len(self.lines)
            self.emit('%mark = call ptr @ion_mark()')
            for i, (arg, (_, typ)) in enumerate(params.items()):
                slot = self.declare(arg, typ)
                self.emit(f'store ptr %arg{i}, ptr {slot}')
                self.event(slot, 'live')
            self.block(False)
            reachable = self.analyze()
            if self.current:
                if self.current not in reachable:
                    self.emit('unreachable')
                elif self.result is not None:
                    self.error(f'{name} may exit without returning a value')
                else:
                    self.cleanup(0)
                    self.emit('call void @ion_reset(ptr %mark)')
                    self.emit('ret void')
            if not any('@ion_' in line and '@ion_mark' not in line and '@ion_reset' not in line
                       for line in self.lines[at:]):
                self.lines[at:] = [line for line in self.lines[at:]
                                   if '@ion_mark' not in line and '@ion_reset' not in line]
            self.lines[at:at] = self.allocas
            self.lines.append('}')
        self.has_main = 'main' in self.funcs and self.funcs['main'][:2] == (INT, {})
        for symbol, (result, params, _) in self.externals.items():
            args = ', '.join(['ptr'] * (len(params) + int(result is not None)))
            self.lines.append(f'declare void @ion.{symbol}({args})')
        if self.has_main and executable:
            self.lines.extend(['define i32 @main(i32 %argc, ptr %argv) {',
                               *(['  call void @ion_init_args(i32 %argc, ptr %argv)'] if self.resolve_call else []),
                               '  %out = alloca ptr',
                               f'  call void @ion.{prefix}main(ptr %out)', '  %p = load ptr, ptr %out',
                               '  %v = load i32, ptr %p', '  call void @free(ptr %p)',
                               '  ret i32 %v', '}'])
        self.lines.extend(self.globals.values())
        self.lines.extend(sorted(self.intrinsics))
        return '\n'.join(self.lines) + '\n'

if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('source', type=Path)
    cli.add_argument('-o', type=Path)
    args = cli.parse_args()
    try:
        ir = Compiler(args.source.read_text(encoding='utf-8-sig')).compile()
        if args.o:
            args.o.write_text(ir, encoding='utf-8')
        else:
            sys.stdout.write(ir)
    except (Error, OSError, UnicodeError) as err:
        cli.exit(1, f'{args.source}: {err}\n')



