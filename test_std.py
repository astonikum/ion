import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from ion import Compiler, Error


class StandardLibraryTests(unittest.TestCase):
    def test_native(self):
        source = (Path(__file__).parent / 'tests/fixtures/std.ion').read_text(encoding='utf-8')
        env = {**os.environ, 'PYTHONPATH': str(Path(__file__).resolve().parent)}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'src').mkdir()
            (root / 'src/main.ion').write_text(source, encoding='utf-8')
            (root / 'ion.json').write_text('{"name":"stdtest"}')
            cmd = [sys.executable, '-c', 'from ion_cli import main; raise SystemExit(main())']
            run = subprocess.run([*cmd, 'run'], cwd=root, env=env, input='е́🌍\r\n\n'.encode(),
                                 capture_output=True)
            self.assertEqual(run.returncode, 0, run.stderr.decode(errors='replace'))
            self.assertEqual(run.stdout.splitlines()[1:], [b'6', b'true', b'true', b'7',
                                                           b'1.5', b'5', b'7', b'0', b'eof'])
            self.assertEqual((root / 'текст.txt').read_bytes(), 'е́🌍\0!'.encode())
            invalid = subprocess.run([*cmd, 'execute'], cwd=root, env=env, input=b'\xff\n',
                                     capture_output=True)
            self.assertEqual(invalid.returncode, 1)
            self.assertEqual(invalid.stdout.strip(), b'Invalid UTF-8')

    def test_collection_type_errors(self):
        for source in ('i32 main(){maps<f32, string> m; return 0}',
                       'i32 main(){arrays<i32, string> a; return 0}',
                       'i32 main(){i32[2147483648] a; return 0}',
                       'i32 main(){i32[1] a = {1}; a[0] = 2; return 0}'):
            with self.subTest(source=source), self.assertRaises(Error):
                Compiler(source).compile()

    def test_type_errors(self):
        for source in ('i32 main(){return try ok(1)}',
                       'result<void> bad(){try 1\nreturn ok()}',
                       'i32 main(){string s="x" - "y"\nreturn 0}',
                       'result<i32> bad(){return ok("wrong")}'):
            with self.subTest(source=source), self.assertRaises(Error):
                Compiler(source).compile()

