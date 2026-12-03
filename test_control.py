import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from ion import Compiler, Error


class ControlTests(unittest.TestCase):
    def test_flow(self):
        for body in [
            'i32 x=1; while(flag){ take(move x); break; } return 0;',
            'i32 x; for(;;){ x=4; break; } return x;',
            'i32 x; while(true){ x=4; break; } return x;',
            'i32 x=1; while(flag){ take(move x); return 0; } return x;',
            'i32 x; switch(flag){ case 1: x=1; default: x=2; } return x;',
            'i32 x=1; for(;;){ if(flag){ take(move x); break; } continue; } return 0;',
        ]:
            with self.subTest(body=body):
                Compiler('void take(move i32 x){} i32 f(i32 flag){'+body+'}').compile()

    def test_errors(self):
        for body, message in [
            ('i32 x=1; while(flag){take(move x);}', 'initialized'),
            ('i32 x=1; while(flag){take(move x); break;} return x;', 'initialized'),
            ('i32 x; while(flag){x=1;}', 'immutable'),
            ('i32 x; while(flag){x=1; break;} return x;', 'initialized'),
            ('i32 x=1; for(;;){take(move x); continue;}', 'initialized'),
            ('i32 x=1; for(;flag;take(move x)){continue;}', 'initialized'),
            ('i32 x=1; bool b=flag && eat(move x); return x;', 'initialized'),
            ('i32 a[1]={1}; a[0]=2;', 'immutable'),
            ('i32 a[1]={1}; foreach(i32 n in a){auto b=move a;}', 'initialized'),
            ('switch(flag){case 2: break; case 2: break;}', 'duplicate case'),
            ('switch(flag){default: break; default: break;}', 'duplicate default'),
            ('break;', 'outside'), ('continue;', 'outside'),
            ('i32 x=true;', 'incompatible'), ('bool b=true; b++;', 'immutable'),
            ('for(mut i32 i=0;i<1;i++){} return i;', 'unknown variable'),
        ]:
            with self.subTest(body=body), self.assertRaisesRegex(Error, message):
                Compiler('void take(move i32 x){} bool eat(move i32 x){return true;}'
                         'i32 f(i32 flag){'+body+'}').compile()

    def test_native(self):
        source = """
        i32 fail(){return 1 / 0;}
        i32 main(){
            mut i32 sum=0;
            mut i32 a[3]={2,3,4};
            foreach(i32 x in a){ auto y=move x; sum+=y; }
            a[1]++;
            if(sum!=9 || a[1]!=4){return 1;}
            mut i32 end=4;
            foreach(i32 i in 1..end){ end=1; sum+=i; }
            foreach(i32 i in 0..0){return 2;}
            if(sum!=15){return 3;}
            for(mut i32 i=0;i<5;i++){
                switch(i){
                    case 1: continue;
                    case 2: sum+=2; break;
                    default: sum+=1;
                }
                sum+=10;
            }
            if(sum!=60){return 4;}
            while(sum>1){sum-=2; if(sum==54){break;}}
            if(false && fail()){return 5;} else if(true || fail()){sum++;}
            if(sum!=55){return 6;}
            if(2147483647+1 != -2147483648){return 7;}
            if(-7/3 != -2 || -7%3 != -1 || 2+3*4 != 14 || -2147483648%-1 != 0){return 8;}
            i32 owned=3;
            bool skipped=false && eat(move owned);
            if(owned!=3){return 10;}
            for(;;){ sum--; break; }
            bool b=!(sum<54) && sum<=54 && sum>=54;
            switch(b){case true: return 42; default: return 9;}
        }
        """
        source = 'bool eat(move i32 x){return true;}' + source
        numbers = """
        u64 half(u64 n) { return n / 2 }
        i32 main() {
            mut f32 a[2] = {1.25, 2}
            a[1u8] += 0.5
            mut f64 total = 0
            foreach(f32 x in a) { if(x > 1) { total++ } }
            u64 n = 18446744073709551615
            if(half(n) != 9223372036854775807u64 || a[1] != 2.5 || total != 2) { return 1 }
            mut i8 small = 127
            foreach(u8 n in 254..255) { small++ }
            switch(small) { case -128: return 42
                            default: return 2 }
        }
        """
        cli = [sys.executable, '-c', 'from ion_cli import main; raise SystemExit(main())']
        import os
        env = {**os.environ, 'PYTHONPATH': str(Path(__file__).resolve().parent)}
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root/'ion.json').write_text(json.dumps({'entry':'test.ion','name':'verify'}))
            for program, expected in [(source, 42), (numbers, 42),
                                      ('i32 main(){i32 a[2]={1,2};return a[-1];}', None),
                                      ('i32 main(){return -2147483648 / -1;}', None),
                                      ('i32 main(){return 1 / 0;}', None)]:
                with self.subTest(program=program):
                    (root/'test.ion').write_text(program)
                    subprocess.run([*cli, 'build'], cwd=root, env=env, check=True,
                                   stdout=subprocess.DEVNULL)
                    binary, = (root/'build').glob('*/debug/verify*')
                    code = subprocess.run([str(binary)], cwd=root, timeout=10).returncode
                    if expected is None:
                        self.assertNotEqual(code, 0)
                    else:
                        self.assertEqual(code, expected)

