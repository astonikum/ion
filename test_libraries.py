import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from ion_cli import toolchain


class LibraryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.app = self.package('app', 'bin', ['left', 'right'], """
            import left as l;
            import right;
            i32 main(){
                mut i32 v=20;
                v=l.pass(move v);
                return l.value(v) + right.value(v);
            }
        """)
        self.base = self.package('base', 'lib', [], """
            public export math;
            export private_math;
            public use math.increment;
            i32 hidden(){ return 0; }
            public mut i32 pass(move mut i32 v){return move v;}
        """)
        (self.base/'src/math.ion').write_text('public i32 increment(i32 x){return x+1;}')
        (self.base/'src/private_math.ion').write_text('public i32 hidden(){return 0;}')
        self.package('left', 'lib', ['base'], """
            import base;
            public use base.pass;
            public i32 value(i32 v){return base.increment(v);}
        """)
        self.package('right', 'lib', ['base'], """
            import base.math as m;
            public i32 value(i32 v){return m.increment(v);}
        """)

    def package(self, name, kind, deps, source):
        folder = self.root/name
        (folder/'src').mkdir(parents=True)
        config = {'name': name, 'kind': kind,
                  'dependencies': {dep: {'path':'../'+dep} for dep in deps}}
        (folder/'ion.json').write_text(json.dumps(config))
        entry = 'main.ion' if kind == 'bin' else 'lib.ion'
        (folder/'src'/entry).write_text(source)
        return folder

    def cli(self, folder, task, expected, *flags):
        command = [sys.executable, '-c', 'from ion_cli import main; raise SystemExit(main())', task, *flags]
        env = {**os.environ, 'PYTHONPATH': str(Path(__file__).resolve().parent)}
        result = subprocess.run(command, cwd=folder, env=env, text=True, capture_output=True)
        self.assertEqual(result.returncode, expected, result.stderr)
        return result

    def test_diamond_and_rebuild(self):
        self.cli(self.app, 'run', 42)
        cache = self.app/'.ion/cache'
        initial = set(cache.glob('*.o'))
        self.assertEqual(len(initial), 6)
        archives = {p: p.stat().st_mtime_ns for p in cache.glob('*.a')}
        self.assertEqual(len(archives), 3)
        self.cli(self.app, 'run', 42)
        self.assertEqual(archives, {p: p.stat().st_mtime_ns for p in cache.glob('*.a')})
        (self.base/'src/math.ion').write_text('public i32 increment(i32 x){return x+2;}')
        self.cli(self.app, 'run', 44)
        self.assertEqual(len(set(cache.glob('*.o')) - initial), 1)
        self.assertEqual(len(set(cache.glob('*.a')) - archives.keys()), 1)
        before_release = set(cache.glob('*.a'))
        self.cli(self.app, 'build', 0, '--profile', 'release')
        self.assertEqual(len(set(cache.glob('*.a')) - before_release), 3)
        (self.base/'src/math.ion').write_text('public i32 increment(move i32 x){return x+2;}')
        self.assertIn('explicit move', self.cli(self.app, 'build', 1).stderr)

    def test_visibility_ownership_and_cycles(self):
        config = json.loads((self.app/'ion.json').read_text())
        config['dependencies']['base'] = {'path':'../base'}
        (self.app/'ion.json').write_text(json.dumps(config))
        for code, error in [
            ('return base.hidden();', 'private'),
            ('return base.private_math.hidden();', 'private'),
            ('mut i32 x=1; base.pass(x); return x;', 'explicit move'),
            ('mut i32 x=1; base.pass(move x); return x;', 'initialized'),
            ('i32 x=1; base.pass(move x); return 0;', 'mutability'),
        ]:
            with self.subTest(code=code):
                (self.app/'src/main.ion').write_text('import base; i32 main(){'+code+'}')
                self.assertIn(error, self.cli(self.app, 'build', 1).stderr)
        manifest = self.base/'ion.json'
        data = json.loads(manifest.read_text())
        data['dependencies']['left'] = {'path':'../left'}
        manifest.write_text(json.dumps(data))
        self.assertIn('package cycle', self.cli(self.app, 'build', 1).stderr)

    def test_archive_preserves_pointer(self):
        self.cli(self.base, 'build', 0)
        archive, = (self.base/'build').glob('*/debug/base.*')
        self.assertEqual(archive.read_bytes()[:8], b'!<arch>\n')
        harness = self.root/'address.c'
        harness.write_text("""
            #include <stdlib.h>
            #ifdef __APPLE__
            #define PASS_SYMBOL "_ion.p62617365.pass"
            #else
            #define PASS_SYMBOL "ion.p62617365.pass"
            #endif
            extern void pass(int **, int *) __asm__(PASS_SYMBOL);
            int main(void) {
                int *p = malloc(sizeof *p), *out;
                *p = 7;
                pass(&out, p);
                int ok = out == p && *out == 7;
                free(out);
                return !ok;
            }
        """)
        output = self.root/('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([*toolchain(), str(harness), str(archive), '-o', str(output)], check=True)
        subprocess.run([str(output)], check=True)
