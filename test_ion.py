import unittest

from ion import Compiler, Error


class OwnershipTests(unittest.TestCase):
    def check(self, body):
        source = """
        void take(move i32 x) {}
        mut i32 pass(move mut i32 x) { return move x; }
        i32 clone(mut i32 x) { x = x + 1; return x; }
        """
        return Compiler(source + 'i32 main() {' + body + '}').compile()

    def test_allowed(self):
        for body in [
            'i32 a; if (1) { a = 1; } else { a = 2; } return a;',
            'i32 a = 1; if (a) { take(move a); return 0; } return a;',
            'i32 a = 1; if (a) { take(move a); } else { take(move a); } return 0;',
            'mut i32 a = 1; auto b = move a; a = pass(move b); return a;',
            'mut i32 a = 1; if (a) { a = pass(move a); } return a;',
            'mut i32 a; { mut i32 b = 1; a = move b; } return a;',
            'mut i32 a = 1; auto b = a; b = b + 1; return clone(b);',
        ]:
            with self.subTest(body=body):
                self.check(body)

    def test_rejected(self):
        for body, message in [
            ('i32 a; return a;', 'initialized'),
            ('i32 a = 1; a = 2; return a;', 'immutable'),
            ('i32 a = 1; take(move a); a = 2; return a;', 'immutable'),
            ('i32 a = 1; if (a) { take(move a); } return a;', 'initialized'),
            ('i32 a; if (1) { a = 1; } a = 2; return a;', 'immutable'),
            ('mut i32 a = 1; a = (move a); return a;', 'self move'),
            ('i32 a = 1; mut i32 b = move a; return b;', 'mutability'),
            ('mut i32 a = 1; take(move a); return 0;', 'mutability'),
            ('i32 a = 1; take(a); return 0;', 'explicit move'),
        ]:
            with self.subTest(body=body), self.assertRaisesRegex(Error, message):
                self.check(body)


if __name__ == '__main__':
    unittest.main()

