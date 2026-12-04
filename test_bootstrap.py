from pathlib import Path
import subprocess
import tempfile
import unittest

from ion import Parser
from bootstrap.build import build, SUFFIX


class BootstrapTests(unittest.TestCase):
    def test_self_compilation(self):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            seed, stage1, stage2, cxx = build(work)
            sdk = stage2.parent
            source = work / 'src/main.ion'
            for data in [source.read_text(encoding='utf-8'), 'α\u2003\x1c// коммент\n0..9 2.4e-3f64 /*\n*/ "😀" != "\\""', '"oops\n/* tail']:
                fixture = work / 'тест lexer.ion'
                fixture.write_bytes(data.encode())
                expected = ''.join(f'{line} {word}\n' for word, line in Parser(data).tokens)
                self.assertEqual(subprocess.check_output([seed, 'tokens', fixture]), expected.encode())

            def translate(compiler, path):
                return subprocess.check_output([compiler, 'compile', path])

            first = translate(seed, source)
            self.assertEqual(first, translate(stage1, source))
            self.assertEqual(first, translate(stage2, source))
            sample = work / 'sample.ion'
            sample.write_text(r'''import std.str
i32 main() {
    string s = "\u0000\ud83c\udf0d"
    if (str.byte_len(s) != 5u64) { return 1 }
    mut i32 n = 0
    for (mut i32 i = 0;
         i < 10;
         i++) {
        if (i < 3) { continue }
        n++
    }
    i32[2] increments = {2, 1}
    foreach (i32 part in increments) { n += part }
    mut i32 stop = 5
    foreach (i32 part in 2..stop) {
        stop = 2
        n -= 1
    }
    foreach (i32 part in 5..2) { return 1 }
    mut i32 max = 2147483647
    if (max + 1 != -2147483648) { return 1 }
    return times_six(n)
}
i32 times_six(i32 n) { return n * 006i32 }
''')
            code = translate(stage1, sample)
            self.assertEqual(code, translate(stage2, sample))
            exe = work / ('sample' + SUFFIX)
            subprocess.run([stage2, 'build', sample, exe, sdk, *cxx], check=True)
            self.assertEqual(subprocess.run([exe]).returncode, 42)
            fixture = Path(__file__).parent / 'tests/fixtures/std.ion'
            subprocess.run([stage2, 'build', fixture, exe, sdk, *cxx], check=True)
            out = subprocess.check_output([exe], cwd=work, input='е́🌍\r\n\n'.encode())
            self.assertEqual(out.splitlines(), [b'6', b'true', b'true', b'7', b'1.5', b'5', b'7', b'0', b'eof'])
            (work / 'numbers.ion').write_text('i32 private_fn(){return 1} public i32 answer(){return 42}')
            sample.write_text('import numbers as n; i32 main(){return n.answer()}')
            subprocess.run([stage2, 'build', sample, exe, sdk, *cxx], check=True)
            self.assertEqual(subprocess.run([exe]).returncode, 42)
            sample.write_text('import numbers as n; i32 main(){return n.private_fn()}')
            hidden = subprocess.run([stage2, 'build', sample, exe, sdk, *cxx], capture_output=True)
            self.assertNotEqual(hidden.returncode, 0)
            sample.write_text('i32 main() { return 1u9 }')
            for compiler in (seed, stage1, stage2):
                run = subprocess.run([compiler, 'compile', sample], capture_output=True)
                self.assertEqual(run.returncode, 1)
                self.assertIn(b'unsupported numeric suffix', run.stderr + run.stdout)
