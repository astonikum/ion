import json
import subprocess
import tempfile
import unittest
from pathlib import Path

from bootstrap.build import build


class BootstrapProjectTests(unittest.TestCase):
    def test_dependency_graph(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        work = Path(temp.name)
        _, _, compiler, cxx = build(work)
        sdk = compiler.parent

        def package(name, source, deps=(), kind='lib'):
            root = work / name
            (root / 'src').mkdir(parents=True)
            config = {'kind': kind, 'entry': 'src/тест.ion', 'name': name,
                      'dependencies': {alias: {'path': '../' + target} for alias, target in deps}}
            path = root / 'ion.json'
            path.write_text(json.dumps(config), encoding='utf-8-sig')
            (root / 'src/тест.ion').write_text(source, encoding='utf-8')
            return path

        base = package('base', 'public export math; public use math.increment;')
        (base.parent / 'src/math').mkdir()
        (base.parent / 'src/math/offset.ion').write_text('public i32 one(){return 1}')
        (base.parent / 'src/math.ion').write_text(
            'public i32 increment(i32 n){return n + offset.one()} public export offset;')
        package('left', 'import base as b; public i32 value(){return b.increment(20)}', [('base', 'base')])
        package('right', 'import base.math as m; public i32 value(){return m.increment(20)}', [('base', 'base')])
        app = package('app', 'import left as l; import right; i32 main(){return l.value()+right.value()}',
                      [('left', 'left'), ('right', 'right')], 'bin')
        output = work / 'project.exe'
        target = subprocess.check_output([*cxx, '-dumpmachine'], text=True).strip()
        if cxx[-1] == 'c++':
            target = target.replace('-unknown-', '-')
        subprocess.run([compiler, 'build', '--profile=release', '--target', target,
                        app, output, sdk, *cxx], check=True)
        for task in ('run', 'tokens', 'compile', 'llvm', 'bootstrap'):
            for flag in ('--profile=debug', '--target=' + target):
                rejected = subprocess.run([compiler, task, app, flag], capture_output=True)
                self.assertEqual(rejected.returncode, 1)
                self.assertIn(b'only valid for build', rejected.stdout + rejected.stderr)
        self.assertEqual(subprocess.run([output]).returncode, 42)
        app_source = app.parent / 'src/тест.ion'
        app_source.write_text('''import std.array
import std.process
import left as l
import right
i32 main() {
    strings args = process.args()
    switch(array.get(args, 1)) {
        case ok(arg): if(arg == "тест с пробелами") { return l.value() + right.value() }
        case error(err): return 1
    }
    return 2
}
''', encoding='utf-8')
        run = subprocess.run([compiler, 'run', app, output, sdk, *cxx, '--', 'тест с пробелами'])
        self.assertEqual(run.returncode, 42)
        generated = subprocess.check_output([compiler, 'compile', app])
        self.assertEqual(generated.count(b' ion_increment ( ion_i32 ion_n ) {'), 1)
        cfg = json.loads(base.read_text(encoding='utf-8-sig'))
        cfg['dependencies'] = {'left': {'path': '../left'}}
        base.write_text(json.dumps(cfg))
        cycle = subprocess.run([compiler, 'compile', app], capture_output=True)
        self.assertEqual(cycle.returncode, 1)
        self.assertIn(b'package cycle', cycle.stdout + cycle.stderr)
        for bad in ('{"entry":42}', '{"entry":"x" garbage}', '{"dependencies":[]}', '{"x":"\\uD800"}'):
            app.write_text(bad)
            run = subprocess.run([compiler, 'compile', app], capture_output=True)
            self.assertEqual(run.returncode, 1, bad)
