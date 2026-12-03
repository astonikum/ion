import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from ion import Compiler, Error


class StandardLibraryTests(unittest.TestCase):
    def test_native(self):
        source = r'''
import std.io
import std.fs
import std.math
import std.str

result<void> copy_line(string path) {
    string line = try io.read_line()
    try fs.write_text(path, line + "\u0000!")
    return ok()
}

result<i32> missing() {
    string unused = try fs.read_text("absent.txt")
    return ok(1)
}

result<i32> run() {
    switch(missing()) {
        case error(err): if(err.code != "not_found") { return error(err) }
        case ok(v): return error("test", "Expected a missing file")
    }
    try copy_line("текст.txt")
    string original = try fs.read_text("текст.txt")
    mut string changed = original
    changed = changed + "🌍"
    io.println(str.len(changed))
    mut string items[2] = {changed, original}
    mut i32 i = 0
    while(i < 1000) {
        items[1] = items[0] + "!"
        i++
    }
    if(items[1] != changed + "!") { return error("array copy failed") }
    io.println(changed > original)
    io.println(changed == "е́🌍\u0000!🌍")
    io.println(math.max(2u8, 7u8))
    io.println(math.min(1.5, 2.5))
    io.println(math.sqrt(9.0) + math.floor(1.9) + math.ceil(0.1))
    io.println(math.abs(-7i16))
    switch(io.read_line()) {
        case ok(empty): io.println(str.len(empty))
        case error(err): return error(err)
    }
    switch(io.read_line()) {
        case error(err): io.println(err.code)
        case ok(unexpected): return error("unexpected input")
    }
    return ok(0)
}

i32 main() {
    switch(run()) {
        case ok(code): return code
        case error(err): io.println(err.message)
                         return 1
    }
}
'''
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

    def test_type_errors(self):
        for source in ('i32 main(){return try ok(1)}',
                       'result<void> bad(){try 1\nreturn ok()}',
                       'i32 main(){string s="x" - "y"\nreturn 0}',
                       'result<i32> bad(){return ok("wrong")}'):
            with self.subTest(source=source), self.assertRaises(Error):
                Compiler(source).compile()

