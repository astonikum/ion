"""Source package discovery, name resolution and separate compilation for ION."""
from dataclasses import dataclass, field
import hashlib
import importlib.metadata
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import ion
import ion_std
from ion import Compiler, Error, KEYWORDS


@dataclass
class Module:
    path: Path
    prefix: str
    parser: Compiler
    functions: dict
    source_digest: str
    children: dict = field(default_factory=dict)
    imports: dict = field(default_factory=dict)

    def public_interface(self):
        interface = {}
        for name in sorted(self.parser.public):
            if name in self.children:
                interface[name] = self.children[name].public_interface()
            else:
                symbol, (result, params, _) = self.resolve(name)
                interface[name] = [symbol, repr(result), repr(list(params.values()))]
        return interface

    def resolve(self, path, external=False, seen=()):
        name, _, rest = path.partition('.')
        if external and name not in self.parser.public:
            raise Error(f'{name} is private or absent in {self.path}')
        child = self.children.get(name) or self.imports.get(name)
        if rest and child:
            return child.resolve(rest, external=True, seen=seen)
        if not rest and name in self.functions:
            return self.prefix + name, self.functions[name]
        if not rest and name in self.parser.uses:
            key = (self.path, name)
            if key in seen:
                raise Error(f'cyclic use of {name} in {self.path}')
            return self.resolve(self.parser.uses[name], seen=(*seen, key))
        raise Error(f'unknown function {path} in {self.path}')


class StandardModule:
    def __init__(self, path):
        self.path = path

    def public_interface(self):
        return list(ion_std.MODULES[self.path]) if self.path else ion_std.MODULES

    def resolve(self, path, **kwargs):
        module, _, name = (self.path + '.' + path if self.path else path).partition('.')
        if name not in ion_std.MODULES.get(module, ()):
            raise Error(f'unknown std function {module}.{name}')
        return 'std.' + module + '.' + name, (None, {}, None)


@dataclass
class Package:
    name: str
    kind: str
    modules: list
    root: Module


def load_package_graph(directory, config):
    packages, owners = {}, {}
    active = []

    def visit(directory, config):
        if directory in active:
            raise Error('package cycle: ' + ' -> '.join(str(p) for p in [*active, directory]))
        if directory in packages:
            return packages[directory]
        if not isinstance(config, dict):
            raise Error(f'{directory}/ion.json must be an object')
        name = config.get('name', directory.name)
        if not isinstance(name, str) or not name.strip():
            raise Error(f'invalid package name in {directory}')
        if owners.setdefault(name, directory) != directory:
            raise Error(f'conflicting package {name}: {owners[name]} and {directory}')
        kind = config.get('kind', 'bin')
        if kind not in ('bin', 'lib'):
            raise Error(f'{directory}: expected kind bin or lib')
        active.append(directory)
        deps = config.get('dependencies', {})
        if not isinstance(deps, dict):
            raise Error('dependencies must be an object')
        dependencies = {}
        for alias, spec in deps.items():
            if alias in KEYWORDS or not re.fullmatch(r'[A-Za-z_]\w*', alias, re.ASCII):
                raise Error(f'invalid dependency alias {alias}')
            if (not isinstance(spec, dict) or set(spec) != {'path'}
                    or not isinstance(spec['path'], str) or not spec['path'].strip()
                    or '\0' in spec['path']):
                raise Error(f'dependency {alias} requires a local path')
            location = (directory / spec['path']).resolve()
            manifest = location / 'ion.json'
            if location in packages:
                dep = packages[location]
            else:
                try:
                    data = json.loads(manifest.read_text(encoding='utf-8-sig'))
                except ValueError as err:
                    raise Error(f'{manifest}: {err}') from err
                dep = visit(location, data)
            if dep.kind != 'lib':
                raise Error(f'dependency {alias} must have kind lib')
            dependencies[alias] = dep.root
        entry = config.get('entry', 'src/lib.ion' if kind == 'lib' else 'src/main.ion')
        if not isinstance(entry, str) or not entry.strip() or '\0' in entry:
            raise Error('entry must be a non-empty file path')
        modules = []
        paths = set()

        def read(path, prefix, children_dir):
            path = path.resolve()
            if path in paths:
                raise Error(f'repeated module file {path}')
            paths.add(path)
            source = path.read_text(encoding='utf-8-sig')
            parser = Compiler(source)
            try:
                functions = parser.signatures()
            except Error as err:
                raise Error(f'{path}: {err}') from err
            module = Module(path, prefix, parser, functions, hashlib.sha256(source.encode()).hexdigest())
            modules.append(module)
            for child in parser.exports:
                module.children[child] = read(children_dir / (child + '.ion'),
                                              prefix + child + '.', children_dir / child)
            return module

        path = directory / entry
        root = read(path, 'p' + name.encode().hex() + '.', path.parent)
        for mod in modules:
            for alias, imported in mod.parser.imports.items():
                first, *parts = imported.split('.')
                if first == 'std' and first not in dependencies:
                    if parts and (len(parts) != 1 or parts[0] not in ion_std.MODULES):
                        raise Error(f'unknown std module {imported}')
                    mod.imports[alias] = StandardModule(parts[0] if parts else '')
                    continue
                target = dependencies.get(first)
                if target is None and first in root.parser.public:
                    target = root.children.get(first)
                for part in parts:
                    if target is None or part not in target.parser.public:
                        target = None
                        break
                    target = target.children.get(part)
                if not target:
                    raise Error(f'{mod.path}: unknown or private import {imported}')
                mod.imports[alias] = target
        for mod in modules:
            for alias in mod.parser.uses:
                mod.resolve(alias)
        active.pop()
        packages[directory] = Package(name, kind, modules, root)
        return packages[directory]

    visit(directory.resolve(), config)
    return list(packages.values())


def archive_tool(cc):
    if cc[-1] == 'cc':
        return [*cc[:-1], 'ar']
    ar = shutil.which('llvm-ar', path=str(Path(cc[0]).parent)) or shutil.which('llvm-ar') or shutil.which('ar')
    if not ar:
        raise Error('static libraries require llvm-ar, ar or Zig')
    return [ar]


def build_packages(config, cc, flags, target, binary, cache):
    packages = load_package_graph(Path.cwd(), config)
    cache.mkdir(parents=True, exist_ok=True)
    binary.parent.mkdir(parents=True, exist_ok=True)
    driver = Path(cc[0])
    identity = [cc, driver.stat().st_mtime_ns if driver.is_file() else None, flags, target]
    if 'ziglang' in cc:
        identity.append(importlib.metadata.version('ziglang'))
    frontend = hashlib.sha256(Path(ion.__file__).read_bytes() + Path(ion_std.__file__).read_bytes() + Path(__file__).read_bytes()).hexdigest()
    archives = []
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        temp = Path(tmp)
        output = temp / 'product'
        for pkg in packages:
            if pkg.kind == 'lib':
                inputs = []
                for mod in pkg.modules:
                    imports = {alias: dep.public_interface() for alias, dep in mod.imports.items()}
                    inputs.append([mod.prefix, mod.source_digest, imports])
                key = json.dumps([frontend, identity, inputs], sort_keys=True).encode()
                archive = cache / (hashlib.sha256(key).hexdigest() + '.a')
                if archive.is_file():
                    archives.append(archive)
                    continue
            objects = []
            for mod in pkg.modules:
                try:
                    executable = mod is pkg.root and pkg.kind == 'bin'
                    ir = mod.parser.compile(functions=mod.functions, prefix=mod.prefix,
                                            resolve=mod.resolve, executable=executable)
                    if executable and not mod.parser.has_main:
                        raise Error('entry point must be i32 main()')
                except Error as err:
                    raise Error(f'{mod.path}: {err}') from err
                digest = hashlib.sha256((json.dumps(identity) + ir).encode()).hexdigest()
                obj = cache / (digest + '.o')
                if not obj.exists():
                    source = temp / 'module.ll'
                    source.write_text(ir, encoding='utf-8')
                    staged = temp / 'module.o'
                    subprocess.run([*cc, *flags, '-c', str(source), '-o', str(staged)], check=True)
                    os.replace(staged, obj)
                objects.append(obj)
            if pkg.kind == 'lib':
                subprocess.run([*archive_tool(cc), 'rcs', str(output), *map(str, objects)], check=True)
                os.replace(output, archive)
                archives.append(archive)
            else:
                runtime = Path(ion_std.__file__).with_name('runtime.c')
                sources = [runtime, *sorted(runtime.parent.glob('*.inc'))]
                digest = hashlib.sha256(json.dumps(identity).encode())
                for part in sources:
                    digest.update(part.name.encode())
                    digest.update(part.read_bytes())
                key = digest.hexdigest()
                support = cache / (key + '.runtime.obj')
                if not support.exists():
                    staged = temp / 'runtime.obj'
                    subprocess.run([*cc, *flags, '-c', str(runtime), '-o', str(staged)], check=True)
                    os.replace(staged, support)
                subprocess.run([*cc, *flags, *map(str, objects), *map(str, reversed(archives)),
                                str(support), *(['-lshell32'] if 'windows' in target or 'mingw' in target else ['-lm']), '-o', str(output)], check=True)
        if packages[-1].kind == 'lib':
            shutil.copyfile(archives[-1], output)
        os.replace(output, binary)
